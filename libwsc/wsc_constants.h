#ifndef WSC_SERVER_LIBWSC_WSC_CONSTANTS_H_
#define WSC_SERVER_LIBWSC_WSC_CONSTANTS_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// WSC 1.1.0 header layout (spec 02): the only place that knows where a header
// field sits. Code tables (message types, flags, protocols) are in types.h.
//
//   offset  0      4        7     9      11   15           17             19
//           magic  version  type  flags  id   payload_len  transport_len  ...
namespace wsc {

inline constexpr std::string_view kMagic = "WSC!";
inline constexpr std::array<uint8_t, 3> kVersion = {1, 1, 0};

inline constexpr size_t kTypeOffset = 7;           // u16
inline constexpr size_t kIdOffset = 11;            // u32
inline constexpr size_t kPayloadLenOffset = 15;    // u16
inline constexpr size_t kTransportLenOffset = 17;  // u16
inline constexpr size_t kHeaderSize = 19;

static_assert(kTypeOffset == kMagic.size() + kVersion.size());

}  // namespace wsc

#endif  // WSC_SERVER_LIBWSC_WSC_CONSTANTS_H_
