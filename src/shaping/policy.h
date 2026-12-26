#ifndef WSC_SERVER_SRC_SHAPING_POLICY_H_
#define WSC_SERVER_SRC_SHAPING_POLICY_H_

#include "absl/time/time.h"
#include "libwsc_server/value.h"

namespace wsc_server {

struct RateLimits {
  Live<absl::Duration> min_send_interval;   // 1 / max rate: never send faster
  Live<absl::Duration> keepalive_interval;  // 1 / min rate; zero = no repeats
};

// The rates of a DMX universe: 44 Hz is the most that a full one can have on
// a DMX line, and one repeat a second keeps the receivers.
inline RateLimits DmxRates() {
  return {.min_send_interval = absl::Seconds(1) / 44,
          .keepalive_interval = absl::Seconds(1)};
}

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_POLICY_H_
