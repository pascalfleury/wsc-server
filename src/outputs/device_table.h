#ifndef WSC_SERVER_SRC_OUTPUTS_DEVICE_TABLE_H_
#define WSC_SERVER_SRC_OUTPUTS_DEVICE_TABLE_H_

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/functional/any_invocable.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/packet_handler.h"
#include "src/common/config_error.h"

namespace wsc_server {

// The answer to a DISCOVER that lists `entries` (CODEC.org): a JSON array.
// PARTIAL when they are too many for one answer: then the last ones come
// without their details, or not at all.
QueryAnswer DeviceListAnswer(std::span<const config::Json> entries);

// The devices found behind one protocol (F-53, ADAPTERS.org "Downstream
// discovery"), as DISCOVER, the info tree and the feedback show them. Whoever
// fills it bounds how many there are. Thread-safe.
class DeviceTable {
 public:
  // Text may be as the device sent it; what is not UTF-8 is replaced.
  struct Device {
    std::string id;    // stable: later changes refer to it
    std::string name;  // empty: not known
    config::Json address;
    config::Json details;  // null: none known
  };
  // A device came or changed (its entry), or is gone (null). Runs under the
  // table's lock: it must not use the table.
  using OnChange =
      absl::AnyInvocable<void(std::string_view id, const config::Json& entry)>;

  // `narrowed_by`: the kinds of TD address, besides NONE, that Answer() takes.
  DeviceTable(std::string_view protocol, std::vector<wsc::AddrType> narrowed_by,
              OnChange on_change);

  void Put(const Device& device) ABSL_LOCKS_EXCLUDED(mutex_);
  void Remove(const std::string& id) ABSL_LOCKS_EXCLUDED(mutex_);
  // These and no others.
  void Replace(const std::vector<Device>& devices) ABSL_LOCKS_EXCLUDED(mutex_);

  // An array of {"protocol", "id", "name", "address", "details"}, by ID.
  [[nodiscard]] config::Json Entries() const ABSL_LOCKS_EXCLUDED(mutex_);

  // The answer to a STATE_QUERY with a TD: of DISCOVER, the devices that the
  // TD address reaches ("ip", "usb" or "port_index" of their address); of
  // other types, NOT_SUPPORTED. VALIDATION_FAILED for another kind of address.
  [[nodiscard]] absl::StatusOr<QueryAnswer> Answer(
      const wsc::Packet& packet) const ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  void PutLocked(const Device& device) ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);

  const std::string protocol_;
  const std::vector<wsc::AddrType> narrowed_by_;
  mutable absl::Mutex mutex_;
  OnChange on_change_ ABSL_GUARDED_BY(mutex_);
  std::map<std::string, config::Json> entries_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_DEVICE_TABLE_H_
