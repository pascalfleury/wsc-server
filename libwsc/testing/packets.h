#ifndef WSC_SERVER_LIBWSC_TESTING_PACKETS_H_
#define WSC_SERVER_LIBWSC_TESTING_PACKETS_H_

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"

// Encoded WSC packets for tests.
namespace wsc_server {

// The packet's bytes; a test failure (and no bytes) when it does not encode.
inline std::vector<uint8_t> EncodeOrDie(const wsc::Packet& packet) {
  std::vector<uint8_t> out(1024);
  const absl::StatusOr<size_t> size = wsc::Encode(packet, out);
  EXPECT_TRUE(size.ok()) << size.status();
  out.resize(size.value_or(0));
  return out;
}

// STATE_QUERY(KEEPALIVE).
inline std::vector<uint8_t> Keepalive(uint32_t id) {
  return EncodeOrDie(
      {.header = {.flags = 0, .id = id},
       .transport = std::nullopt,
       .body = wsc::StateQuery{
           .type = wsc::QueryType::kKeepalive, .target_id = "", .extra = {}}});
}

// STREAM_CHANNELS of channels 1-4 to 10.0.0.7:5568 over UDP, with TR and GW
// set, plus `extra_flags`.
inline std::vector<uint8_t> Channels(
    uint32_t id, wsc::Protocol protocol = wsc::Protocol::kSacn,
    uint16_t extra_flags = 0) {
  static constexpr std::array<uint8_t, 6> kIpv4 = {10, 0, 0, 7, 0x15, 0xC0};
  static constexpr std::array<uint8_t, 4> kValues = {1, 2, 3, 4};
  return EncodeOrDie(
      {.header = {.flags =
                      static_cast<uint16_t>(wsc::flags::kTransport |
                                            wsc::flags::kGateway | extra_flags),
                  .id = id},
       .transport = wsc::TransportDescriptor{.protocol = protocol,
                                             .iface = wsc::Iface::kUdp,
                                             .addr_type = wsc::AddrType::kIpv4,
                                             .addr_data = kIpv4,
                                             .params = {}},
       .body = wsc::StreamChannels{
           .universe = 1, .start_channel = 1, .values = kValues}});
}

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_TESTING_PACKETS_H_
