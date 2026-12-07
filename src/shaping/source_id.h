#ifndef WSC_SERVER_SRC_SHAPING_SOURCE_ID_H_
#define WSC_SERVER_SRC_SHAPING_SOURCE_ID_H_

#include <cstdint>

namespace wsc_server {

// Who sent a message: a session, or one universe of the E1.31 input. The
// arbiters merge per source (D-22). Allocated by Router::AddSource().
// NOLINTNEXTLINE(performance-enum-size): ids are counted up at run time
enum class SourceId : uint64_t { kNone = 0 };

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_SOURCE_ID_H_
