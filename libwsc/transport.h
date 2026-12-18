#ifndef WSC_SERVER_LIBWSC_TRANSPORT_H_
#define WSC_SERVER_LIBWSC_TRANSPORT_H_

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "absl/container/inlined_vector.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc/types.h"
#include "libwsc/wire.h"

namespace wsc {

struct Param {
  ParamKey key;
  std::span<const uint8_t> value;
};

// Transport Descriptor (spec 05). Spans view the packet bytes when decoded.
struct TransportDescriptor {
  Protocol protocol;
  Iface iface;
  AddrType addr_type;
  std::span<const uint8_t> addr_data;  // layout per addr_type
  absl::InlinedVector<Param, 4> params;
};

// Parses a whole descriptor; trailing bytes are an error.
absl::StatusOr<TransportDescriptor> DecodeTransport(
    std::span<const uint8_t> bytes);

// Appends the descriptor to `out`. Fails when addr_data does not match
// addr_type or a field does not fit its length byte.
absl::Status EncodeTransport(const TransportDescriptor& td, Writer& out);

// The one-byte PRIORITY param, the last when there are several.
std::optional<uint8_t> PriorityOf(const TransportDescriptor& td);

// IPv4 addr_data: four address bytes, then the port, big-endian.
using Ipv4AddrData = std::array<uint8_t, 6>;

// Reads "a.b.c.d" or "a.b.c.d:port" (default_port when omitted).
absl::StatusOr<Ipv4AddrData> ParseIpv4AddrData(std::string_view text,
                                               uint16_t default_port);

}  // namespace wsc

#endif  // WSC_SERVER_LIBWSC_TRANSPORT_H_
