#ifndef WSC_SERVER_SRC_FEEDBACK_FEEDBACK_H_
#define WSC_SERVER_SRC_FEEDBACK_FEEDBACK_H_

#include <string>

#include "src/common/config_error.h"

namespace wsc_server {

// One message from a device, on its way to the sessions (F-41).
struct Feedback {
  // The JSON that the consoles get: "source" and what happened
  // (DATAPATH.org).
  config::Json message;
  // Its WSC address in dot notation; empty when the target map has none.
  std::string address;
  // An event is never merged with a later one; otherwise only the latest
  // message counts of those that differ in nothing but their "value".
  bool event = false;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_FEEDBACK_FEEDBACK_H_
