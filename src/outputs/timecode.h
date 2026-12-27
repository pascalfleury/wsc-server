#ifndef WSC_SERVER_SRC_OUTPUTS_TIMECODE_H_
#define WSC_SERVER_SRC_OUTPUTS_TIMECODE_H_

#include "absl/status/statusor.h"
#include "libwsc/packet.h"
#include "src/midi/midi.h"

namespace wsc_server {

// The timecode as MTC and Art-Net have it: 60 fps as every second frame at
// 30. VALIDATION_FAILED for another rate or an impossible time.
absl::StatusOr<midi::Timecode> ToMtc(const wsc::StreamTimecode& time);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_TIMECODE_H_
