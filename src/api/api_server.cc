#include "src/api/api_server.h"

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/strip.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "httplib.h"
#include "src/config/config_error.h"
#include "src/config/merge_patch.h"

namespace wsc_server {

using config::ConfigStore;
using config::Json;
using config::LiveTree;
using config::MergeDiff;

// The change stream's recent events. A reader that falls further behind
// than kKeep events has missed some and must reload (CONFIG.org).
class EventLog {
 public:
  static constexpr size_t kKeep = 256;

  void Append(std::string event) ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    if (closed_) return;
    events_.push_back(std::move(event));
    if (events_.size() > kKeep) {
      events_.pop_front();
      ++first_;
    }
  }

  // Counts a new reader unless `limit` are open; Leave() uncounts it.
  bool Join(int limit) ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    if (readers_ >= limit) return false;
    ++readers_;
    return true;
  }
  void Leave() ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    --readers_;
  }
  [[nodiscard]] int readers() const ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    return readers_;
  }

  // Wakes every reader and ends their streams.
  void Close() ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    closed_ = true;
  }

  [[nodiscard]] uint64_t end() const ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    return first_ + events_.size();
  }

  // The events from `next` on, waiting up to `timeout` for one, and moves
  // `next` past them. None when the log is closed or dropped some of them.
  std::optional<std::vector<std::string>> Wait(uint64_t& next,
                                               absl::Duration timeout)
      ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    const auto ready = [this, &next]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_) {
      return closed_ || first_ + events_.size() > next;
    };
    mutex_.AwaitWithTimeout(absl::Condition(&ready), timeout);
    if (closed_ || next < first_) return std::nullopt;
    std::vector<std::string> batch(
        events_.begin() + static_cast<std::ptrdiff_t>(next - first_),
        events_.end());
    next = first_ + events_.size();
    return batch;
  }

 private:
  mutable absl::Mutex mutex_;
  std::deque<std::string> events_ ABSL_GUARDED_BY(mutex_);
  uint64_t first_ ABSL_GUARDED_BY(mutex_) = 0;  // number of events_.front()
  bool closed_ ABSL_GUARDED_BY(mutex_) = false;
  int readers_ ABSL_GUARDED_BY(mutex_) = 0;
};

namespace {

constexpr size_t kMaxBody = size_t{1} << 20;
constexpr absl::Duration kKeepAlive = absl::Seconds(15);
constexpr std::string_view kJson = "application/json";

int HttpStatus(const absl::Status& status) {
  switch (status.code()) {
    case absl::StatusCode::kInvalidArgument:
      return 400;
    case absl::StatusCode::kNotFound:
      return 404;
    case absl::StatusCode::kPermissionDenied:
      return 405;
    case absl::StatusCode::kFailedPrecondition:
      return 412;
    case absl::StatusCode::kResourceExhausted:
      return 503;
    default:
      return 500;
  }
}

// Replaces bytes that are not UTF-8 (request text quoted back) instead of
// failing: with JSON_NOEXCEPTION a failed dump() aborts the process.
std::string Dump(const Json& json) {
  return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

void Reply(httplib::Response& res, const Json& body) {
  res.status = 200;
  res.set_content(Dump(body), std::string(kJson));
}

void ReplyError(httplib::Response& res, const absl::Status& status) {
  res.status = HttpStatus(status);
  if (res.status == 405) res.set_header("Allow", "GET");
  res.set_content(Dump(config::ErrorDocument(status)), std::string(kJson));
}

void ReplyResult(httplib::Response& res, const absl::StatusOr<Json>& result) {
  if (result.ok()) {
    Reply(res, *result);
  } else {
    ReplyError(res, result.status());
  }
}

void SetEtag(httplib::Response& res, uint64_t revision) {
  res.set_header("ETag", absl::StrCat("\"", revision, "\""));
}

absl::StatusOr<ConfigStore::Layer> ParseLayer(std::string_view text) {
  if (text.empty() || text == "effective") {
    return ConfigStore::Layer::kEffective;
  }
  if (text == "stored") return ConfigStore::Layer::kStored;
  if (text == "flags") return ConfigStore::Layer::kFlags;
  if (text == "defaults") return ConfigStore::Layer::kDefaults;
  return config::Error(
      config::kBadQuery,
      absl::StrCat("layer \"", text,
                   "\" is not effective, stored, flags or defaults"),
      {{"name", "layer"}, {"value", text}});
}

// The revision in an If-Match header; none for an absent header or "*".
// A malformed one matches no revision.
std::optional<uint64_t> IfMatch(const httplib::Request& req) {
  if (!req.has_header("If-Match")) return std::nullopt;
  const std::string header = req.get_header_value("If-Match");
  std::string_view text = header;
  if (text == "*") return std::nullopt;
  absl::ConsumePrefix(&text, "W/");
  uint64_t revision = 0;
  if (!absl::ConsumePrefix(&text, "\"") || !absl::ConsumeSuffix(&text, "\"") ||
      !absl::SimpleAtoi(text, &revision)) {
    return 0;  // revisions start at 1
  }
  return revision;
}

// Every kCoalesce while a client follows the stream, sends a merge patch for
// each state and info node whose value changed (CONFIG.org, "Change
// stream"). A node that appears sends its value, one that goes sends null.
void WatchTrees(const std::stop_token& stop, const LiveTree& state,
                const LiveTree& info, EventLog& events) {
  constexpr auto kCoalesce = std::chrono::milliseconds(100);
  const std::array<std::pair<std::string_view, const LiveTree*>, 2> trees = {
      {{"state", &state}, {"info", &info}}};
  std::array<std::map<std::string, Json>, 2> last;
  bool watching = false;  // last holds the values the readers know
  std::mutex mutex;
  std::condition_variable_any never;
  std::unique_lock lock(mutex);
  while (!never.wait_for(lock, stop, kCoalesce, [] { return false; }) &&
         !stop.stop_requested()) {
    if (events.readers() == 0) {
      watching = false;
      continue;
    }
    for (size_t i = 0; i < trees.size(); ++i) {
      const auto& [name, tree] = trees[i];
      std::map<std::string, Json> now;
      for (auto& [path, value] : tree->Values()) {
        now.emplace(std::move(path), std::move(value));
      }
      if (watching) {
        const auto send = [&events, name](const std::string& path,
                                          const Json& patch) {
          events.Append(
              Dump(Json({{"tree", name}, {"path", path}, {"patch", patch}})));
        };
        for (const auto& [path, value] : last[i]) {
          if (!now.contains(path)) send(path, nullptr);
        }
        for (const auto& [path, value] : now) {
          const auto old = last[i].find(path);
          if (old == last[i].end()) {
            send(path, value);
          } else if (old->second != value) {
            send(path, MergeDiff(old->second, value));
          }
        }
      }
      last[i] = std::move(now);
    }
    watching = true;
  }
}

std::string Event(std::string_view tree, const ConfigStore::Change& change) {
  return Dump(Json({{"tree", tree},
                    {"path", change.path},
                    {"patch", change.patch},
                    {"revision", change.revision}}));
}

void AddRoutes(httplib::Server& server, const ApiServer::Options& options,
               ApiServer::Trees trees,
               const std::shared_ptr<EventLog>& events) {
  const int max_streams = options.max_event_streams;
  const auto live = [trees](std::string_view tree) -> const config::LiveTree& {
    return tree == "state" ? trees.state : trees.info;
  };

  server.Get(
      R"(/api/v1/(cfg|state|info)(/.*)?)",
      [trees, live](const httplib::Request& req, httplib::Response& res) {
        const std::string tree = req.matches[1];
        const std::string path = req.matches[2];
        if (tree != "cfg") {
          ReplyResult(res, live(tree).Get(path));
          return;
        }
        const absl::StatusOr<ConfigStore::Layer> layer =
            ParseLayer(req.get_param_value("layer"));
        if (!layer.ok()) {
          ReplyError(res, layer.status());
          return;
        }
        // Read before the value: a value newer than its ETag makes a
        // later If-Match fail, never pass wrongly.
        const uint64_t revision = trees.cfg.revision();
        const absl::StatusOr<Json> value = trees.cfg.Get(path, *layer);
        if (value.ok()) SetEtag(res, revision);
        ReplyResult(res, value);
      });

  server.Patch(
      R"(/api/v1/(cfg|state|info)(/.*)?)",
      [trees](const httplib::Request& req, httplib::Response& res) {
        const std::string tree = req.matches[1];
        const std::string path = req.matches[2];
        if (tree != "cfg") {
          // shortcut: no state node takes writes yet; the channel-range
          // release (D-23) brings the first one.
          ReplyError(res, config::Error(
                              config::kReadOnly,
                              absl::StrCat("the ", tree, " tree is read-only"),
                              {{"tree", tree}}));
          return;
        }
        // The store copies and merges patches recursively: a deeply nested
        // one would overflow the stack. No config value is nearly this deep.
        constexpr int kMaxDepth = 32;
        bool too_deep = false;
        const Json patch = Json::parse(
            req.body,
            [&too_deep](int depth, Json::parse_event_t /*event*/,
                        Json& /*parsed*/) {
              too_deep = too_deep || depth > kMaxDepth;
              return !too_deep;
            },
            false);
        if (too_deep) {
          ReplyError(
              res,
              config::Error(config::kBadJson,
                            absl::StrCat("the request body nests deeper than ",
                                         kMaxDepth, " levels"),
                            {{"limit", kMaxDepth}}));
          return;
        }
        if (patch.is_discarded()) {
          ReplyError(res, config::Error(config::kBadJson,
                                        "the request body is not JSON"));
          return;
        }
        const absl::StatusOr<uint64_t> revision =
            trees.cfg.Patch(path, patch, IfMatch(req));
        if (!revision.ok()) {
          ReplyError(res, revision.status());
          return;
        }
        SetEtag(res, *revision);
        ReplyResult(res, trees.cfg.Get(path));
      });

  server.Get(
      R"(/api/v1/schema/(cfg|state|info)(/.*)?)",
      [trees, live](const httplib::Request& req, httplib::Response& res) {
        const std::string tree = req.matches[1];
        const std::string path = req.matches[2];
        ReplyResult(res, tree == "cfg" ? trees.cfg.Schema(path)
                                       : live(tree).Schema(path));
      });

  // Each open stream holds one HTTP thread, hence the limit.
  server.Get(
      "/api/v1/events", [events, max_streams](const httplib::Request& /*req*/,
                                              httplib::Response& res) {
        if (!events->Join(max_streams)) {
          ReplyError(res, config::Error(config::kTooManyStreams,
                                        absl::StrCat("already ", max_streams,
                                                     " change streams open"),
                                        {{"limit", max_streams}}));
          return;
        }
        res.set_header("Cache-Control", "no-cache");
        res.set_chunked_content_provider(
            "text/event-stream",
            [events, next = events->end()](size_t /*offset*/,
                                           httplib::DataSink& sink) mutable {
              const std::optional<std::vector<std::string>> batch =
                  events->Wait(next, kKeepAlive);
              if (!batch) {
                sink.done();  // closed, or the client missed events: it reloads
                return true;
              }
              if (batch->empty()) return sink.write(": keep-alive\n\n", 14);
              for (const std::string& event : *batch) {
                const std::string chunk = absl::StrCat("data: ", event, "\n\n");
                if (!sink.write(chunk.data(), chunk.size())) return false;
              }
              return true;
            },
            [events](bool /*success*/) { events->Leave(); });
      });

  if (options.restart) {
    server.Post("/api/v1/restart",
                [restart = options.restart](const httplib::Request& /*req*/,
                                            httplib::Response& res) {
                  res.status = 202;  // the restart follows the answer
                  res.set_content(Dump(restart()), std::string(kJson));
                });
  }

  server.set_error_handler([](const httplib::Request& req,
                              httplib::Response& res) {
    if (res.status == 404 && res.body.empty()) {
      ReplyError(res,
                 config::Error(config::kNotFound,
                               absl::StrCat("no such path: \"", req.path, "\""),
                               {{"path", req.path}}));
    }
  });
}

}  // namespace

ApiServer::ApiServer(std::unique_ptr<httplib::Server> server,
                     std::shared_ptr<EventLog> events, config::ConfigStore& cfg,
                     int cfg_listener)
    : server_(std::move(server)),
      events_(std::move(events)),
      cfg_(cfg),
      cfg_listener_(cfg_listener) {}

absl::StatusOr<std::unique_ptr<ApiServer>> ApiServer::Start(
    const Options& options, Trees trees) {
  auto events = std::make_shared<EventLog>();

  auto server = std::make_unique<httplib::Server>();
  server->set_payload_max_length(kMaxBody);
  if (!options.server_id.empty()) {
    server->set_default_headers({{"X-WSC-Server-Id", options.server_id}});
  }
  AddRoutes(*server, options, trees, events);

  const std::string host =
      options.bind_address.empty() ? "0.0.0.0" : options.bind_address;
  int port = options.port;
  if (port == 0) {
    port = server->bind_to_any_port(host);
  } else if (!server->bind_to_port(host, port)) {
    port = -1;
  }
  if (port <= 0) {
    return absl::UnavailableError(
        absl::StrCat("cannot listen for the API on ", host, ":", options.port));
  }

  const int listener =
      trees.cfg.OnChange([events](const ConfigStore::Change& change) {
        events->Append(Event("cfg", change));
      });
  std::unique_ptr<ApiServer> api(
      new ApiServer(std::move(server), events, trees.cfg, listener));
  api->port_ = static_cast<uint16_t>(port);
  api->thread_ = std::thread([s = api->server_.get()] {
    if (!s->listen_after_bind()) LOG(ERROR) << "the API stopped listening";
  });
  api->server_->wait_until_ready();
  api->watcher_ =
      std::jthread([&state = trees.state, &info = trees.info,
                    events = api->events_](const std::stop_token& stop) {
        WatchTrees(stop, state, info, *events);
      });
  return api;
}

ApiServer::~ApiServer() {
  cfg_.RemoveOnChange(cfg_listener_);
  events_->Close();
  server_->stop();
  if (thread_.joinable()) thread_.join();
}

}  // namespace wsc_server
