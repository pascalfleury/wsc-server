#ifndef WSC_SERVER_TESTING_FAKE_DEVICE_SCANNER_H_
#define WSC_SERVER_TESTING_FAKE_DEVICE_SCANNER_H_

#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "src/usb_dmx/hal/device_scanner.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {

// Reports whatever the test plugged in. Thread-safe: the test plugs while the
// service scans on its strand.
class FakeDeviceScanner final : public DeviceScanner {
 public:
  void Set(std::vector<UsbDeviceInfo> devices) {
    const absl::MutexLock lock(mu_);
    devices_ = std::move(devices);
    served_ = false;
  }
  // Blocks until a scan has returned what was last Set(), or 5 s have passed.
  bool AwaitServed() {
    const absl::MutexLock lock(mu_);
    return mu_.AwaitWithTimeout(absl::Condition(&served_), absl::Seconds(5));
  }
  void Fail(absl::Status status) {
    const absl::MutexLock lock(mu_);
    status_ = std::move(status);
  }

  absl::StatusOr<std::vector<UsbDeviceInfo>> Scan() override {
    const absl::MutexLock lock(mu_);
    if (!status_.ok()) return status_;
    served_ = true;
    return devices_;
  }

 private:
  absl::Mutex mu_;
  std::vector<UsbDeviceInfo> devices_ ABSL_GUARDED_BY(mu_);
  absl::Status status_ ABSL_GUARDED_BY(mu_);
  bool served_ ABSL_GUARDED_BY(mu_) = false;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_TESTING_FAKE_DEVICE_SCANNER_H_
