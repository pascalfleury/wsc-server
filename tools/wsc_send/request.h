#ifndef WSC_SERVER_TOOLS_WSC_SEND_REQUEST_H_
#define WSC_SERVER_TOOLS_WSC_SEND_REQUEST_H_

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc/transport.h"

// What wsc-send puts on the wire, and how it reads the reply. Pure: no I/O.
namespace wsc_server::wsc_send {

// sACN or Art-Net to one receiver, or (nullopt) with the MC flag: sACN
// multicast, Art-Net broadcast.
struct UdpTarget {
  wsc::Protocol protocol = wsc::Protocol::kSacn;
  std::optional<wsc::Ipv4AddrData> unicast;
};

// DMX512 to the USB DMX ports of the universe; the address narrows them to
// one USB ID ([u16 vendor][u16 product]) or one SERIAL port index ([u8]).
// No address: every port of the universe.
struct Dmx512Target {
  wsc::Iface iface = wsc::Iface::kUsb;
  wsc::AddrType addr_type = wsc::AddrType::kNone;
  std::vector<uint8_t> address;
};

// A STREAM_CHANNELS packet for the sACN, Art-Net or DMX512 adapter.
struct ChannelsRequest {
  uint16_t universe = 1;
  uint16_t start_channel = 1;
  std::vector<uint8_t> values;
  std::variant<UdpTarget, Dmx512Target> target;
  uint8_t priority = 100;
};

// "255,0,128": DMX values 0-255. "v*n" repeats v n times ("255*512").
absl::StatusOr<std::vector<uint8_t>> ParseValues(std::string_view text);

// --iface usb|serial and --dest: "" (any port), "vvvv:pppp" (hex USB ID) for
// usb, a port index for serial.
absl::StatusOr<Dmx512Target> ParseDmx512Target(std::string_view iface,
                                               std::string_view dest);

// The encoded packet, with TR, GW and ACK set, so the server always replies.
absl::StatusOr<std::vector<uint8_t>> EncodeChannels(
    const ChannelsRequest& request, uint32_t id);

// STATE_QUERY(KEEPALIVE).
std::vector<uint8_t> EncodeKeepalive(uint32_t id);

// Whether the message is feedback, which the server sends to every client
// unasked, and so no reply.
bool IsFeedback(std::span<const uint8_t> message);

// The server's reply to packet `id`: OK for STATE_ANSWER(SUCCESS); otherwise
// a status naming the answer status or the STATE_ERROR code and message.
absl::Status CheckReply(std::span<const uint8_t> reply, uint32_t id);

}  // namespace wsc_server::wsc_send

#endif  // WSC_SERVER_TOOLS_WSC_SEND_REQUEST_H_
