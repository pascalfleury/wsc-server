#include "src/outputs/device_table.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/common/json_text.h"

namespace wsc_server {
namespace {

using config::Json;

// What fits in the data of a STATE_ANSWER (CODEC.org).
constexpr size_t kMaxAnswer = 65527;
// Of what devices send, which ParseJson() took at its own limit, and the
// levels of an entry around it.
constexpr int kMaxEntryDepth = config::kMaxDepth + 8;

// Whether the device at `address` is one that the TD address names.
bool IsAt(const Json& address, wsc::AddrType type, std::span<const uint8_t> a) {
  if (type == wsc::AddrType::kIpv4 && a.size() >= 4) {  // the port: not used
    return address.value("ip", "") ==
           absl::StrCat(a[0], ".", a[1], ".", a[2], ".", a[3]);
  }
  if (type == wsc::AddrType::kUsb && a.size() >= 4) {
    return address.value("usb", "") ==
           std::format("{:02x}{:02x}:{:02x}{:02x}", a[0], a[1], a[2], a[3]);
  }
  if (type == wsc::AddrType::kSerial && !a.empty()) {
    const auto ports = address.find("port_index");
    return ports != address.end() &&
           std::ranges::find(*ports, Json(a[0])) != ports->end();
  }
  return false;
}

}  // namespace

QueryAnswer DeviceListAnswer(std::span<const Json> entries) {
  QueryAnswer answer = {.status = wsc::AnswerStatus::kSuccess,
                        .format = wsc::AnswerFormat::kJson,
                        .data = {}};
  std::string text = "[";
  // With the comma and the closing bracket.
  const auto fits = [&text](const std::string& entry) {
    return text.size() + entry.size() + 2 <= kMaxAnswer;
  };
  for (const Json& entry : entries) {
    std::string item = config::DumpJson(entry);
    if (!fits(item)) {
      answer.status = wsc::AnswerStatus::kPartial;
      Json brief = entry;
      brief.erase("details");
      item = config::DumpJson(brief);
      if (!fits(item)) break;
    }
    if (text.size() > 1) text += ',';
    text += item;
  }
  text += ']';
  answer.data.assign(text.begin(), text.end());
  return answer;
}

DeviceTable::DeviceTable(std::string_view protocol,
                         std::vector<wsc::AddrType> narrowed_by,
                         OnChange on_change)
    : protocol_(protocol),
      narrowed_by_(std::move(narrowed_by)),
      on_change_(std::move(on_change)) {}

void DeviceTable::Put(const Device& device) {
  const absl::MutexLock lock(mutex_);
  PutLocked(device);
}

void DeviceTable::PutLocked(const Device& device) {
  Json entry = {
      {"protocol", protocol_}, {"id", device.id}, {"address", device.address}};
  if (!device.name.empty()) entry["name"] = device.name;
  if (!device.details.is_null()) entry["details"] = device.details;
  if (const auto known = entries_.find(device.id);
      known != entries_.end() && known->second == entry) {
    return;  // the usual case: a device that is still there
  }
  // Makes all text in it UTF-8, for whoever dumps it.
  absl::StatusOr<Json> clean =
      config::ParseJson(config::DumpJson(entry), kMaxEntryDepth);
  if (!clean.ok()) return;
  Json& known = entries_[device.id];
  if (known == *clean) return;
  known = *std::move(clean);
  if (on_change_) on_change_(known["id"].get<std::string>(), known);
}

void DeviceTable::Remove(const std::string& id) {
  const absl::MutexLock lock(mutex_);
  const auto known = entries_.find(id);
  if (known == entries_.end()) return;
  const std::string shown = known->second["id"].get<std::string>();
  entries_.erase(known);
  if (on_change_) on_change_(shown, Json());
}

void DeviceTable::Replace(const std::vector<Device>& devices) {
  std::set<std::string_view> ids;
  for (const Device& device : devices) ids.insert(device.id);
  const absl::MutexLock lock(mutex_);
  std::erase_if(entries_, [&](const auto& known) {
    if (ids.contains(known.first)) return false;
    if (on_change_) {
      on_change_(known.second["id"].template get<std::string>(), Json());
    }
    return true;
  });
  for (const Device& device : devices) PutLocked(device);
}

Json DeviceTable::Entries() const {
  Json list = Json::array();
  const absl::MutexLock lock(mutex_);
  for (const auto& [id, entry] : entries_) list.push_back(entry);
  return list;
}

absl::StatusOr<QueryAnswer> DeviceTable::Answer(
    const wsc::Packet& packet) const {
  const auto* query = std::get_if<wsc::StateQuery>(&packet.body);
  if (query == nullptr || query->type != wsc::QueryType::kDiscover ||
      !packet.transport) {
    return QueryAnswer{.status = wsc::AnswerStatus::kNotSupported,
                       .format = wsc::AnswerFormat::kRaw,
                       .data = {}};
  }
  const wsc::TransportDescriptor& td = *packet.transport;
  const bool all = td.addr_type == wsc::AddrType::kNone;
  if (!all &&
      std::ranges::find(narrowed_by_, td.addr_type) == narrowed_by_.end()) {
    return wsc::Invalid(absl::StrCat("the list of ", protocol_,
                                     " devices cannot be narrowed by this "
                                     "kind of address"));
  }
  std::vector<Json> entries;
  {
    const absl::MutexLock lock(mutex_);
    for (const auto& [id, entry] : entries_) {
      if (all || IsAt(entry["address"], td.addr_type, td.addr_data)) {
        entries.push_back(entry);
      }
    }
  }
  return DeviceListAnswer(entries);
}

}  // namespace wsc_server
