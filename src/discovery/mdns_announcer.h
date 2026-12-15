#ifndef WSC_SERVER_SRC_DISCOVERY_MDNS_ANNOUNCER_H_
#define WSC_SERVER_SRC_DISCOVERY_MDNS_ANNOUNCER_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "absl/status/status.h"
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
  // The address both listen on: announced on its interface only. Empty,
  // 0.0.0.0 or ::: all addresses, announced on every interface.
  std::string address;

  bool operator==(const Announcement&) const = default;
};

using TxtEntries = std::vector<std::pair<std::string, std::string>>;

// `name` cut to 63 bytes (one DNS label) at a UTF-8 character boundary;
// from `number` 2 on with " (number)" after it, as responders rename on a
// conflict.
std::string InstanceName(std::string_view name, int number = 1);

// The TXT keys of `announcement`: id, name, ver, outputs, api. A value is
// cut at a character boundary so that key=value fits in 255 bytes.
TxtEntries Txt(const Announcement& announcement);

// The TXT record in DNS wire format: each key=value after its length byte.
std::string EncodeTxt(std::span<const std::pair<std::string, std::string>> txt);

// One registration of an announcement with the OS's DNS-SD service, defined
// per OS: both service types under one instance name, until it is deleted.
struct MdnsRegistration;
struct MdnsRegistrationDeleter {
  void operator()(MdnsRegistration* registration) const;
};
using MdnsRegistrationPtr =
    std::unique_ptr<MdnsRegistration, MdnsRegistrationDeleter>;
// unavailable when the OS service does not take it, e.g. when it does not
// run. Its replies are handled on `executor`, which runs one thread.
// `on_failed` runs there when the registration ends by itself, e.g. because
// the OS service stopped, maybe once per service type; it must not delete the
// registration. Windows only logs such a failure.
absl::StatusOr<MdnsRegistrationPtr> RegisterMdns(
    const asio::any_io_executor& executor, const Announcement& announcement,
    const std::function<void(absl::Status)>& on_failed);

// Announces the server through the OS's DNS-SD service (Avahi,
// mDNSResponder, Windows DNS-SD) until it is destroyed, on a thread of its
// own. The OS renames the instance when another one on the network has its
// name. While the OS service does not take the registration, the announcer
// tries again every 10 s.
class MdnsAnnouncer {
 public:
  explicit MdnsAnnouncer(Announcement announcement);
  ~MdnsAnnouncer();
  MdnsAnnouncer(const MdnsAnnouncer&) = delete;
  MdnsAnnouncer& operator=(const MdnsAnnouncer&) = delete;

  // Registers again when `announcement` differs from the one announced, or
  // when the last registration failed (D-29). Thread-safe and does not
  // wait.
  void Update(Announcement announcement);

 private:
  void Register();
  void Fail(const absl::Status& status);

  // Declaration order is teardown order in reverse: the thread is joined,
  // then the registration ends, then the io_context goes.
  asio::io_context io_;
  asio::executor_work_guard<asio::io_context::executor_type> work_;
  asio::steady_timer retry_;          // on the thread
  Announcement announcement_;         // on the thread
  bool failing_ = false;              // on the thread; logged already
  MdnsRegistrationPtr registration_;  // on the thread; null when it failed
  std::jthread thread_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_DISCOVERY_MDNS_ANNOUNCER_H_
