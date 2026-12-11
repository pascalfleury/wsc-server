#include "src/core/identity.h"

#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

#include "absl/status/status.h"
#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "src/core/atomic_file.h"

namespace wsc_server {
namespace {

constexpr std::string_view kIdFileName = "server-id";

// Quotes a path for error messages, so names with spaces stay readable.
std::string Quoted(const std::filesystem::path& p) {
  return absl::StrCat("\"", p.string(), "\"");
}

absl::StatusOr<Uuid> Load(const std::filesystem::path& file) {
  std::ifstream in(file);
  std::string line;
  if (!std::getline(in, line)) {
    return absl::DataLossError(
        absl::StrCat("cannot read server ID from ", Quoted(file)));
  }
  auto id = Uuid::Parse(absl::StripAsciiWhitespace(line));
  if (!id.ok()) {
    return absl::DataLossError(absl::StrCat(
        "invalid server ID in ", Quoted(file), ": ", id.status().message()));
  }
  return id;
}

}  // namespace

absl::StatusOr<Uuid> LoadOrCreateServerId(
    const std::filesystem::path& state_dir, absl::BitGenRef gen) {
  const std::filesystem::path file = state_dir / kIdFileName;
  std::error_code ec;
  if (std::filesystem::exists(file, ec)) return Load(file);
  if (ec) {
    return absl::UnavailableError(
        absl::StrCat("cannot access ", Quoted(file), ": ", ec.message()));
  }

  // A crash never leaves a partial ID.
  const Uuid id = Uuid::GenerateV4(gen);
  if (absl::Status status =
          WriteFileAtomically(file, absl::StrCat(id.ToString(), "\n"));
      !status.ok()) {
    return status;
  }
  return id;
}

}  // namespace wsc_server
