#ifndef WSC_SERVER_LIBWSC_SERVER_UTF8_H_
#define WSC_SERVER_LIBWSC_SERVER_UTF8_H_

#include <cstddef>
#include <string_view>

namespace wsc_server {

// `text` cut to at most `max` bytes, before a UTF-8 continuation byte.
inline std::string_view CutUtf8(std::string_view text, size_t max) {
  if (text.size() <= max) return text;
  size_t end = max;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
    --end;
  }
  return text.substr(0, end);
}

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_UTF8_H_
