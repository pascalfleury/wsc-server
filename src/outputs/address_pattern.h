#ifndef WSC_SERVER_SRC_OUTPUTS_ADDRESS_PATTERN_H_
#define WSC_SERVER_SRC_OUTPUTS_ADDRESS_PATTERN_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "absl/container/inlined_vector.h"
#include "absl/status/statusor.h"
#include "libwsc/address.h"

namespace wsc_server {

// A WSC address pattern of an output's target map (D-24), in dot notation:
// "lighting.cue.INDEX". INDEX stands for any index; every other part has to
// be the same.
class AddressPattern {
 public:
  using Indices = absl::InlinedVector<uint16_t, 4>;

  // Fails when `text` does not begin with a domain (spec 03) or has an empty
  // part.
  static absl::StatusOr<AddressPattern> Parse(std::string_view text);

  // The values of the INDEX parts, in order; nullopt when `address` does not
  // match.
  [[nodiscard]] std::optional<Indices> Match(
      std::span<const wsc::Segment> address) const;

  // How many INDEX parts the pattern has.
  [[nodiscard]] size_t index_count() const;

 private:
  std::vector<std::string> parts_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_ADDRESS_PATTERN_H_
