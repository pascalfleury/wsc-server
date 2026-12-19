#include "src/peers/peer_directory.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <future>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/container/flat_hash_set.h"
#include "absl/log/log.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/strip.h"
#include "httplib.h"
#include "libwsc/packet.h"
#include "libwsc_server/asio.h"
#include "nlohmann/json.hpp"
#include "src/discovery/mdns_announcer.h"
#include "src/discovery/mdns_browser.h"
#include "src/outputs/wsc/wsc_link.h"
#include "src/peers/reach.h"
#include "src/shaping/source_id.h"

namespace wsc_server {
namespace {

constexpr std::string_view kPlacementPath = "/api/v1/info/placement";

struct HostPort {
  std::string host;  // an IPv6 address without its brackets
  uint16_t port = 0;
};

// The host as it goes before ":port": an IPv6 address in brackets.
std::string HostOfUrl(std::string_view host) {
  if (absl::StrContains(host, ':')) return absl::StrCat("[", host, "]");
  return std::string(host);
}

// "host:port" or "[IPv6 address]:port"; nullopt when it is not.
std::optional<HostPort> SplitAddress(std::string_view address) {
  const size_t colon = address.rfind(':');
  uint32_t port = 0;
  if (colon == std::string_view::npos || colon == 0 ||
      !absl::SimpleAtoi(address.substr(colon + 1), &port) || port == 0 ||
      port > UINT16_MAX) {
    return std::nullopt;
  }
  std::string_view host = address.substr(0, colon);
  const bool bracketed = absl::ConsumePrefix(&host, "[");
  if (bracketed != absl::ConsumeSuffix(&host, "]") || host.empty() ||
      (!bracketed && absl::StrContains(host, ':'))) {
    return std::nullopt;
  }
  return HostPort{.host = std::string(host),
                  .port = static_cast<uint16_t>(port)};
}

// What the server whose JSON API is at `api` reaches; nullopt when it does
// not answer with one.
std::optional<Reach> Fetch(const HostPort& api) {
  httplib::Client client(api.host, api.port);
  client.set_connection_timeout(std::chrono::milliseconds(500));
  client.set_read_timeout(std::chrono::seconds(1));
  const httplib::Result result = client.Get(std::string(kPlacementPath));
  if (!result || result->status != 200) return std::nullopt;
  const nlohmann::json json =
      nlohmann::json::parse(result->body, nullptr, false);
  absl::StatusOr<Reach> reach = ReachFromJson(json);
  if (!reach.ok()) {
    LOG_EVERY_N_SEC(WARNING, 10) << "peer " << HostOfUrl(api.host) << ":"
                                 << api.port << ": " << reach.status();
    return std::nullopt;
  }
  return *std::move(reach);
}

}  // namespace

PeerDirectory::PeerDirectory(asio::any_io_executor executor, const Clock& clock,
                             Options options, Metrics& metrics)
    : executor_(std::move(executor)),
      clock_(clock),
      options_(std::move(options)),
      metrics_(metrics) {}

PeerDirectory::~PeerDirectory() {
  poller_.request_stop();
  if (poller_.joinable()) poller_.join();
}

void PeerDirectory::Start() {
  if (options_.find) {
    const std::vector<std::string> types = {std::string(kWscServiceType)};
    // A strand: the io_context runs several threads, and a browse's
    // handlers must not run at the same time.
    absl::StatusOr<MdnsBrowsePtr> browse = BrowseMdns(
        asio::make_strand(executor_), types,
        {.added =
             [this](uint32_t interface_index, MdnsService service) {
               const absl::MutexLock lock(mutex_);
               found_.Add(interface_index, std::move(service));
             },
         .removed =
             [this](uint32_t interface_index, const MdnsServiceKey& key) {
               const absl::MutexLock lock(mutex_);
               found_.Remove(interface_index, key);
             },
         .failed =
             [](const absl::Status& status) {
               LOG(WARNING) << "finding peers stopped: " << status;
             }});
    if (browse.ok()) {
      browse_ = *std::move(browse);
    } else {
      LOG(WARNING) << "no peers by mDNS: " << browse.status();
    }
  }
  poller_ = std::jthread([this](const std::stop_token& stop) { Poll(stop); });
}

std::vector<std::string> PeerDirectory::Addresses() const {
  std::vector<std::string> addresses = options_.listed;
  const absl::MutexLock lock(mutex_);
  for (const MdnsService& service : found_.Services()) {
    std::string_view id;
    std::string_view api;
    for (const auto& [key, value] : service.txt) {
      if (key == "id") id = value;
      if (key == "api") api = value;
    }
    if (id != options_.self && !api.empty()) {
      addresses.push_back(absl::StrCat(HostOfUrl(service.host), ":", api));
    }
  }
  return addresses;
}

WscLink* PeerDirectory::LinkTo(const std::string& url) {
  std::unique_ptr<WscLink>& link = links_[url];
  if (link == nullptr) {
    link =
        std::make_unique<WscLink>(executor_, clock_,
                                  WscLink::Options{.url = url,
                                                   .self = options_.self,
                                                   .peer = true,
                                                   .silence = options_.silence},
                                  metrics_);
  }
  return link.get();
}

void PeerDirectory::Poll(const std::stop_token& stop) {
  std::mutex sleep_mutex;
  std::condition_variable_any sleep;
  while (!stop.stop_requested()) {
    // All at once, so a peer that does not answer costs its timeout once,
    // not once for each peer after it. shortcut: a thread per address and
    // poll, fine to dozens of peers; past that, a fixed pool of fetchers.
    std::vector<std::pair<HostPort, std::future<std::optional<Reach>>>> asked;
    for (const std::string& address : Addresses()) {
      std::optional<HostPort> api = SplitAddress(address);
      if (!api) continue;
      auto answer = std::async(std::launch::async, Fetch, *api);
      asked.emplace_back(*std::move(api), std::move(answer));
    }
    std::vector<std::pair<Reach, std::string>> found;  // with its WebSocket
    absl::flat_hash_set<std::string> ids;
    for (auto& [api, answer] : asked) {
      std::optional<Reach> reach = answer.get();
      if (!reach || reach->id == options_.self ||
          !ids.insert(reach->id).second) {
        continue;
      }
      std::string url =
          absl::StrCat("ws://", HostOfUrl(api.host), ":", reach->port);
      found.emplace_back(*std::move(reach), std::move(url));
    }
    absl::c_sort(found, [](const auto& a, const auto& b) {
      return a.first.id < b.first.id;
    });
    auto table = std::make_shared<Table>();
    {
      const absl::MutexLock lock(mutex_);
      for (auto& [reach, url] : found) {
        table->links.push_back(LinkTo(url));
        table->reaches.push_back(std::move(reach));
      }
      for (const Reach& reach : table->reaches) {
        if (!absl::c_any_of(known_->reaches, [&](const Reach& before) {
              return before.id == reach.id;
            })) {
          LOG(INFO) << "peer " << reach.id << " found";
        }
      }
      for (const Reach& before : known_->reaches) {
        if (!ids.contains(before.id)) {
          LOG(INFO) << "peer " << before.id << " gone";
        }
      }
      known_ = std::move(table);
    }
    std::unique_lock lock(sleep_mutex);
    sleep.wait_for(lock, stop,
                   std::chrono::milliseconds(absl::ToInt64Milliseconds(kPoll)),
                   [] { return false; });
  }
}

Peers::Chosen PeerDirectory::Choose(const wsc::Packet& packet,
                                    bool here) const {
  std::shared_ptr<const Table> known;
  {
    const absl::MutexLock lock(mutex_);
    known = known_;
  }
  Chosen chosen;
  for (const size_t i : wsc_server::Choose(packet, here, known->reaches)) {
    chosen.push_back(known->links[i]);
  }
  return chosen;
}

void PeerDirectory::RemoveSource(SourceId source) const {
  const absl::MutexLock lock(mutex_);
  for (const auto& [url, link] : links_) link->RemoveSource(source);
}

std::vector<Reach> PeerDirectory::Known() const {
  const absl::MutexLock lock(mutex_);
  return known_->reaches;
}

}  // namespace wsc_server
