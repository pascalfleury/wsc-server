#ifndef WSC_SERVER_SRC_OUTPUTS_OSC_OSC_DEVICES_H_
#define WSC_SERVER_SRC_OUTPUTS_OSC_OSC_DEVICES_H_

#include <array>
#include <map>
#include <stop_token>
#include <string_view>
#include <thread>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/common/config_error.h"
#include "src/discovery/mdns_browser.h"
#include "src/outputs/device_table.h"

namespace wsc_server {

// The OSC devices that announce themselves over DNS-SD, into a DeviceTable.
// Those with OSCQuery are asked for their methods, on a thread of its own:
// when they appear, and again every `refresh`. Thread-safe.
class OscDevices {
 public:
  static constexpr std::string_view kOscQueryType = "_oscjson._tcp";
  // The service types to browse.
  static constexpr std::array<std::string_view, 3> kServiceTypes = {
      "_osc._udp", "_osc._tcp", kOscQueryType};

  // `timeout`: how long a device may take (FetchOscQuery()). `devices` must
  // outlive this.
  OscDevices(DeviceTable& devices, Live<absl::Duration> refresh,
             Live<absl::Duration> timeout);
  ~OscDevices();
  OscDevices(const OscDevices&) = delete;
  OscDevices& operator=(const OscDevices&) = delete;

  // All services there are now (MdnsBrowser::OnChange).
  void OnServices(const std::vector<MdnsService>& services)
      ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  struct Known {
    MdnsService service;
    bool asked = false;    // since it appeared or moved
    config::Json details;  // null: not known
  };

  void Run(const std::stop_token& stop) ABSL_LOCKS_EXCLUDED(mutex_);
  // Asks one device and notes its answer.
  void Ask(const MdnsService& service, const std::stop_token& stop)
      ABSL_LOCKS_EXCLUDED(mutex_);
  void Publish() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);

  DeviceTable& devices_;
  const Live<absl::Duration> refresh_;
  const Live<absl::Duration> timeout_;
  absl::Mutex mutex_;
  std::map<MdnsServiceKey, Known> known_ ABSL_GUARDED_BY(mutex_);
  bool changed_ ABSL_GUARDED_BY(mutex_) = false;
  std::jthread thread_;  // last: it uses the members above
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_OSC_OSC_DEVICES_H_
