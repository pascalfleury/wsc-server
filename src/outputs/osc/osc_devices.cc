#include "src/outputs/osc/osc_devices.h"

#include <algorithm>
#include <map>
#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/clock.h"
#include "src/common/config_error.h"
#include "src/common/host_port.h"
#include "src/discovery/mdns_browser.h"
#include "src/outputs/osc/osc_query.h"
#include "src/platform/call_or_stop.h"

namespace wsc_server {

using config::Json;

OscDevices::OscDevices(DeviceTable& devices, Live<absl::Duration> refresh,
                       Live<absl::Duration> timeout)
    : devices_(devices),
      refresh_(refresh),
      timeout_(timeout),
      thread_([this](const std::stop_token& stop) { Run(stop); }) {}

OscDevices::~OscDevices() {
  thread_.request_stop();
  {
    // Makes the wait in Run() look at the token again.
    const absl::MutexLock lock(mutex_);
  }
  thread_.join();
}

void OscDevices::OnServices(const std::vector<MdnsService>& services) {
  const absl::MutexLock lock(mutex_);
  std::map<MdnsServiceKey, Known> now;
  for (const MdnsService& service : services) {
    Known& entry = now[service.key];
    if (const auto before = known_.find(service.key);
        before != known_.end() && before->second.service == service) {
      entry = std::move(before->second);
    } else {
      entry.service = service;
    }
  }
  known_ = std::move(now);
  changed_ = true;
  Publish();
}

void OscDevices::Run(const std::stop_token& stop) {
  // The setting may change meanwhile: look again this often.
  constexpr absl::Duration kLook = absl::Seconds(5);
  const SystemClock clock;
  absl::Time refreshed = clock.Now();
  while (!stop.stop_requested()) {
    std::vector<MdnsService> ask;
    {
      const auto wake = [this, &stop]() ABSL_SHARED_LOCKS_REQUIRED(mutex_) {
        return changed_ || stop.stop_requested();
      };
      const absl::MutexLock lock(mutex_);
      mutex_.AwaitWithTimeout(
          absl::Condition(&wake),
          std::min(refreshed + refresh_.Get() - clock.Now(), kLook));
      changed_ = false;
      const bool all = clock.Now() >= refreshed + refresh_.Get();
      if (all) refreshed = clock.Now();
      for (const auto& [key, known] : known_) {
        if (key.type == kOscQueryType && (all || !known.asked)) {
          ask.push_back(known.service);
        }
      }
    }
    // shortcut: one after the other, and a silent device holds up the others
    // for its timeout; ask several at once when networks have dozens of them.
    for (const MdnsService& service : ask) {
      if (stop.stop_requested()) return;
      Ask(service, stop);
    }
  }
}

void OscDevices::Ask(const MdnsService& service, const std::stop_token& stop) {
  std::optional<absl::StatusOr<Json>> answer = CallOrStop(
      stop,
      [server = HostPort{.host = service.host, .port = service.port},
       timeout = timeout_.Get()] { return FetchOscQuery(server, timeout); });
  if (!answer) return;
  absl::StatusOr<Json>& details = *answer;
  LOG_IF_EVERY_N_SEC(INFO, !details.ok(), 60)
      << "OSCQuery at " << UrlHost(service.host) << ":" << service.port << ": "
      << details.status();
  const absl::MutexLock lock(mutex_);
  const auto known = known_.find(service.key);
  if (known == known_.end() || known->second.service != service) return;
  known->second.asked = true;
  // One that does not answer now keeps what it said before.
  if (!details.ok()) return;
  known->second.details = *std::move(details);
  Publish();
}

void OscDevices::Publish() {
  std::vector<DeviceTable::Device> devices;
  devices.reserve(known_.size());
  for (const auto& [key, known] : known_) {
    devices.push_back({.id = absl::StrCat(key.name, ".", key.type),
                       .name = key.name,
                       .address = {{"host", known.service.host},
                                   {"port", known.service.port},
                                   {"service", key.type}},
                       .details = known.details});
  }
  devices_.Replace(devices);
}

}  // namespace wsc_server
