#include "src/outputs/timecode.h"

#include "absl/status/statusor.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "src/midi/midi.h"

namespace wsc_server {

using wsc::Invalid;

absl::StatusOr<midi::Timecode> ToMtc(const wsc::StreamTimecode& time) {
  midi::Timecode out{.hours = time.hours,
                     .minutes = time.minutes,
                     .seconds = time.seconds,
                     .frames = time.frames,
                     .rate = midi::MtcRate::k30};
  if (time.hours > 23 || time.minutes > 59 || time.seconds > 59 ||
      time.frames >= time.rate) {
    return Invalid("no such time");
  }
  switch (time.rate) {
    case 24:
      out.rate = midi::MtcRate::k24;
      return out;
    case 25:
      out.rate = midi::MtcRate::k25;
      return out;
    case 30:
      return out;
    case 60:
      out.frames /= 2;
      return out;
    default:
      return Invalid(
          "timecode goes out at 24, 25 or 30 frames per second, or 60 as 30");
  }
}

}  // namespace wsc_server
