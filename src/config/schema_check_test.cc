#include "src/config/schema_check.h"

#include <string>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server::config {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

std::vector<std::string> Codes(const std::vector<ValueError>& errors) {
  std::vector<std::string> codes;
  codes.reserve(errors.size());
  for (const ValueError& e : errors) codes.push_back(e.path + " " + e.code);
  return codes;
}

const Json kSchema = Json::parse(R"({
  "type": "object",
  "additionalProperties": false,
  "required": ["merge"],
  "properties": {
    "merge": {"type": "string", "enum": ["htp", "ltp"]},
    "port": {"type": "integer", "minimum": 0, "maximum": 65535,
             "x-restart": true},
    "name": {"type": "string", "minLength": 1, "maxLength": 3},
    "routes": {"type": "array", "items": {"type": "integer"}}
  }})");

TEST(SchemaCheckTest, AcceptsAValidValue) {
  EXPECT_THAT(CheckSchema(kSchema,
                          {{"merge", "ltp"},
                           {"port", 4516},
                           {"name", "äöü"},  // 3 characters, 6 bytes
                           {"routes", {1, 2}}},
                          "/x"),
              IsEmpty());
}

TEST(SchemaCheckTest, ReportsEachBrokenRuleWithItsKeyword) {
  EXPECT_THAT(
      Codes(CheckSchema(kSchema,
                        {{"merge", "xtp"},
                         {"port", 70000},
                         {"name", ""},
                         {"routes", {1, "two"}},
                         {"color", "red"}},
                        "/x")),
      ElementsAre("/x additionalProperties", "/x/merge enum",
                  "/x/name minLength", "/x/port maximum", "/x/routes/1 type"));
  EXPECT_THAT(Codes(CheckSchema(kSchema, {{"port", -1}, {"name", "long"}}, "")),
              ElementsAre(" required", "/name maxLength", "/port minimum"));
}

TEST(SchemaCheckTest, ParamsCarryTheValuesForTheMessage) {
  const std::vector<ValueError> errors =
      CheckSchema(kSchema, {{"merge", "xtp"}}, "/x");
  ASSERT_EQ(errors.size(), 1u);
  EXPECT_EQ(errors[0].params,
            Json({{"value", "xtp"}, {"allowed", {"htp", "ltp"}}}));
  EXPECT_EQ(errors[0].message, "\"xtp\" is not one of htp, ltp");
}

TEST(SchemaCheckTest, WrongTypeStopsFurtherChecksOfThatValue) {
  EXPECT_THAT(Codes(CheckSchema(kSchema, {{"merge", 3}}, "")),
              ElementsAre("/merge type"));
  EXPECT_THAT(Codes(CheckSchema(kSchema, "text", "")), ElementsAre(" type"));
}

TEST(SchemaCheckTest, LimitsWorkFromSchemasBuiltInCode) {
  // Json built from C++ literals holds signed integers.
  const Json schema = {{"type", "string"}, {"minLength", 1}, {"maxLength", 2}};
  EXPECT_THAT(Codes(CheckSchema(schema, "", "/n")),
              ElementsAre("/n minLength"));
  EXPECT_THAT(Codes(CheckSchema(schema, "abc", "/n")),
              ElementsAre("/n maxLength"));
}

}  // namespace
}  // namespace wsc_server::config
