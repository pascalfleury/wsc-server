#include "src/core/atomic_file.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include <filesystem>
#include <fstream>
#include <string_view>
#include <system_error>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"

namespace wsc_server {
namespace {

// Forces what was written to `path`, a file or (POSIX) a folder, onto the
// disk.
bool Sync(const std::filesystem::path& path) {
#ifdef _WIN32
  const int fd = _wopen(path.c_str(), _O_RDWR | _O_BINARY);
  if (fd < 0) return false;
  const bool ok = _commit(fd) == 0;
  _close(fd);
#else
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  const bool ok = ::fsync(fd) == 0;
  ::close(fd);
#endif
  return ok;
}

}  // namespace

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
  // A new file, never one left there: that may be a link elsewhere, or
  // belong to someone else.
  std::filesystem::remove(temp, ec);
  if (ec) {
    return absl::UnavailableError(
        absl::StrCat("cannot remove \"", temp.string(), "\": ", ec.message()));
  }
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    out.flush();
    if (!out) {
      return absl::UnavailableError(
          absl::StrCat("cannot write \"", temp.string(), "\""));
    }
  }
  // Else a power cut can leave the renamed file empty.
  if (!Sync(temp)) {
    return absl::UnavailableError(
        absl::StrCat("cannot sync \"", temp.string(), "\""));
  }
  std::filesystem::rename(temp, file, ec);
  if (ec) {
    return absl::UnavailableError(
        absl::StrCat("cannot create \"", file.string(), "\": ", ec.message()));
  }
#ifndef _WIN32
  // Best effort: the new contents are in place either way, so a failure here
  // must not report the save as failed.
  (void)Sync(file.has_parent_path() ? file.parent_path()
                                    : std::filesystem::path("."));
#endif
  return absl::OkStatus();
}

}  // namespace wsc_server
