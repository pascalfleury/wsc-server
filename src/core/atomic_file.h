#ifndef WSC_SERVER_SRC_CORE_ATOMIC_FILE_H_
#define WSC_SERVER_SRC_CORE_ATOMIC_FILE_H_

#include <filesystem>
#include <string_view>

#include "absl/status/status.h"

namespace wsc_server {

// Replaces `file` with `contents`: writes a temporary file next to it and
// renames it over `file`, so a crash leaves either the old or the new
// contents, never a mix. Creates the parent directories.
absl::Status WriteFileAtomically(const std::filesystem::path& file,
                                 std::string_view contents);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_CORE_ATOMIC_FILE_H_
