#ifndef WSC_SERVER_SRC_API_SCHEMA_TEXTS_H_
#define WSC_SERVER_SRC_API_SCHEMA_TEXTS_H_

#include <map>
#include <span>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"
#include "src/common/config_error.h"

// The texts of the schemas that people read: titles, and the translations of
// titles and descriptions (CONFIG.org, "Schemas"). The schemas in the code are
// in English; src/api/texts/<language>.json translates each English text.
namespace wsc_server {

// A file of src/api/texts, as cmake/EmbedTexts.cmake puts it in the program.
struct TextsFile {
  std::string_view language;  // "de"
  std::string_view json;      // an object: English text -> translation
};
std::span<const TextsFile> TextsFiles();

// Translations by English text.
using Translations = std::map<std::string, std::string, std::less<>>;
// Of each language but English.
const std::map<std::string, Translations, std::less<>>& AllTranslations();

// The language for a client that asks for `lang` or, when that is empty,
// sends the header `accept_language`: the one it likes best of those there
// are, "en" when there is none.
std::string ChooseLanguage(std::string_view lang,
                           std::string_view accept_language);

// Gives each property in `schema` without a "title" one made from its key,
// then translates the titles and descriptions. A text without a translation
// stays English.
void AddTexts(config::Json& schema, std::string_view language);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_API_SCHEMA_TEXTS_H_
