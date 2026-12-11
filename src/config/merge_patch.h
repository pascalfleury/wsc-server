#ifndef WSC_SERVER_SRC_CONFIG_MERGE_PATCH_H_
#define WSC_SERVER_SRC_CONFIG_MERGE_PATCH_H_

#include "src/config/json_pointer.h"

namespace wsc_server::config {

// The JSON Merge Patch (RFC 7386) that turns `from` into `to`: null for a
// removed key, the new value for a changed one, recursing into objects;
// arrays and other values are replaced whole. A null in `to` reads as a
// removed key, which is all a merge patch can say. Empty object: no change.
Json MergeDiff(const Json& from, const Json& to);

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_CONFIG_MERGE_PATCH_H_
