#include "src/discovery/mdns_browser.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"

namespace wsc_server {
namespace {

constexpr std::chrono::seconds kRetryInterval{10};

}  // namespace

bool MdnsServiceTable::Add(uint32_t interface_index, MdnsService service) {
  const bool more = TakeWaiting();  // the limit may have been raised
  if (!services_.contains(service.key) && services_.size() >= max_.Get()) {
    LOG_EVERY_N_SEC(WARNING, 60)
        << "mDNS: " << max_.Get() << " services held already; "
        << service.key.name << " (" << service.key.type
        << ") is left out (/limits/mdns_services)";
    if (waiting_.contains(service.key) || waiting_.size() < max_.Get()) {
      waiting_[service.key].insert_or_assign(interface_index,
                                             std::move(service));
    }
    return more;
  }
  auto& interfaces = services_[service.key];
  const bool is_new = interfaces.empty();
  const MdnsService before =
      is_new ? MdnsService{} : interfaces.begin()->second;
  interfaces.insert_or_assign(interface_index, std::move(service));
  return more || is_new || interfaces.begin()->second != before;
}

bool MdnsServiceTable::Remove(uint32_t interface_index,
                              const MdnsServiceKey& key) {
  const auto it = services_.find(key);
  if (it == services_.end()) {
    if (const auto waits = waiting_.find(key); waits != waiting_.end()) {
      waits->second.erase(interface_index);
      if (waits->second.empty()) waiting_.erase(waits);
    }
    return false;
  }
  const MdnsService before = it->second.begin()->second;
  it->second.erase(interface_index);
  if (it->second.empty()) {
    services_.erase(it);
    TakeWaiting();
    return true;
  }
  return it->second.begin()->second != before;
}

bool MdnsServiceTable::TakeWaiting() {
  bool taken = false;
  while (!waiting_.empty() && services_.size() < max_.Get()) {
    services_.insert(waiting_.extract(waiting_.begin()));
    taken = true;
  }
  return taken;
}

std::vector<MdnsService> MdnsServiceTable::Services() const {
  std::vector<MdnsService> services;
  services.reserve(services_.size());
  for (const auto& [key, interfaces] : services_) {
    services.push_back(interfaces.begin()->second);
  }
  return services;
}

MdnsBrowser::MdnsBrowser(std::vector<std::string> types,
                         Live<size_t> max_services, OnChange on_change)
    : types_(std::move(types)),
      on_change_(std::move(on_change)),
      table_(max_services),
      work_(asio::make_work_guard(io_)),
      retry_(io_) {
  asio::post(io_, [this] { Start(); });
  thread_ = std::jthread([this] { io_.run(); });
}

MdnsBrowser::~MdnsBrowser() {
  work_.reset();
  io_.stop();
  thread_ = {};  // joins
  browse_.reset();
}

void MdnsBrowser::Start() {
  absl::StatusOr<MdnsBrowsePtr> browse = BrowseMdns(
      io_.get_executor(), types_,
      {.added =
           [this](uint32_t interface_index, MdnsService service) {
             if (table_.Add(interface_index, std::move(service))) {
               on_change_(table_.Services());
             }
           },
       .removed =
           [this](uint32_t interface_index, const MdnsServiceKey& key) {
             if (table_.Remove(interface_index, key)) {
               on_change_(table_.Services());
             }
           },
       .failed =
           [this](const absl::Status& status) {
             // Posted: Fail() deletes the browse that is calling.
             asio::post(io_, [this, status] { Fail(status); });
           }});
  if (!browse.ok()) {
    Fail(browse.status());
    return;
  }
  browse_ = *std::move(browse);
  if (failing_) LOG(INFO) << "Browsing DNS-SD again";
  failing_ = false;
}

void MdnsBrowser::Fail(const absl::Status& status) {
  if (!failing_) LOG(WARNING) << "Not browsing DNS-SD: " << status;
  failing_ = true;
  browse_.reset();
  if (!table_.Services().empty()) {
    table_.Clear();
    on_change_({});
  }
  // Also cancels the wait of an earlier failure of the same browse.
  retry_.expires_after(kRetryInterval);
  retry_.async_wait([this](const std::error_code& error) {
    if (!error) Start();
  });
}

}  // namespace wsc_server
