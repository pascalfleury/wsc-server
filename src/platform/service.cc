#include "src/platform/service.h"

#include <string>
#include <string_view>

#include "absl/strings/str_cat.h"

namespace wsc_server {
namespace {

// A word of a systemd command line: quoted, with \ and " escaped, and %
// and $ doubled so systemd expands neither.
std::string SystemdWord(std::string_view word) {
  std::string quoted = "\"";
  for (const char c : word) {
    if (c == '\\' || c == '"') quoted += '\\';
    if (c == '%' || c == '$') quoted += c;
    quoted += c;
  }
  return quoted + "\"";
}

std::string XmlText(std::string_view text) {
  std::string escaped;
  for (const char c : text) {
    switch (c) {
      case '&':
        escaped += "&amp;";
        break;
      case '<':
        escaped += "&lt;";
        break;
      case '>':
        escaped += "&gt;";
        break;
      default:
        escaped += c;
    }
  }
  return escaped;
}

// An argument as CommandLineToArgvW reads it back: quoted when needed,
// with the backslashes before a quote doubled.
std::string WindowsArg(std::string_view arg) {
  if (!arg.empty() && arg.find_first_of(" \t\"") == std::string_view::npos) {
    return std::string(arg);
  }
  std::string quoted = "\"";
  size_t backslashes = 0;
  for (const char c : arg) {
    if (c == '\\') {
      ++backslashes;
      continue;
    }
    quoted.append(c == '"' ? 2 * backslashes + 1 : backslashes, '\\');
    backslashes = 0;
    quoted += c;
  }
  quoted.append(2 * backslashes, '\\');
  return quoted + "\"";
}

}  // namespace

std::string SystemdUnit(const ServiceSpec& spec) {
  std::string exec = SystemdWord(spec.executable.string());
  for (const std::string& arg : spec.args) {
    absl::StrAppend(&exec, " ", SystemdWord(arg));
  }
  // DynamicUser: no account to create; dialout opens USB DMX ports
  // (packaging/udev).
  return absl::StrCat(
      "[Unit]\n"
      "Description=Web Show Control (WSC) gateway server\n"
      "Wants=network-online.target\n"
      "After=network-online.target\n"
      "\n"
      "[Service]\n"
      "ExecStart=",
      exec,
      "\n"
      "Restart=on-failure\n"
      "DynamicUser=yes\n"
      "SupplementaryGroups=dialout\n"
      "StateDirectory=",
      kServiceName,
      "\n"
      "\n"
      "[Install]\n"
      "WantedBy=multi-user.target\n");
}

std::string LaunchdPlist(const ServiceSpec& spec) {
  std::string arguments = absl::StrCat(
      "    <string>", XmlText(spec.executable.string()), "</string>\n");
  for (const std::string& arg : spec.args) {
    absl::StrAppend(&arguments, "    <string>", XmlText(arg), "</string>\n");
  }
  return absl::StrCat(
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
      "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
      "<plist version=\"1.0\">\n"
      "<dict>\n"
      "  <key>Label</key>\n"
      "  <string>",
      kServiceName,
      "</string>\n"
      "  <key>ProgramArguments</key>\n"
      "  <array>\n",
      arguments,
      "  </array>\n"
      "  <key>RunAtLoad</key>\n"
      "  <true/>\n"
      "  <key>KeepAlive</key>\n"
      "  <dict>\n"
      "    <key>SuccessfulExit</key>\n"
      "    <false/>\n"
      "  </dict>\n"
      "</dict>\n"
      "</plist>\n");
}

std::string WindowsCommandLine(const ServiceSpec& spec) {
  std::string line = WindowsArg(spec.executable.string());
  for (const std::string& arg : spec.args) {
    absl::StrAppend(&line, " ", WindowsArg(arg));
  }
  return line;
}

}  // namespace wsc_server
