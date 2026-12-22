#include "src/outputs/osc/osc_query.h"

#include <cstddef>
#include <string>

#include "gtest/gtest.h"
#include "src/common/config_error.h"
#include "src/common/json_text.h"

namespace wsc_server {
namespace {

using config::Json;

// The example of the OSCQuery proposal, shortened.
TEST(OscQueryTest, ListsTheMethodsWithoutTheirValues) {
  const Json root = Json::parse(R"({
    "FULL_PATH": "/", "ACCESS": 0, "CONTENTS": {
      "foo": {"DESCRIPTION": "one float", "FULL_PATH": "/foo", "ACCESS": 1,
              "TYPE": "f", "VALUE": [0.5], "RANGE": [{"MIN": 0, "MAX": 100}]},
      "baz": {"FULL_PATH": "/baz", "ACCESS": 0, "CONTENTS": {
        "qux": {"FULL_PATH": "/baz/qux", "TYPE": "s"}}}}})");
  const Json host =
      Json::parse(R"({"NAME": "Desk", "OSC_PORT": 9000, "OSC_IP": "10.0.0.8",
                      "OSC_TRANSPORT": "UDP", "EXTENSIONS": {}})");
  EXPECT_EQ(OscQueryDetails(host, root), Json::parse(R"({
    "osc_port": 9000, "osc_ip": "10.0.0.8", "osc_transport": "UDP",
    "methods": [
      {"path": "/baz/qux", "type": "s"},
      {"path": "/foo", "type": "f", "access": 1, "description": "one float",
       "range": [{"MIN": 0, "MAX": 100}]}]})"));
}

TEST(OscQueryTest, LeavesOutWhatHasTheWrongType) {
  const Json root = Json::parse(R"({
    "FULL_PATH": 7, "TYPE": "f", "CONTENTS": {
      "a": 3, "b": {"FULL_PATH": "/b", "TYPE": 1, "CONTENTS": []},
      "c": {"FULL_PATH": "/c", "TYPE": "i", "ACCESS": "x", "RANGE": 1,
            "DESCRIPTION": {}}}})");
  const Json host = Json::parse(R"({"OSC_PORT": "9000", "OSC_IP": 1})");
  EXPECT_EQ(OscQueryDetails(host, root),
            Json::parse(R"({"methods": [{"path": "/c", "type": "i"}]})"));
  EXPECT_EQ(OscQueryDetails(Json(), Json::array()),
            Json::parse(R"({"methods": []})"));
}

TEST(OscQueryTest, BoundsTheMethods) {
  Json root = {{"CONTENTS", Json::object()}};
  for (int i = 0; i < 3000; ++i) {
    const std::string name = "m" + std::to_string(i);
    root["CONTENTS"][name] = {{"FULL_PATH", "/" + name}, {"TYPE", "f"}};
  }
  const Json details = OscQueryDetails(Json(), root);
  EXPECT_LE(config::DumpJson(details["methods"]).size(),
            kMaxOscMethodBytes + 2);
  EXPECT_EQ(
      details["methods"].size() + details["methods_left_out"].get<size_t>(),
      3000u);
}

}  // namespace
}  // namespace wsc_server
