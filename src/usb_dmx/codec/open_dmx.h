#ifndef WSC_SERVER_SRC_USB_DMX_CODEC_OPEN_DMX_H_
#define WSC_SERVER_SRC_USB_DMX_CODEC_OPEN_DMX_H_

#include <cstddef>
#include <cstdint>
#include <span>

#include "absl/status/statusor.h"
#include "absl/time/time.h"

// Enttec Open DMX: an FTDI chip with no microcontroller, so the server makes
// the DMX signal itself at 250 kbaud 8N2. Timing after QLC+'s
// enttecdmxusbopen.cpp (Apache-2.0); the standard asks for at least 92 us of
// break and 12 us of mark-after-break.
namespace wsc_server::usb_dmx::open_dmx {

inline constexpr absl::Duration kBreak = absl::Microseconds(110);
inline constexpr absl::Duration kMarkAfterBreak = absl::Microseconds(16);
inline constexpr size_t kMaxFrameSize = 513;  // START code + 512 slots

// The bytes after the break: START code 0x00, then the slots.
absl::StatusOr<size_t> EncodeFrame(std::span<const uint8_t> slots,
                                   std::span<uint8_t> out);

// How long `bytes` take on the wire: 11 bits each at 250 kbaud.
inline absl::Duration WireTime(size_t bytes) {
  return absl::Microseconds(44) * static_cast<int64_t>(bytes);
}

}  // namespace wsc_server::usb_dmx::open_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_CODEC_OPEN_DMX_H_
