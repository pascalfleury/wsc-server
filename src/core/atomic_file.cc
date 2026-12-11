#include "src/core/atomic_file.h"

#include <filesystem>
#include <fstream>
#include <string_view>
#include <system_error>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"

namespace wsc_server {

absl::Status WriteFileAtomically(const std::filesystem::path& file,
                                 std::string_view contents) {
  std::error_code ec;
  if (file.has_parent_path()) {
    std::filesystem::create_directories(file.parent_path(), ec);
    if (ec) {
      return absl::UnavailableError(absl::StrCat("cannot create \"",
                                                 file.parent_path().string(),
                                                 "\": ", ec.message()));
    }
  }
  std::filesystem::path temp = file;
  temp += ".tmp";  // appends to the file name, no separator
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    out.flush();
    if (!out) {
      return absl::UnavailableError(
          absl::StrCat("cannot write \"", temp.string(), "\""));
    }
  }
  std::filesystem::rename(temp, file, ec);
  if (ec) {
    return absl::UnavailableError(
        absl::StrCat("cannot create \"", file.string(), "\": ", ec.message()));
  }
  return absl::OkStatus();
}

}  // namespace wsc_server
