#include "src/core/feedback_settings.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "src/config/config_error.h"
#include "src/core/target_map_settings.h"
#include "src/feedback/feedback_router.h"
#include "src/outputs/address_pattern.h"

namespace wsc_server {

using config::Json;
using config::ValueError;

Json FeedbackRoutesSchema() {
  return {
      {"type", "array"},
      {"description",
       "Which consoles get which feedback. The first entry that matches a "
       "message is used; a message without one goes to every console."},
      {"x-error-codes",
       {{"bad_address", Json::array()}, {"bad_session", Json::array()}}},
      {"items",
       {{"type", "object"},
        {"additionalProperties", false},
        {"required", {"sessions"}},
        {"properties",
         {{"source",
           {{"type", "string"},
            {"enum", {"midi", "osc", "rdm"}},
            {"description", "Only feedback from this source."}}},
          {"address",
           StringSchema("Only feedback for this WSC address in dot notation; "
                        "INDEX stands for any number.")},
          {"sessions",
           {{"type", "array"},
            {"items", {{"type", "string"}}},
            {"description",
             "The IP addresses of the consoles that get it; empty: none "
             "does."}}}}}}}};
}

std::vector<FeedbackRoute> ReadFeedbackRoutes(const Json& routes,
                                              std::string_view at,
                                              std::vector<ValueError>& errors) {
  std::vector<FeedbackRoute> entries;
  for (size_t i = 0; i < routes.size(); ++i) {
    const Json& entry = routes[i];
    EntryErrors fail(absl::StrCat(at, "/", i), errors);
    FeedbackRoute route;
    if (entry.contains("source")) {
      route.source = entry["source"].get<std::string>();
    }
    if (entry.contains("address")) {
      absl::StatusOr<AddressPattern> address =
          AddressPattern::Parse(entry["address"].get<std::string>());
      if (address.ok()) {
        route.address = *std::move(address);
      } else {
        fail("address", "bad_address", address.status().message());
      }
    }
    for (const Json& session : entry["sessions"]) {
      const std::string text = session.get<std::string>();
      if (std::optional<std::string> host = HostAddress(text)) {
        route.sessions.push_back(*std::move(host));
      } else {
        fail("sessions", "bad_session",
             absl::StrCat("\"", text, "\" is no IP address"));
      }
    }
    if (!fail.any()) entries.push_back(std::move(route));
  }
  return entries;
}

}  // namespace wsc_server
