#ifndef WSC_SERVER_SRC_OSC_OSC_H_
#define WSC_SERVER_SRC_OSC_OSC_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// OSC 1.0 messages (opensoundcontrol.org). int64, double and bool are the
// type tags h, d and T / F, which OSC 1.0 lists as optional.
namespace wsc_server::osc {

inline constexpr uint16_t kPort = 8000;  // spec 05's default for OSC

using Argument =
    std::variant<int32_t, int64_t, float, double, bool, std::string>;

// Whether `text` may stand in an OSC address: printable ASCII without the
// space and the characters that receivers read as patterns (# * , ? [ ] { }).
bool IsAddressText(std::string_view text);

// Writes the message to `out`, replacing what it held. `address` starts with
// "/" and is IsAddressText(); a string argument holds no 0 byte.
void Encode(std::string_view address, const std::optional<Argument>& argument,
            std::vector<uint8_t>& out);

}  // namespace wsc_server::osc

#endif  // WSC_SERVER_SRC_OSC_OSC_H_
