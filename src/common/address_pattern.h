#ifndef WSC_SERVER_SRC_COMMON_ADDRESS_PATTERN_H_
#define WSC_SERVER_SRC_COMMON_ADDRESS_PATTERN_H_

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

// An index: digits only, up to 65535.
std::optional<uint16_t> ParseIndex(std::string_view text);

// A WSC address pattern of an output's target map (D-24), in dot notation:
// "lighting.cue.INDEX". INDEX stands for any index; every other part has to
// be the same.
class AddressPattern {
 public:
  using Indices = absl::InlinedVector<uint16_t, 4>;

  // Fails when `text` does not begin with a domain (spec 03) or has an empty
  // part.
  static absl::StatusOr<AddressPattern> Parse(std::string_view text);

  // Whether `part` names a WSC domain: "lighting", "audio", ...
  static bool IsDomain(std::string_view part);

  // The values of the INDEX parts, in order; nullopt when `address` does not
  // match.
  [[nodiscard]] std::optional<Indices> Match(
      std::span<const wsc::Segment> address) const;

  // The same for an address in dot notation.
  [[nodiscard]] std::optional<Indices> MatchText(std::string_view text) const;

  // The address in dot notation with each INDEX replaced by the next of
  // `indices`, which holds index_count() of them.
  [[nodiscard]] std::string Fill(std::span<const uint16_t> indices) const;

  // How many INDEX parts the pattern has.
  [[nodiscard]] size_t index_count() const;

 private:
  struct Part {
    std::string text;
    std::optional<uint32_t> number;  // when the text is one
  };
  static bool Matches(const Part& part, const wsc::Segment& segment);

  std::vector<Part> parts_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_COMMON_ADDRESS_PATTERN_H_
