#ifndef WSC_SERVER_SRC_OUTPUTS_OSC_OSC_MAP_H_
#define WSC_SERVER_SRC_OUTPUTS_OSC_OSC_MAP_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/osc/osc.h"
#include "src/outputs/address_pattern.h"
#include "src/outputs/datagram_sender.h"

namespace wsc_server {

enum class OscType : uint8_t {
  kInt32,
  kInt64,
  kFloat32,
  kFloat64,
  kBool,
  kString
};

// What an exclusive parameter does when the source that owns it is lost
// (F-28, F-29): sends the safe value, or holds the last one without it.
struct OscLoss {
  std::optional<osc::Argument> safe_value;
};

// One entry of the OSC output's target map (D-24): where the messages to the
// matching WSC addresses go.
struct OscMapping {
  AddressPattern address;
  // Only for messages to this destination; nullopt: to any.
  std::optional<Ipv4Endpoint> destination;
  // CONTROL_CUE, else CONTROL_PARAM.
  bool cue = false;
  // Cues: only this action; nullopt: every action.
  std::optional<wsc::CueAction> action;
  // The OSC address. Each {index} takes the next INDEX of the WSC address,
  // and {action} a cue's action in lower case.
  std::string path;
  // Parameters: the argument's type; nullopt: by the WSC value's type.
  std::optional<OscType> type;
  // Parameters: set when one source at a time may own the parameter.
  std::optional<OscLoss> on_loss;
};

// "load", "start", ...; empty for an unknown action.
std::string_view ActionName(wsc::CueAction action);

// Whether `path` is an OSC address with at most `index_count` {index}
// placeholders, and {action} only with `cue`.
absl::Status CheckOscPath(std::string_view path, size_t index_count, bool cue);

// Appends `path` to `out` with its placeholders filled in. `path` passed
// CheckOscPath() for indices.size().
void AppendOscPath(std::string_view path,
                   const AddressPattern::Indices& indices,
                   std::string_view action, std::string& out);

// The parameter's value as the OSC argument of `type`. Without one, integers
// become int32, or int64 when they do not fit; floats float32; booleans
// int32 0 or 1; strings strings. VALIDATION_FAILED when the value does not
// fit the type.
absl::StatusOr<osc::Argument> ToArgument(const wsc::ControlParam& param,
                                         std::optional<OscType> type);
absl::StatusOr<osc::Argument> ToArgument(double value, OscType type);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_OSC_OSC_MAP_H_
