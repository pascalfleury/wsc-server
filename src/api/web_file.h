#ifndef WSC_SERVER_SRC_API_WEB_FILE_H_
#define WSC_SERVER_SRC_API_WEB_FILE_H_

#include <string_view>

namespace wsc_server {

// A file of the web app, which ApiServer serves as it is. The texts must
// outlive the server.
struct WebFile {
  std::string_view path;  // "/" for the start page, "/main.js"
  std::string_view type;  // the Content-Type
  std::string_view etag;  // with its quotes; another one for other content
  std::string_view gzip;  // the content, compressed
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_API_WEB_FILE_H_
