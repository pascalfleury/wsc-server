#ifndef WSC_SERVER_SRC_ARTNET_ARTNET_H_
#define WSC_SERVER_SRC_ARTNET_ARTNET_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/status/statusor.h"

// Art-Net 4 packets: ArtDmx, ArtSync, ArtPoll and ArtPollReply to send,
// ArtPoll and ArtPollReply to receive.
namespace wsc_server::artnet {

inline constexpr uint16_t kPort = 6454;
inline constexpr uint16_t kMaxPortAddress = 0x7FFF;  // 15 bits
inline constexpr size_t kMaxSlots = 512;
inline constexpr size_t kDmxHeaderSize = 18;
inline constexpr size_t kMaxDmxPacketSize = kDmxHeaderSize + kMaxSlots;
inline constexpr size_t kSyncPacketSize = 14;
inline constexpr size_t kPollSize = 22;
inline constexpr size_t kPollReplySize = 239;
// Receivers accept shorter ArtPollReplies from older nodes.
inline constexpr size_t kMinPollReplySize = 207;
// ArtPoll flag: reply only if a port is in the Port-Address range.
inline constexpr uint8_t kPollFlagTargeted = 0x20;

struct DmxPacket {
  uint8_t sequence = 0;       // 1-255, wrapping; 0 disables reordering
  uint16_t port_address = 0;  // Net, Sub-Net, Universe: 0 to kMaxPortAddress
  std::span<const uint8_t> slots;  // DMX slots 1..n, n in 0-512
};

// What a server says about itself in an ArtPollReply.
struct PollReply {
  std::array<uint8_t, 4> ip{};   // the address the poller reaches us at
  std::string_view short_name;   // at most 17 bytes are sent
  std::string_view long_name;    // at most 63 bytes are sent
  std::string_view node_report;  // at most 63 bytes are sent
};

// What the server reads from an ArtPoll.
struct Poll {
  uint8_t flags = 0;
  uint8_t diag_priority = 0;
};

// What the server reads from an ArtPollReply: a node and the Port-Addresses
// its ports subscribe to (Art-Net 4 "Unicast Subscription": those of its
// input and output ports, from SwIn and SwOut).
struct Node {
  std::array<uint8_t, 4> ip{};
  uint8_t bind_index = 0;  // tells apart the nodes of a device sharing one IP
  std::vector<uint16_t> port_addresses;
};

using Received = std::variant<Poll, Node>;

// Writes an ArtDmx packet to `out`; returns its size. An odd number of slots
// is padded with one zero slot, since the length must be even.
absl::StatusOr<size_t> EncodeDmx(const DmxPacket& packet,
                                 std::span<uint8_t> out);

// Writes an ArtSync packet to `out`; returns kSyncPacketSize.
absl::StatusOr<size_t> EncodeSync(std::span<uint8_t> out);

// Writes an ArtPoll that asks for replies only (no diagnostics, no
// targeted mode) to `out`; returns kPollSize.
absl::StatusOr<size_t> EncodePoll(std::span<uint8_t> out);

// Writes an ArtPollReply for a controller with no DMX ports to `out`;
// returns kPollReplySize.
absl::StatusOr<size_t> EncodePollReply(const PollReply& reply,
                                       std::span<uint8_t> out);

// Parses a received datagram. Fails with InvalidArgument when it is not a
// well-formed Art-Net packet (an ArtPoll of protocol version 14 or later),
// and with Unimplemented for packets other than ArtPoll and ArtPollReply.
absl::StatusOr<Received> Decode(std::span<const uint8_t> datagram);

}  // namespace wsc_server::artnet

#endif  // WSC_SERVER_SRC_ARTNET_ARTNET_H_
