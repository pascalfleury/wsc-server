#ifndef WSC_SERVER_SRC_SHAPING_POLICY_H_
#define WSC_SERVER_SRC_SHAPING_POLICY_H_

#include "absl/time/time.h"

namespace wsc_server {

struct RateLimits {
  absl::Duration min_send_interval;   // 1 / max rate: never send faster
  absl::Duration keepalive_interval;  // 1 / min rate; zero = no repeats
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_POLICY_H_
