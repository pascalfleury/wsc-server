#ifndef WSC_SERVER_SRC_USB_DMX_CODEC_ENTTEC_PRO_H_
#define WSC_SERVER_SRC_USB_DMX_CODEC_ENTTEC_PRO_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "absl/status/statusor.h"

// Enttec DMX USB Pro framing, used by the Pro, the Pro Mk2, DMXKing and DMXIS
// widgets: 0x7E label len_lsb len_msb data... 0xE7. Labels and replies after
// QLC+'s enttecdmxusbpro.cpp (Apache-2.0).
namespace wsc_server::usb_dmx::pro {

inline constexpr uint8_t kStartOfMessage = 0x7E;
inline constexpr uint8_t kEndOfMessage = 0xE7;
inline constexpr size_t kOverhead = 5;   // start, label, length (2), end
inline constexpr size_t kMaxData = 600;  // longer lengths are taken as garbage
inline constexpr size_t kMaxMessageSize = kOverhead + kMaxData;
// Enttec's API: label 6 takes 25 to 513 bytes, with the START code.
inline constexpr size_t kMinSlots = 24;

// Labels.
inline constexpr uint8_t kGetParameters = 0x03;
inline constexpr uint8_t kReceivedPacket = 0x05;
inline constexpr uint8_t kSendDmx = 0x06;  // port 1
inline constexpr uint8_t kSendRdm = 0x07;
inline constexpr uint8_t kSendRdmDiscovery = 0x0B;
inline constexpr uint8_t kRdmTimeout = 0x0C;
inline constexpr uint8_t kSetApiKey = 0x0D;       // Pro Mk2
inline constexpr uint8_t kSendDmxPort2 = 0xA9;    // Pro Mk2
inline constexpr uint8_t kPortAssignment = 0xCB;  // Pro Mk2
inline constexpr uint8_t kSendRdmPort2 = 0x9D;    // Pro Mk2
inline constexpr uint8_t kSendRdmDiscoveryPort2 = 0xB6;
inline constexpr uint8_t kRdmTimeoutPort2 = 0x8E;
inline constexpr uint8_t kReceivedMidi = 0xE8;  // Pro Mk2
inline constexpr uint8_t kDmxKingManufacturer = 0x4D;
inline constexpr uint8_t kDmxKingDeviceName = 0x4E;
inline constexpr uint8_t kDmxKingSendDmx = 0x64;  // + physical port index
inline constexpr uint8_t kDmxKingPortCount = 0x63;
inline constexpr uint8_t kDmxKingPortDirections = 0x71;

// The Mk2 enables its second DMX port with this API key, then a port
// assignment of DMX/RDM on both ports.
inline constexpr std::array<uint8_t, 4> kMk2ApiKey = {0xAD, 0x88, 0xD0, 0xC8};
inline constexpr std::array<uint8_t, 2> kMk2BothPortsDmx = {0x01, 0x01};

inline constexpr uint16_t kDmxKingEstaId = 0x6A6B;
inline constexpr uint16_t kUltraDmxProDeviceId = 0x0002;
inline constexpr uint16_t kUltraDmxRdmDeviceId = 0x0004;

// Writes one message to `out`; returns its size, kOverhead + data.size().
absl::StatusOr<size_t> EncodeMessage(uint8_t label,
                                     std::span<const uint8_t> data,
                                     std::span<uint8_t> out);

// A DMX message: START code 0x00, then the slots (at most 512), filled up
// with 0 to the kMinSlots that a widget takes.
absl::StatusOr<size_t> EncodeDmx(uint8_t label, std::span<const uint8_t> slots,
                                 std::span<uint8_t> out);

struct Message {
  uint8_t label = 0;
  std::vector<uint8_t> data;
  friend bool operator==(const Message&, const Message&) = default;
};

// Splits the bytes a widget sends into messages. Bytes arrive in any chunks;
// anything that is not a well-formed message is skipped up to the next 0x7E.
// Parses untrusted device bytes (fuzzed).
class ProReader {
 public:
  void Append(std::span<const uint8_t> bytes);
  // The next complete message, or nullopt until more bytes arrive.
  std::optional<Message> Next();

 private:
  std::vector<uint8_t> buffer_;
};

// The reply to kDmxKingManufacturer (ESTA ID) or kDmxKingDeviceName (device
// ID): a u16, LSB first, then the name.
struct DmxKingIdentity {
  uint16_t id = 0;
  std::string name;
};
absl::StatusOr<DmxKingIdentity> ParseDmxKingIdentity(
    std::span<const uint8_t> data);

// The reply to kDmxKingPortCount.
absl::StatusOr<uint8_t> ParseDmxKingPortCount(std::span<const uint8_t> data);

// The reply to kDmxKingPortDirections: four bit masks (direction, USB DMX,
// Art-Net/sACN forward, Art-Net/sACN select), bit i for port i. Returns the
// indices of the ports whose direction bit is clear: the DMX outputs.
absl::StatusOr<std::vector<uint8_t>> ParseDmxKingOutputs(
    std::span<const uint8_t> data, uint8_t port_count);

}  // namespace wsc_server::usb_dmx::pro

#endif  // WSC_SERVER_SRC_USB_DMX_CODEC_ENTTEC_PRO_H_
