#ifndef WSC_SERVER_SRC_SHAPING_POLICY_H_
#define WSC_SERVER_SRC_SHAPING_POLICY_H_

#include "absl/time/time.h"
#include "libwsc_server/value.h"

namespace wsc_server {

struct RateLimits {
  Live<absl::Duration> min_send_interval;   // 1 / max rate; zero = no limit
  Live<absl::Duration> keepalive_interval;  // 1 / min rate; zero = no repeats
};

// The rates of a DMX universe: 44 Hz is the most that a full one can have on
// a DMX line, and one repeat a second keeps the receivers.
inline RateLimits DmxRates() {
  return {.min_send_interval = absl::Seconds(1) / 44,
          .keepalive_interval = absl::Seconds(1)};
}

// The rates of OSC and MIDI (F-24): 250 Hz at most, no repeats.
inline RateLimits EventRates() {
  return {.min_send_interval = absl::Seconds(1) / 250,
          .keepalive_interval = absl::ZeroDuration()};
}

// How often an output whose streams have nothing due looks whether their
// rates have changed.
inline constexpr absl::Duration kLookAgain = absl::Seconds(1);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_POLICY_H_
