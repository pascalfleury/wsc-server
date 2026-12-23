#include "src/peers/peer_directory.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <future>
#include <memory>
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
#include "absl/strings/str_cat.h"
#include "httplib.h"
#include "libwsc/packet.h"
#include "libwsc_server/asio.h"
#include "src/common/config_error.h"
#include "src/common/host_port.h"
#include "src/common/json_text.h"
#include "src/discovery/mdns_announcer.h"
#include "src/discovery/mdns_browser.h"
#include "src/outputs/wsc/wsc_link.h"
#include "src/peers/reach.h"
#include "src/platform/call_or_stop.h"
#include "src/shaping/source_id.h"

namespace wsc_server {
namespace {

constexpr std::string_view kPlacementPath = "/api/v1/info/placement";
// Far more than any server reaches.
constexpr size_t kMaxAnswerBytes = size_t{1024} * 1024;

// What the server whose JSON API is at `api` reaches; nullopt when it does
// not answer with one.
std::optional<Reach> Fetch(const HostPort& api) {
  httplib::Client client(api.host, api.port);
  client.set_connection_timeout(std::chrono::milliseconds(500));
  client.set_read_timeout(std::chrono::seconds(1));
  // For the whole answer: the read timeout starts again at each byte.
  client.set_max_timeout(std::chrono::seconds(2));
  client.set_payload_max_length(kMaxAnswerBytes);
  const httplib::Result result = client.Get(std::string(kPlacementPath));
  if (result && result->status == 403) {
    LOG_EVERY_N_SEC(WARNING, 60)
        << "peer " << UrlHost(api.host) << ":" << api.port
        << " does not know this name as its own: add it to its "
           "/server/api_hosts";
  }
  if (!result || result->status != 200) return std::nullopt;
  const absl::StatusOr<config::Json> json = config::ParseJson(result->body);
  const absl::StatusOr<Reach> reach =
      json.ok() ? ReachFromJson(*json) : json.status();
  if (!reach.ok()) {
    LOG_EVERY_N_SEC(WARNING, 10) << "peer " << UrlHost(api.host) << ":"
                                 << api.port << ": " << reach.status();
    return std::nullopt;
  }
  return *reach;
}

using PeerAnswer = std::pair<HostPort, std::optional<Reach>>;

// Asks all at once, so a peer that does not answer costs its timeout once,
// not once for each peer after it. shortcut: a thread per address and poll,
// fine to dozens of peers; past that, a fixed pool of fetchers.
std::vector<PeerAnswer> FetchAll(const std::vector<std::string>& addresses) {
  std::vector<std::pair<HostPort, std::future<std::optional<Reach>>>> asked;
  for (const std::string& address : addresses) {
    absl::StatusOr<HostPort> api = ParseHostPort(address);
    if (!api.ok()) continue;
    auto answer = std::async(std::launch::async, Fetch, *api);
    asked.emplace_back(*std::move(api), std::move(answer));
  }
  std::vector<PeerAnswer> answers;
  answers.reserve(asked.size());
  for (auto& [api, answer] : asked) {
    answers.emplace_back(std::move(api), answer.get());
  }
  return answers;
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
    browser_ = std::make_unique<MdnsBrowser>(
        std::vector<std::string>{std::string(kWscServiceType)},
        options_.max_found, [this](const std::vector<MdnsService>& services) {
          // Empty also when DNS-SD stops: the last ones stay, and the poll
          // tells which still answer.
          if (services.empty()) return;
          const absl::MutexLock lock(mutex_);
          found_ = services;
        });
  }
  poller_ = std::jthread([this](const std::stop_token& stop) { Poll(stop); });
}

std::vector<std::string> PeerDirectory::Addresses() const {
  std::vector<std::string> addresses = options_.listed;
  const absl::MutexLock lock(mutex_);
  for (const MdnsService& service : found_) {
    std::string_view id;
    std::string_view api;
    for (const auto& [key, value] : service.txt) {
      if (key == "id") id = value;
      if (key == "api") api = value;
    }
    if (id != options_.self && !api.empty()) {
      addresses.push_back(absl::StrCat(UrlHost(service.host), ":", api));
    }
  }
  return addresses;
}

WscLink* PeerDirectory::LinkTo(const std::string& url) {
  if (!links_.contains(url) && links_.size() >= options_.max_links) {
    LOG_EVERY_N_SEC(WARNING, 10) << "peer " << url << " ignored: already "
                                 << options_.max_links << " links";
    return nullptr;
  }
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
    std::optional<std::vector<PeerAnswer>> answers = CallOrStop(
        stop, [addresses = Addresses()] { return FetchAll(addresses); });
    if (!answers) return;
    std::vector<std::pair<Reach, std::string>> found;  // with its WebSocket
    absl::flat_hash_set<std::string> ids;
    for (auto& [api, reach] : *answers) {
      if (!reach || reach->id == options_.self ||
          !ids.insert(reach->id).second) {
        continue;
      }
      std::string url =
          absl::StrCat("ws://", UrlHost(api.host), ":", reach->port);
      found.emplace_back(*std::move(reach), std::move(url));
    }
    absl::c_sort(found, [](const auto& a, const auto& b) {
      return a.first.id < b.first.id;
    });
    auto table = std::make_shared<Table>();
    {
      const absl::MutexLock lock(mutex_);
      for (auto& [reach, url] : found) {
        WscLink* const link = LinkTo(url);
        if (link == nullptr) continue;
        table->links.push_back(link);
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
