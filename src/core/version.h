#ifndef WSC_SERVER_SRC_CORE_VERSION_H_
#define WSC_SERVER_SRC_CORE_VERSION_H_

#include <string_view>

namespace wsc_server {

// The server's version: the project version, then "+" and the source
// tree's `git describe` (commit, "-dirty" for uncommitted changes) when it
// was built from a git checkout, e.g. "0.1.0+5798e98-dirty".
std::string_view Version();

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_CORE_VERSION_H_
