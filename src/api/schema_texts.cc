#include "src/api/schema_texts.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/strings/ascii.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "absl/strings/strip.h"
#include "src/common/config_error.h"

namespace wsc_server {
namespace {

using config::Json;

constexpr std::string_view kEnglish = "en";

// Words of keys that a title writes in another way.
constexpr auto kWords =
    std::to_array<std::pair<std::string_view, std::string_view>>(
        {{"api", "API"},       {"artnet", "Art-Net"}, {"dmx", "DMX"},
         {"dmx512", "DMX512"}, {"esta", "ESTA"},      {"id", "ID"},
         {"ip", "IP"},         {"mac", "MAC"},        {"max", "maximum"},
         {"mdns", "mDNS"},     {"midi", "MIDI"},      {"min", "minimum"},
         {"oem", "OEM"},       {"osc", "OSC"},        {"params", "parameters"},
         {"rdm", "RDM"},       {"rdmnet", "RDMnet"},  {"sacn", "sACN"},
         {"uid", "UID"},       {"url", "URL"},        {"usb", "USB"},
         {"wsc", "WSC"}});

// Keys that say too little without the path above them.
constexpr auto kTitles =
    std::to_array<std::pair<std::string_view, std::string_view>>(
        {{"at", "Time"},
         {"exclude", "Universes without RDM"},
         {"first", "First channel"},
         {"held", "Held universes"},
         {"last", "Last channel"},
         {"locks", "Locked ranges"},
         {"next", "Next hop"},
         {"ranges", "Channel ranges"},
         {"rdmnet_broker", "RDMnet Broker"},
         {"running", "Running value"},
         {"saved", "Saved value"},
         {"send_as", "Send as universe"},
         {"strict", "Strict Art-Net 4"},
         {"sync", "ArtSync"}});

template <typename Table>
std::optional<std::string_view> Look(const Table& table, std::string_view key) {
  const auto found = std::ranges::find(
      table, key, [](const auto& entry) { return entry.first; });
  if (found == table.end()) return std::nullopt;
  return found->second;
}

// "osc_timeout" -> "OSC timeout".
std::string TitleOf(std::string_view key) {
  if (const auto title = Look(kTitles, key)) return std::string(*title);
  std::string title;
  for (const std::string_view word : absl::StrSplit(key, '_')) {
    absl::StrAppend(&title, title.empty() ? "" : " ",
                    Look(kWords, word).value_or(word));
  }
  // "sACN" and "mDNS" start with a small letter on purpose.
  if (title.size() < 2 || !absl::ascii_isupper(title[1])) {
    title[0] = absl::ascii_toupper(title[0]);
  }
  return title;
}

void Translate(Json& schema, const Translations& translations) {
  for (const char* keyword : {"title", "description"}) {
    const auto text = schema.find(keyword);
    if (text == schema.end() || !text->is_string()) continue;
    const auto found = translations.find(text->get_ref<const std::string&>());
    if (found != translations.end()) *text = found->second;
  }
}

void AddTexts(Json& schema, const Translations& translations) {
  if (!schema.is_object()) return;
  Translate(schema, translations);
  if (const auto properties = schema.find("properties");
      properties != schema.end()) {
    for (auto& [key, member] : properties->items()) {
      if (!member.contains("title")) member["title"] = TitleOf(key);
      AddTexts(member, translations);
    }
  }
  for (const char* keyword : {"items", "additionalProperties"}) {
    if (const auto members = schema.find(keyword); members != schema.end()) {
      AddTexts(*members, translations);
    }
  }
}

// "de-CH" -> "de".
std::string Primary(std::string_view tag) {
  return absl::AsciiStrToLower(tag.substr(0, tag.find('-')));
}

bool Known(std::string_view language) {
  return language == kEnglish || AllTranslations().contains(language);
}

}  // namespace

const std::map<std::string, Translations, std::less<>>& AllTranslations() {
  static const auto* const all = [] {
    auto* languages = new std::map<std::string, Translations, std::less<>>;
    for (const TextsFile& file : TextsFiles()) {
      languages->emplace(file.language,
                         Json::parse(file.json).get<Translations>());
    }
    return languages;
  }();
  return *all;
}

std::string ChooseLanguage(std::string_view lang,
                           std::string_view accept_language) {
  if (!lang.empty()) {
    std::string language = Primary(lang);
    return Known(language) ? language : std::string(kEnglish);
  }
  std::string best(kEnglish);
  double best_quality = 0;
  for (std::string_view range : absl::StrSplit(accept_language, ',')) {
    const std::vector<std::string_view> parts = absl::StrSplit(range, ';');
    double quality = 1;
    for (size_t i = 1; i < parts.size(); ++i) {
      std::string_view value = absl::StripAsciiWhitespace(parts[i]);
      if (absl::ConsumePrefix(&value, "q=") &&
          !absl::SimpleAtod(value, &quality)) {
        quality = 0;
      }
    }
    std::string language = Primary(absl::StripAsciiWhitespace(parts[0]));
    // Of equal ones the first counts.
    if (quality > best_quality && Known(language)) {
      best = std::move(language);
      best_quality = quality;
    }
  }
  return best;
}

void AddTexts(Json& schema, std::string_view language) {
  static const Translations none;
  const auto translations = AllTranslations().find(language);
  AddTexts(schema, translations != AllTranslations().end()
                       ? translations->second
                       : none);
}

}  // namespace wsc_server
