#ifndef WSC_SERVER_SRC_DISCOVERY_MDNS_ANNOUNCER_H_
#define WSC_SERVER_SRC_DISCOVERY_MDNS_ANNOUNCER_H_

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"

namespace wsc_server {

inline constexpr std::string_view kWscServiceType = "_wsc._tcp";
inline constexpr std::string_view kApiServiceType = "_wsc-api._tcp";

// What the server announces over DNS-SD (F-60, PLATFORM.org "Discovery").
struct Announcement {
  std::string name;     // display name (F-03): the instance name
  std::string id;       // server ID
  std::string version;  // WSC protocol version, e.g. "1.1.0"
  std::vector<std::string> outputs;
  uint16_t port = 0;      // WebSocket endpoint, as kWscServiceType
  uint16_t api_port = 0;  // JSON API, as kApiServiceType
};

using TxtEntries = std::vector<std::pair<std::string, std::string>>;

// `name` cut to 63 bytes (one DNS label) at a UTF-8 character boundary.
std::string InstanceName(std::string_view name);

// The TXT keys of `announcement`: id, name, ver, outputs, api. A value is
// cut at a character boundary so that key=value fits in 255 bytes.
TxtEntries Txt(const Announcement& announcement);

// The TXT record in DNS wire format: each key=value after its length byte.
std::string EncodeTxt(std::span<const std::pair<std::string, std::string>> txt);

// Announces the server through the OS's DNS-SD service (Avahi,
// mDNSResponder, Windows DNS-SD) until it is destroyed: one service of each
// type under the same instance name. The OS renames the instance when
// another one on the network has its name.
class MdnsAnnouncer {
 public:
  // unavailable when the OS service does not take the registration, e.g.
  // when it does not run.
  static absl::StatusOr<std::unique_ptr<MdnsAnnouncer>> Create(
      const asio::any_io_executor& executor, Announcement announcement);

  // Destroy it while no thread runs the executor: the registrations end.
  ~MdnsAnnouncer();
  MdnsAnnouncer(const MdnsAnnouncer&) = delete;
  MdnsAnnouncer& operator=(const MdnsAnnouncer&) = delete;

  // Registers again under `name` (D-29). Thread-safe; failures are logged.
  void Rename(std::string name);

 private:
  struct State;  // per OS
  explicit MdnsAnnouncer(std::unique_ptr<State> state);

  std::unique_ptr<State> state_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_DISCOVERY_MDNS_ANNOUNCER_H_
