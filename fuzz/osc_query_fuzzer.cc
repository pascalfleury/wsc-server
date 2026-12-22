// libFuzzer target for OscQueryDetails, which reads what OSCQuery devices
// answer. Property: no crash, and the methods stay within their limit.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include "src/common/json_text.h"
#include "src/outputs/osc/osc_query.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const auto json = wsc_server::config::ParseJson(
      std::string_view(reinterpret_cast<const char*>(data), size));
  if (!json.ok()) return 0;
  const auto details = wsc_server::OscQueryDetails(*json, *json);
  if (wsc_server::config::DumpJson(details["methods"]).size() >
      wsc_server::kMaxOscMethodBytes + 2) {
    std::abort();
  }
  return 0;
}
