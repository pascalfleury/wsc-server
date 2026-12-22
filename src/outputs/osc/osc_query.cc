#include "src/outputs/osc/osc_query.h"

#include <chrono>
#include <cstddef>
#include <string>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "httplib.h"
#include "src/common/config_error.h"
#include "src/common/host_port.h"
#include "src/common/json_text.h"

namespace wsc_server {
namespace {

using config::Json;

constexpr size_t kMaxAnswerBytes = size_t{1024} * 1024;

// Copies `from[key]` to `to[as]` when `is_right` takes it.
void Copy(const Json& from, const char* key,
          bool (Json::*is_right)() const noexcept, Json& to, const char* as) {
  const auto value = from.find(key);
  if (value != from.end() && ((*value).*is_right)()) to[as] = *value;
}

struct Methods {
  Json list = Json::array();
  size_t bytes = 0;
  int left_out = 0;
};

// Adds the methods at and below `node`. Its depth is that of parsed JSON,
// which ParseJson() bounds.
void AddMethods(const Json& node, Methods& methods) {
  if (!node.is_object()) return;
  const auto type = node.find("TYPE");
  const auto path = node.find("FULL_PATH");
  if (type != node.end() && type->is_string() && path != node.end() &&
      path->is_string()) {
    Json method = {{"path", *path}, {"type", *type}};
    Copy(node, "ACCESS", &Json::is_number_integer, method, "access");
    Copy(node, "RANGE", &Json::is_structured, method, "range");
    Copy(node, "DESCRIPTION", &Json::is_string, method, "description");
    const size_t size = config::DumpJson(method).size() + 1;
    if (methods.bytes + size > kMaxOscMethodBytes) {
      ++methods.left_out;
    } else {
      methods.bytes += size;
      methods.list.push_back(std::move(method));
    }
  }
  const auto contents = node.find("CONTENTS");
  if (contents == node.end() || !contents->is_object()) return;
  for (const auto& [name, child] : contents->items()) {
    AddMethods(child, methods);
  }
}

absl::StatusOr<Json> Get(httplib::Client& client, const std::string& path) {
  const httplib::Result result = client.Get(path);
  if (!result) {
    return absl::UnavailableError(httplib::to_string(result.error()));
  }
  if (result->status != 200) {
    return absl::UnavailableError(
        absl::StrCat(path, " answers with status ", result->status));
  }
  return config::ParseJson(result->body);
}

}  // namespace

Json OscQueryDetails(const Json& host_info, const Json& root) {
  Json details = Json::object();
  if (host_info.is_object()) {
    Copy(host_info, "OSC_PORT", &Json::is_number_integer, details, "osc_port");
    for (const auto& [key, as] :
         {std::pair{"OSC_IP", "osc_ip"},
          std::pair{"OSC_TRANSPORT", "osc_transport"}}) {
      const auto text = host_info.find(key);
      if (text != host_info.end() && text->is_string() &&
          text->get_ref<const std::string&>().size() <= 64) {
        details[as] = *text;
      }
    }
  }
  Methods methods;
  AddMethods(root, methods);
  details["methods"] = std::move(methods.list);
  if (methods.left_out > 0) details["methods_left_out"] = methods.left_out;
  return details;
}

absl::StatusOr<Json> FetchOscQuery(const HostPort& server,
                                   absl::Duration timeout) {
  httplib::Client client(server.host, server.port);
  const std::chrono::milliseconds limit = absl::ToChronoMilliseconds(timeout);
  client.set_connection_timeout(limit);
  client.set_read_timeout(limit);
  // For a whole answer: the read timeout starts again at each byte.
  client.set_max_timeout(limit);
  client.set_payload_max_length(kMaxAnswerBytes);
  const absl::StatusOr<Json> root = Get(client, "/");
  if (!root.ok()) return root.status();
  // Not every device has it; then OSC goes to the same address.
  const absl::StatusOr<Json> host_info = Get(client, "/?HOST_INFO");
  return OscQueryDetails(host_info.value_or(Json()), *root);
}

}  // namespace wsc_server
