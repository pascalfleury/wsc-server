#ifndef WSC_SERVER_SRC_CORE_FEEDBACK_SETTINGS_H_
#define WSC_SERVER_SRC_CORE_FEEDBACK_SETTINGS_H_

#include <string_view>
#include <vector>

#include "src/config/config_error.h"
#include "src/feedback/feedback_router.h"

namespace wsc_server {

// The JSON Schema of the feedback routes (CONFIG.org).
config::Json FeedbackRoutesSchema();

// The routes. `routes` passed the schema; adds what else is wrong to
// `errors`, with paths below `at`, and leaves those routes out.
std::vector<FeedbackRoute> ReadFeedbackRoutes(
    const config::Json& routes, std::string_view at,
    std::vector<config::ValueError>& errors);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_CORE_FEEDBACK_SETTINGS_H_
