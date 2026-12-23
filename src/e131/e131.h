#ifndef WSC_SERVER_SRC_E131_E131_H_
#define WSC_SERVER_SRC_E131_E131_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/status/statusor.h"
#include "src/core/uuid.h"
#include "src/platform/ip_address.h"

// E1.31 (sACN) packets, ANSI E1.31-2018 section 4: data packets both ways,
// synchronisation and universe discovery packets on receive.
namespace wsc_server::e131 {

inline constexpr uint16_t kPort = 5568;
inline constexpr size_t kMaxSlots = 512;
inline constexpr size_t kHeaderSize = 126;  // up to and including START code
inline constexpr size_t kMaxPacketSize = kHeaderSize + kMaxSlots;
inline constexpr size_t kSyncPacketSize = 49;
inline constexpr uint16_t kMinUniverse = 1;
inline constexpr uint16_t kMaxUniverse = 63999;
// Where sources announce their universes, every 10 s (section 4.3).
inline constexpr uint16_t kDiscoveryUniverse = 64214;
inline constexpr size_t kMaxUniversesPerPage = 512;
inline constexpr size_t kDiscoveryHeaderSize = 120;
inline constexpr size_t kMaxDiscoveryPacketSize =
    kDiscoveryHeaderSize + 2 * kMaxUniversesPerPage;
inline constexpr uint8_t kMaxPriority = 200;
inline constexpr uint8_t kDefaultPriority = 100;
inline constexpr size_t kMaxSourceNameSize = 63;  // plus a terminating null

// Framing-layer option bits.
inline constexpr uint8_t kOptionPreview = 0x80;
inline constexpr uint8_t kOptionStreamTerminated = 0x40;
inline constexpr uint8_t kOptionForceSync = 0x20;

struct DataPacket {
  Uuid cid;
  std::string_view source_name;  // UTF-8, at most kMaxSourceNameSize bytes
  uint8_t priority = kDefaultPriority;  // 0 to kMaxPriority
  uint16_t sync_address = 0;            // 0 = no synchronisation
  uint8_t sequence = 0;
  uint8_t options = 0;
  uint16_t universe = kMinUniverse;  // kMinUniverse to kMaxUniverse
  std::span<const uint8_t> slots;    // DMX slots 1..n after the START code
};

// A universe synchronisation packet (section 4.2).
struct SyncPacket {
  Uuid cid;
  uint8_t sequence = 0;
  uint16_t sync_address = 0;
};

// A universe discovery packet (section 4.3): a page of the list of universes
// that a source sends.
struct DiscoveryPacket {
  Uuid cid;
  std::string_view source_name;
  uint8_t page = 0;
  uint8_t last_page = 0;
  std::vector<uint16_t> universes;  // at most kMaxUniversesPerPage
};

// Writes the packet (START code 0x00, then the slots) to `out`; returns its
// size, kHeaderSize + slots.size().
absl::StatusOr<size_t> Encode(const DataPacket& packet, std::span<uint8_t> out);

// Writes a synchronisation packet to `out`; returns kSyncPacketSize.
absl::StatusOr<size_t> EncodeSync(const SyncPacket& packet,
                                  std::span<uint8_t> out);

// Writes a universe discovery packet to `out`; returns its size, at most
// kMaxDiscoveryPacketSize.
absl::StatusOr<size_t> EncodeDiscovery(const DiscoveryPacket& packet,
                                       std::span<uint8_t> out);

using Received = std::variant<DataPacket, SyncPacket, DiscoveryPacket>;

// Parses a received datagram; the packet's views point into it. Fails with
// InvalidArgument when it is not a well-formed E1.31 packet, and with
// Unimplemented for packets the server does not use (a START code other than
// 0x00).
absl::StatusOr<Received> Decode(std::span<const uint8_t> datagram);

// Multicast group of a universe: 239.255.<hi>.<lo>.
Ipv4Address MulticastAddress(uint16_t universe);

}  // namespace wsc_server::e131

#endif  // WSC_SERVER_SRC_E131_E131_H_
