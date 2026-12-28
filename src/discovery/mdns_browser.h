#ifndef WSC_SERVER_SRC_DISCOVERY_MDNS_BROWSER_H_
#define WSC_SERVER_SRC_DISCOVERY_MDNS_BROWSER_H_

#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "absl/container/btree_map.h"
#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/value.h"
#include "src/discovery/mdns_announcer.h"

namespace wsc_server {

// What names a service on the local network.
struct MdnsServiceKey {
  std::string type;  // e.g. "_osc._udp"
  std::string name;  // the instance name

  auto operator<=>(const MdnsServiceKey&) const = default;
};

// A service another program announces over DNS-SD. The strings are as the
// device sent them and may not be UTF-8.
struct MdnsService {
  MdnsServiceKey key;
  std::string host;  // e.g. "desk.local": the system resolves it
  uint16_t port = 0;
  TxtEntries txt;

  bool operator==(const MdnsService&) const = default;
};

// The services found so far. One that answers on several network interfaces
// is listed once.
class MdnsServiceTable {
 public:
  // Anybody on the network can announce services: one more than
  // `max_services` is left out until another goes.
  explicit MdnsServiceTable(Live<size_t> max_services) : max_(max_services) {}

  // Both return whether Services() changed.
  bool Add(uint32_t interface_index, MdnsService service);
  bool Remove(uint32_t interface_index, const MdnsServiceKey& key);
  void Clear() {
    services_.clear();
    waiting_.clear();
  }

  // Ordered by type and name.
  [[nodiscard]] std::vector<MdnsService> Services() const;

 private:
  // Per service, what each interface index reports; never empty.
  using Reports =
      absl::btree_map<MdnsServiceKey, absl::btree_map<uint32_t, MdnsService>>;

  // Lists services that wait, while there is room; whether there was one.
  bool TakeWaiting();

  Live<size_t> max_;
  Reports services_;
  // Left out, for when another goes: the OS reports a service once. At most
  // `max_` too, further ones are forgotten.
  Reports waiting_;
};

// What an MdnsBrowse reports, on its executor.
struct MdnsBrowseEvents {
  // Found, or found again with other values.
  absl::AnyInvocable<void(uint32_t interface_index, MdnsService)> added;
  absl::AnyInvocable<void(uint32_t interface_index, const MdnsServiceKey&)>
      removed;
  // The OS service stopped answering: no more events. The browse may not be
  // deleted from inside this call.
  absl::AnyInvocable<void(absl::Status)> failed;
};

// One browse through the OS's DNS-SD service, defined per OS, until it is
// deleted.
struct MdnsBrowse;
struct MdnsBrowseDeleter {
  void operator()(MdnsBrowse* browse) const;
};
using MdnsBrowsePtr = std::unique_ptr<MdnsBrowse, MdnsBrowseDeleter>;
// unavailable when the OS service does not take it, e.g. when it does not
// run. `executor` runs one thread, or is a strand; the browse is deleted on it,
// or once it has stopped. An instance's resolve runs as long as the instance is
// there, so a changed port or TXT record is reported, for at most
// `max_resolves` instances at once; one more is resolved once. (Avahi opens a
// D-Bus connection for each resolve, and D-Bus allows 256 per user.)
absl::StatusOr<MdnsBrowsePtr> BrowseMdns(const asio::any_io_executor& executor,
                                         std::span<const std::string> types,
                                         MdnsBrowseEvents events,
                                         size_t max_resolves = 128);

// Keeps the list of the services of some types on the local network, on a
// thread of its own. While the OS service does not run the list is empty,
// and the browser tries again every 10 s.
class MdnsBrowser {
 public:
  // All services present, after each change. Runs on the browser's thread and
  // must not delete the browser.
  using OnChange = absl::AnyInvocable<void(const std::vector<MdnsService>&)>;

  // `types`: e.g. "_osc._udp"; at most `max_services` (MdnsServiceTable).
  MdnsBrowser(std::vector<std::string> types, Live<size_t> max_services,
              OnChange on_change);
  ~MdnsBrowser();
  MdnsBrowser(const MdnsBrowser&) = delete;
  MdnsBrowser& operator=(const MdnsBrowser&) = delete;

 private:
  void Start();
  void Fail(const absl::Status& status);

  const std::vector<std::string> types_;
  // The rest is used on the thread only.
  OnChange on_change_;
  MdnsServiceTable table_;
  bool failing_ = false;  // logged, until a browse starts
  // Declaration order is teardown order in reverse: the thread is joined,
  // then the browse ends, then the io_context goes.
  asio::io_context io_;
  asio::executor_work_guard<asio::io_context::executor_type> work_;
  asio::steady_timer retry_;
  MdnsBrowsePtr browse_;
  std::jthread thread_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_DISCOVERY_MDNS_BROWSER_H_
