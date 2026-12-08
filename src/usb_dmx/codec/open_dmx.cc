#include "src/usb_dmx/codec/open_dmx.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"

namespace wsc_server::usb_dmx::open_dmx {

absl::StatusOr<size_t> EncodeFrame(std::span<const uint8_t> slots,
                                   std::span<uint8_t> out) {
  if (slots.size() + 1 > kMaxFrameSize) {
    return absl::InvalidArgumentError(
        absl::StrCat("DMX frame of ", slots.size(), " slots"));
  }
  if (out.size() < slots.size() + 1) {
    return absl::InvalidArgumentError("Open DMX buffer too small");
  }
  out[0] = 0x00;
  std::ranges::copy(slots, out.begin() + 1);
  return slots.size() + 1;
}

}  // namespace wsc_server::usb_dmx::open_dmx
