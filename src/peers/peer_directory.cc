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
#include <system_error>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/container/flat_hash_map.h"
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

// What the server whose JSON API is at `api` reaches, asked at the IP address
// `address` of its host; nullopt when it does not answer with one.
std::optional<Reach> Fetch(const HostPort& api, const std::string& address) {
  httplib::Client client(api.host, api.port);
  client.set_direct_hostname_addr_map({{api.host, address}});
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

// A server that answered, and the IP address where it did.
struct Answered {
  std::string address;
  Reach reach;
};

// By the server's JSON API, "host:port".
using LastAnswers = absl::flat_hash_map<std::string, Answered>;

// Asks at the address of the last answer, if any, then at those of the name.
std::optional<Answered> Ask(const HostPort& api,
                            const std::optional<Answered>& last,
                            const PeerDirectory::Resolve& resolve) {
  if (last) {
    std::optional<Reach> reach = Fetch(api, last->address);
    // Another server may have got the address.
    if (reach && reach->id == last->reach.id) {
      return Answered{.address = last->address, .reach = *std::move(reach)};
    }
  }
  for (std::string& address : resolve(api.host)) {
    if (std::optional<Reach> reach = Fetch(api, address)) {
      return Answered{.address = std::move(address),
                      .reach = *std::move(reach)};
    }
  }
  return std::nullopt;
}

struct PeerAnswer {
  std::string name;  // as in LastAnswers
  std::optional<Answered> answered;
};

// Asks all at once, so a peer that does not answer costs its timeout once,
// not once for each peer after it. shortcut: a thread per address and poll,
// fine to dozens of peers; past that, a fixed pool of fetchers.
std::vector<PeerAnswer> AskAll(const std::vector<std::string>& names,
                               const LastAnswers& last,
                               const PeerDirectory::Resolve& resolve) {
  std::vector<std::pair<std::string, std::future<std::optional<Answered>>>>
      asked;
  for (const std::string& name : names) {
    absl::StatusOr<HostPort> api = ParseHostPort(name);
    if (!api.ok()) continue;
    const auto it = last.find(name);
    asked.emplace_back(
        name,
        std::async(std::launch::async, Ask, *std::move(api),
                   it == last.end() ? std::nullopt : std::optional(it->second),
                   resolve));
  }
  std::vector<PeerAnswer> answers;
  answers.reserve(asked.size());
  for (auto& [name, answer] : asked) {
    answers.push_back({.name = std::move(name), .answered = answer.get()});
  }
  return answers;
}

// `searched` with what the servers said: `last` has the last answer of each,
// `answering` those that answered now. Each server once, without `self`.
std::vector<PeerDirectory::Server> Merge(
    std::vector<PeerDirectory::Server> searched, const LastAnswers& last,
    const absl::flat_hash_set<std::string>& answering,
    const std::string& self) {
  std::vector<PeerDirectory::Server> servers;
  for (PeerDirectory::Server& server : searched) {
    if (const auto it = last.find(server.api); it != last.end()) {
      const Reach& reach = it->second.reach;
      server.id = reach.id;
      // By its name, as the user would write it: its address may change.
      if (const absl::StatusOr<HostPort> api = ParseHostPort(server.api);
          api.ok()) {
        server.url = absl::StrCat("ws://", UrlHost(api->host), ":", reach.port);
      }
    }
    server.connected = answering.contains(server.api);
    if (server.id == self) continue;
    const auto same = absl::c_find_if(servers, [&](const auto& other) {
      return server.id.empty() ? other.api == server.api
                               : other.id == server.id;
    });
    if (same == servers.end()) {
      servers.push_back(std::move(server));
      continue;
    }
    // Listed and found, or found under two names.
    if (same->name.empty()) same->name = std::move(server.name);
    if (server.connected && !same->connected) {
      same->api = std::move(server.api);
      same->url = std::move(server.url);
      same->connected = true;
    }
  }
  return servers;
}

}  // namespace

std::vector<std::string> PeerDirectory::ResolveHost(const std::string& host) {
  asio::io_context io;
  std::error_code error;  // then there are no results
  std::vector<std::string> addresses;
  for (const auto& entry :
       asio::ip::tcp::resolver(io).resolve(host, "", error)) {
    addresses.push_back(entry.endpoint().address().to_string());
  }
  return addresses;
}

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

std::vector<PeerDirectory::Server> PeerDirectory::Searched() const {
  std::vector<Server> servers;
  servers.reserve(options_.listed.size());
  for (const std::string& api : options_.listed) {
    servers.push_back({.name = "", .api = api, .id = "", .url = ""});
  }
  const absl::MutexLock lock(mutex_);
  for (const MdnsService& service : found_) {
    std::string_view id;
    std::string_view api;
    for (const auto& [key, value] : service.txt) {
      if (key == "id") id = value;
      if (key == "api") api = value;
    }
    if (id != options_.self && !api.empty()) {
      const std::string host = UrlHost(service.host);
      servers.push_back(
          {.name = service.key.name,
           .api = absl::StrCat(host, ":", api),
           .id = std::string(id),
           .url = absl::StrCat("ws://", host, ":", service.port)});
    }
  }
  return servers;
}

WscLink* PeerDirectory::LinkTo(const std::string& name,
                               const std::string& url) {
  if (!links_.contains(name) && links_.size() >= options_.max_links) {
    LOG_EVERY_N_SEC(WARNING, 10) << "peer " << name << " ignored: already "
                                 << options_.max_links << " links";
    return nullptr;
  }
  std::unique_ptr<WscLink>& link = links_[name];
  if (link == nullptr) {
    link =
        std::make_unique<WscLink>(executor_, clock_,
                                  WscLink::Options{.url = url,
                                                   .self = options_.self,
                                                   .peer = true,
                                                   .silence = options_.silence},
                                  metrics_);
  } else {
    link->SetUrl(url);
  }
  return link.get();
}

void PeerDirectory::Poll(const std::stop_token& stop) {
  std::mutex sleep_mutex;
  std::condition_variable_any sleep;
  LastAnswers last;
  while (!stop.stop_requested()) {
    std::vector<Server> searched = Searched();
    std::vector<std::string> names;
    names.reserve(searched.size());
    for (const Server& server : searched) names.push_back(server.api);
    std::optional<std::vector<PeerAnswer>> answers = CallOrStop(
        stop, [names = std::move(names), last, resolve = options_.resolve] {
          return AskAll(names, last, resolve);
        });
    if (!answers) return;
    struct Found {
      Reach reach;
      std::string name;  // of the link
      std::string url;   // of its WebSocket
    };
    std::vector<Found> found;
    absl::flat_hash_set<std::string> ids;
    absl::flat_hash_set<std::string> answering;
    LastAnswers asked;  // forgets those that are not asked any more
    for (auto& [name, answered] : *answers) {
      if (!answered) {
        // It may come back to the same address.
        if (const auto it = last.find(name); it != last.end()) {
          asked.insert(*it);
        }
        continue;
      }
      asked.insert_or_assign(name, *answered);
      answering.insert(name);
      Reach& reach = answered->reach;
      if (reach.id == options_.self || !ids.insert(reach.id).second) continue;
      std::string url =
          absl::StrCat("ws://", UrlHost(answered->address), ":", reach.port);
      found.push_back({.reach = std::move(reach),
                       .name = std::move(name),
                       .url = std::move(url)});
    }
    last = std::move(asked);
    std::vector<Server> servers =
        Merge(std::move(searched), last, answering, options_.self);
    absl::c_sort(found, [](const auto& a, const auto& b) {
      return a.reach.id < b.reach.id;
    });
    auto table = std::make_shared<Table>();
    {
      const absl::MutexLock lock(mutex_);
      for (auto& [reach, name, url] : found) {
        WscLink* const link = LinkTo(name, url);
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
      servers_ = std::move(servers);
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
  for (const auto& [name, link] : links_) link->RemoveSource(source);
}

std::vector<Reach> PeerDirectory::Known() const {
  const absl::MutexLock lock(mutex_);
  return known_->reaches;
}

std::vector<PeerDirectory::Server> PeerDirectory::Servers() const {
  const absl::MutexLock lock(mutex_);
  return servers_;
}

}  // namespace wsc_server
