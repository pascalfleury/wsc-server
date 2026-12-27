#ifndef WSC_SERVER_SRC_ARTNET_ARTNET_H_
#define WSC_SERVER_SRC_ARTNET_ARTNET_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/status/statusor.h"
#include "src/platform/ip_address.h"

// Art-Net 4 packets: ArtDmx, ArtSync, ArtTimeCode, ArtPoll, ArtPollReply,
// ArtTodRequest and ArtRdm to send; ArtPoll, ArtPollReply, ArtTodData and
// ArtRdm to receive.
namespace wsc_server::artnet {

inline constexpr uint16_t kPort = 6454;
inline constexpr uint16_t kMaxPortAddress = 0x7FFF;  // 15 bits
inline constexpr size_t kMaxSlots = 512;
inline constexpr size_t kDmxHeaderSize = 18;
inline constexpr size_t kMaxDmxPacketSize = kDmxHeaderSize + kMaxSlots;
inline constexpr size_t kSyncPacketSize = 14;
inline constexpr size_t kTimecodeSize = 19;
inline constexpr size_t kPollSize = 22;
inline constexpr size_t kPollReplySize = 239;
// Receivers accept shorter ArtPollReplies from older nodes.
inline constexpr size_t kMinPollReplySize = 207;
inline constexpr size_t kTodRequestSize = 56;
inline constexpr size_t kRdmHeaderSize = 24;
// An RDM message without its start code.
inline constexpr size_t kMaxRdmSize = 256;
inline constexpr size_t kMaxRdmPacketSize = kRdmHeaderSize + kMaxRdmSize;
// ArtPoll flag: reply only if a port is in the Port-Address range.
inline constexpr uint8_t kPollFlagTargeted = 0x20;

struct DmxPacket {
  uint8_t sequence = 0;       // 1-255, wrapping; 0 disables reordering
  uint16_t port_address = 0;  // Net, Sub-Net, Universe: 0 to kMaxPortAddress
  std::span<const uint8_t> slots;  // DMX slots 1..n, n in 0-512
};

struct Timecode {
  // Their values are the packet's Type; its 2 is drop frame.
  enum class Rate : uint8_t { k24 = 0, k25 = 1, k30 = 3 };
  uint8_t hours;
  uint8_t minutes;
  uint8_t seconds;
  uint8_t frames;
  Rate rate;
};

// What a server says about itself in an ArtPollReply.
struct PollReply {
  Ipv4Address ip{};              // the address the poller reaches us at
  std::string_view short_name;   // at most 17 bytes are sent
  std::string_view long_name;    // at most 63 bytes are sent
  std::string_view node_report;  // at most 63 bytes are sent
};

// What the server reads from an ArtPoll.
struct Poll {
  uint8_t flags = 0;
  uint8_t diag_priority = 0;
};

// One of the up to four ports of a node, with the Port-Address of each
// direction it has.
struct NodePort {
  uint8_t number = 0;                             // 1-4
  std::optional<uint16_t> output = std::nullopt;  // plays Art-Net on DMX
  std::optional<uint16_t> input = std::nullopt;   // sends DMX as Art-Net

  friend bool operator==(const NodePort&, const NodePort&) = default;
};

// What the server reads from an ArtPollReply: a node and the Port-Addresses
// its ports subscribe to (Art-Net 4 "Unicast Subscription": those of its
// input and output ports, from SwIn and SwOut).
struct Node {
  Ipv4Address ip{};
  uint8_t bind_index = 0;  // tells apart the nodes of a device sharing one IP
  std::vector<uint16_t> port_addresses;
  // Its output ports, when it says that it can do RDM.
  std::vector<uint16_t> rdm_port_addresses = {};
  std::vector<NodePort> ports = {};
  std::string short_name = {};  // both as sent, maybe not UTF-8
  std::string long_name = {};
  std::array<uint8_t, 6> mac = {};  // all 0: not reported
  uint16_t firmware = 0;
  uint16_t oem = 0;   // the product's code from Artistic Licence
  uint16_t esta = 0;  // the maker's ID from ESTA
  bool rdm = false;
};

// What the server reads from an ArtTodData: a part of the table of devices
// (TOD) that a gateway found on one of its ports.
struct TodData {
  uint8_t port = 0;        // the physical port, 1-4,
  uint8_t bind_index = 0;  // of this part of the gateway
  uint16_t port_address = 0;
  bool available = false;   // false: no table (yet); the rest is empty
  uint16_t uid_total = 0;   // in all parts
  uint8_t block_count = 0;  // which part, from 0
  std::vector<std::array<uint8_t, 6>> uids;
};

// An ArtRdm: one RDM message from or to a port.
struct RdmPacket {
  uint16_t port_address = 0;
  std::span<const uint8_t> message;  // without the start code; a view
};

using Received = std::variant<Poll, Node, TodData, RdmPacket>;

// Writes an ArtDmx packet to `out`; returns its size. An odd number of slots
// is padded with one zero slot, since the length must be even.
absl::StatusOr<size_t> EncodeDmx(const DmxPacket& packet,
                                 std::span<uint8_t> out);

// Writes an ArtSync packet to `out`; returns kSyncPacketSize.
absl::StatusOr<size_t> EncodeSync(std::span<uint8_t> out);

// Writes an ArtTimeCode packet of the master stream to `out`; returns
// kTimecodeSize.
absl::StatusOr<size_t> EncodeTimecode(const Timecode& time,
                                      std::span<uint8_t> out);

// Writes an ArtPoll that asks for replies only (no diagnostics, no
// targeted mode) to `out`; returns kPollSize.
absl::StatusOr<size_t> EncodePoll(std::span<uint8_t> out);

// Writes an ArtPollReply for a controller with no DMX ports to `out`;
// returns kPollReplySize.
absl::StatusOr<size_t> EncodePollReply(const PollReply& reply,
                                       std::span<uint8_t> out);

// Writes an ArtTodRequest for the devices of one port to `out`; returns
// kTodRequestSize.
absl::StatusOr<size_t> EncodeTodRequest(uint16_t port_address,
                                        std::span<uint8_t> out);

// Writes an ArtRdm packet to `out`; returns its size.
absl::StatusOr<size_t> EncodeRdm(const RdmPacket& packet,
                                 std::span<uint8_t> out);

// Parses a received datagram. Fails with InvalidArgument when it is not a
// well-formed Art-Net packet (an ArtPoll of protocol version 14 or later),
// and with Unimplemented for packets that are not in Received. The result
// may view `datagram`.
absl::StatusOr<Received> Decode(std::span<const uint8_t> datagram);

}  // namespace wsc_server::artnet

#endif  // WSC_SERVER_SRC_ARTNET_ARTNET_H_
