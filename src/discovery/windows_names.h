#ifndef WSC_SERVER_SRC_DISCOVERY_WINDOWS_NAMES_H_
#define WSC_SERVER_SRC_DISCOVERY_WINDOWS_NAMES_H_

#include <string>
#include <string_view>

namespace wsc_server {

std::wstring Wide(std::string_view utf8);
std::string Utf8(std::wstring_view wide);

// A DNS label in a name: . and \ escaped, and back.
std::string EscapeLabel(std::string_view label);
std::string UnescapeLabel(std::string_view escaped);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_DISCOVERY_WINDOWS_NAMES_H_
