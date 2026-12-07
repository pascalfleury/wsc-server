#ifndef WSC_SERVER_SRC_CORE_UUID_H_
#define WSC_SERVER_SRC_CORE_UUID_H_

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "absl/random/bit_gen_ref.h"
#include "absl/status/statusor.h"

namespace wsc_server {

// A 128-bit UUID value (RFC 9562).
class Uuid {
 public:
  // Returns a random (version 4) UUID drawn from `gen`.
  static Uuid GenerateV4(absl::BitGenRef gen);

  // Returns the name-based (version 5, SHA-1) UUID of `name` in the namespace
  // `ns` (RFC 9562, section 5.5). The same inputs always give the same UUID.
  static Uuid FromName(const Uuid& ns, std::string_view name);

  // Parses the canonical 8-4-4-4-12 hexadecimal form, in either case.
  static absl::StatusOr<Uuid> Parse(std::string_view text);

  // The UUID with these 16 bytes, in network order (e.g. an sACN CID).
  static Uuid FromBytes(const std::array<uint8_t, 16>& bytes) {
    return Uuid(bytes);
  }

  // Returns the canonical lower-case form.
  [[nodiscard]] std::string ToString() const;

  [[nodiscard]] const std::array<uint8_t, 16>& bytes() const { return bytes_; }

  friend bool operator==(const Uuid&, const Uuid&) = default;
  template <typename H>
  friend H AbslHashValue(H h, const Uuid& u) {
    return H::combine(std::move(h), u.bytes_);
  }

 private:
  explicit Uuid(const std::array<uint8_t, 16>& bytes) : bytes_(bytes) {}

  std::array<uint8_t, 16> bytes_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_CORE_UUID_H_
