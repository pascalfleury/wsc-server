#ifndef WSC_SERVER_SRC_WEB_APP_WEB_APP_H_
#define WSC_SERVER_SRC_WEB_APP_WEB_APP_H_

#include <span>

#include "src/api/web_file.h"

namespace wsc_server {

// The files of the web app, inside the program (docs/WEB_APP.org). None when
// it was built without the app.
std::span<const WebFile> WebAppFiles();

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_WEB_APP_WEB_APP_H_
