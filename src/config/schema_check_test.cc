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

// As in JSON Schema, a pattern matches anywhere unless it is anchored.
TEST(SchemaCheckTest, StringsMatchTheirPattern) {
  const Json schema = {{"type", "string"}, {"pattern", "^[a-z]+:[0-9]+$"}};
  EXPECT_THAT(Codes(CheckSchema(schema, "desk:4516", "/p")), IsEmpty());
  EXPECT_THAT(Codes(CheckSchema(schema, "desk", "/p")),
              ElementsAre("/p pattern"));
  const Json unanchored = {{"type", "string"}, {"pattern", "[0-9]"}};
  EXPECT_THAT(Codes(CheckSchema(unanchored, "a1b", "/p")), IsEmpty());
}

// std::regex recurses per character, so a long text would overflow the stack.
TEST(SchemaCheckTest, DoesNotMatchATextThatIsTooLong) {
  const Json schema = {
      {"type", "string"}, {"maxLength", 8}, {"pattern", "^(a|b)*$"}};
  EXPECT_THAT(Codes(CheckSchema(schema, std::string(1 << 20, 'a'), "/p")),
              ElementsAre("/p maxLength"));
}

// A collection: any key, each value checked against one schema.
const Json kCollection = Json::parse(R"({
  "type": "object",
  "additionalProperties": {
    "type": "object",
    "additionalProperties": false,
    "properties": {"universes": {"type": "array",
                                 "items": {"type": "integer"}}}
  }})");

TEST(SchemaCheckTest, AdditionalPropertiesCanBeASchema) {
  EXPECT_THAT(
      CheckSchema(kCollection, {{"EN1", {{"universes", {1, 2}}}}}, "/d"),
      IsEmpty());
  EXPECT_THAT(Codes(CheckSchema(kCollection,
                                {{"EN1", {{"universes", {"x"}}}},
                                 {"EN2", {{"color", 1}}},
                                 {"EN3", 4}},
                                "/d")),
              ElementsAre("/d/EN1/universes/0 type",
                          "/d/EN2 additionalProperties", "/d/EN3 type"));
}

TEST(SchemaCheckTest, CapsTheSizeOfArraysAndCollections) {
  const Json schema = {{"type", "object"},
                       {"properties",
                        {{"list", {{"type", "array"}, {"maxItems", 2}}},
                         {"map", {{"type", "object"}, {"maxProperties", 1}}}}}};
  EXPECT_THAT(CheckSchema(schema, {{"list", {1, 2}}, {"map", {{"a", 1}}}}, ""),
              IsEmpty());
  const std::vector<ValueError> errors = CheckSchema(
      schema, {{"list", {1, 2, 3}}, {"map", {{"a", 1}, {"b", 2}}}}, "");
  EXPECT_THAT(Codes(errors),
              ElementsAre("/list maxItems", "/map maxProperties"));
  EXPECT_EQ(errors[0].params, Json({{"value", 3}, {"limit", 2}}));
}

TEST(SchemaCheckTest, FaultsAreUnboundedValuesAndUnknownKeywords) {
  EXPECT_THAT(SchemaFaults(kSchema, "/x"),
              ElementsAre("/x/routes: an array without maxItems",
                          "/x/routes/items: a number without minimum and "
                          "maximum, or enum"));
  EXPECT_THAT(SchemaFaults(Json::parse(R"({
        "type": "object", "maxProperties": 4, "x-restart": true,
        "additionalProperties": {"type": ["string", "null"], "format": "ip"}
      })"),
                           "/y"),
              ElementsAre("/y/*: \"format\" is not checked",
                          "/y/*: a string without maxLength or enum"));
  EXPECT_THAT(SchemaFaults({{"type", "object"}}, ""),
              ElementsAre("/: an object open to any key"));
  EXPECT_THAT(SchemaFaults({{"enum", {1, "a"}}}, ""), IsEmpty());
}

TEST(SchemaCheckTest, SubSchemaFindsACollectionsMembers) {
  const std::vector<std::string> member = {"EN1", "universes"};
  const Json* schema = SubSchema(kCollection, member);
  ASSERT_NE(schema, nullptr);
  EXPECT_EQ((*schema)["type"], "array");
}

}  // namespace
}  // namespace wsc_server::config
