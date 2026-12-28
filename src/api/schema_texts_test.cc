#include "src/api/schema_texts.h"

#include "gtest/gtest.h"
#include "src/common/config_error.h"

namespace wsc_server {
namespace {

using config::Json;

TEST(SchemaTextsTest, ChoosesTheLanguageTheClientLikesBest) {
  EXPECT_EQ(ChooseLanguage("", ""), "en");
  EXPECT_EQ(ChooseLanguage("", "*"), "en");
  EXPECT_EQ(ChooseLanguage("", "de"), "de");
  EXPECT_EQ(ChooseLanguage("", "de-CH,de;q=0.9,en;q=0.8"), "de");
  EXPECT_EQ(ChooseLanguage("", "en-GB,en;q=0.9,de;q=0.8"), "en");
  EXPECT_EQ(ChooseLanguage("", "en;q=0.5, DE ; q=0.7"), "de");
  // One it does not have is skipped; 0 means "not this one".
  EXPECT_EQ(ChooseLanguage("", "xx,de;q=0.3"), "de");
  EXPECT_EQ(ChooseLanguage("", "xx,de;q=0"), "en");
  EXPECT_EQ(ChooseLanguage("", ",;;q=,de;q=x"), "en");
}

TEST(SchemaTextsTest, AskingForALanguageBeatsTheHeader) {
  EXPECT_EQ(ChooseLanguage("en", "de"), "en");
  EXPECT_EQ(ChooseLanguage("de-AT", "en"), "de");
  EXPECT_EQ(ChooseLanguage("xx", "de"), "en");
}

TEST(SchemaTextsTest, MakesTitlesFromKeysAndKeepsThoseThere) {
  Json schema = Json::parse(R"({
      "properties": {
        "osc_timeout": {"type": "integer"},
        "sacn_sources": {"type": "integer"},
        "max_rate": {"type": "integer"},
        "next": {"type": "string"},
        "devices": {"type": "object", "title": "Mine", "additionalProperties": {
          "properties": {"usb_id": {"type": "string"}}}},
        "list": {"type": "array", "items": {
          "properties": {"kind": {"type": "string"}}}}}})");
  AddTexts(schema, "en");
  const Json& properties = schema["properties"];
  EXPECT_EQ(properties["osc_timeout"]["title"], "OSC timeout");
  EXPECT_EQ(properties["sacn_sources"]["title"], "sACN sources");
  EXPECT_EQ(properties["max_rate"]["title"], "Maximum rate");
  EXPECT_EQ(properties["next"]["title"], "Next hop");
  EXPECT_EQ(properties["devices"]["title"], "Mine");
  EXPECT_EQ(properties["devices"]["additionalProperties"]["properties"]
                      ["usb_id"]["title"],
            "USB ID");
  EXPECT_EQ(properties["list"]["items"]["properties"]["kind"]["title"], "Kind");
  EXPECT_FALSE(schema.contains("title"));
}

TEST(SchemaTextsTest, ATextWithoutATranslationStaysEnglish) {
  Json schema = Json::parse(R"({"properties": {
      "port": {"description": "The port."},
      "name": {"description": "Nobody translated this."}}})");
  AddTexts(schema, "de");
  EXPECT_EQ(schema["properties"]["port"]["description"], "Der Port.");
  EXPECT_EQ(schema["properties"]["name"]["description"],
            "Nobody translated this.");
}

}  // namespace
}  // namespace wsc_server
