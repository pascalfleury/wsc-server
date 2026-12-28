#include "src/api/api_server.h"

#include <algorithm>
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
#include "absl/strings/escaping.h"
#include "absl/strings/match.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/strip.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "httplib.h"
#include "src/api/schema_texts.h"
#include "src/api/web_file.h"
#include "src/common/config_error.h"
#include "src/common/json_text.h"
#include "src/config/json_pointer.h"
#include "src/config/merge_patch.h"
#include "src/config/schema_check.h"
#include "src/platform/ip_address.h"
#include "src/platform/listen_socket.h"

namespace wsc_server {

using config::ConfigStore;
using config::DumpJson;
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
  // Waits until changes from now on are logged: the watcher knows the values
  // to compare with. Returns at once when the log is closed.
  void AwaitWatcher() ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    const auto ready = [this]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_) {
      return closed_ || watched_;
    };
    mutex_.Await(absl::Condition(&ready));
  }
  void Leave() ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    --readers_;
  }
  // For the watcher: whether anybody reads. If not, a reader that comes waits
  // for SetWatched().
  bool HasReaders() ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    if (readers_ == 0) watched_ = false;
    return readers_ > 0;
  }
  void SetWatched() ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    watched_ = true;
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
  bool watched_ ABSL_GUARDED_BY(mutex_) = false;  // see AwaitWatcher()
};

namespace {

constexpr size_t kMaxBody = size_t{1} << 20;
// Threads of the HTTP server that stay, and how many it may add for requests:
// a connection that is kept alive holds one, so there are more than cores.
constexpr size_t kThreads = 8;
constexpr size_t kRequestThreads = 32;
constexpr absl::Duration kKeepAlive = absl::Seconds(15);
constexpr std::string_view kJson = "application/json";

int HttpStatus(const absl::Status& status) {
  switch (status.code()) {
    case absl::StatusCode::kInvalidArgument:
      return 400;
    case absl::StatusCode::kUnauthenticated:
      return 403;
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

void Reply(httplib::Response& res, const Json& body) {
  res.status = 200;
  res.set_content(DumpJson(body), std::string(kJson));
}

void ReplyError(httplib::Response& res, const absl::Status& status) {
  res.status = HttpStatus(status);
  if (res.status == 405) res.set_header("Allow", "GET");
  res.set_content(DumpJson(config::ErrorDocument(status)), std::string(kJson));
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
// stream"); a slow node's every kSlowRounds times that. A node that appears
// sends its value, one that goes sends null.
void WatchTrees(const std::stop_token& stop, const LiveTree& state,
                const LiveTree& info, EventLog& events) {
  constexpr auto kCoalesce = std::chrono::milliseconds(100);
  constexpr uint64_t kSlowRounds = 10;
  const std::array<std::pair<std::string_view, const LiveTree*>, 2> trees = {
      {{"state", &state}, {"info", &info}}};
  std::array<std::map<std::string, Json>, 2> last;
  bool watching = false;  // last holds the values the readers know
  uint64_t round = 0;     // since a reader came
  std::mutex mutex;
  std::condition_variable_any never;
  std::unique_lock lock(mutex);
  while (!never.wait_for(lock, stop, kCoalesce, [] { return false; }) &&
         !stop.stop_requested()) {
    if (!events.HasReaders()) {
      watching = false;
      round = 0;
      continue;
    }
    const bool slow = round++ % kSlowRounds == 0;
    for (size_t i = 0; i < trees.size(); ++i) {
      const auto& [name, tree] = trees[i];
      const auto send = [&events, &watching, name](const std::string& path,
                                                   const Json& patch) {
        if (!watching) return;
        events.Append(
            DumpJson(Json({{"tree", name}, {"path", path}, {"patch", patch}})));
      };
      std::map<std::string, Json> now;
      for (auto& [path, value] : tree->Values(slow)) {
        auto old = last[i].extract(path);
        if (!value) {  // not read this time
          if (!old.empty()) now.insert(std::move(old));
          continue;
        }
        if (old.empty()) {
          send(path, *value);
        } else if (old.mapped() != *value) {
          send(path, MergeDiff(old.mapped(), *value));
        }
        now.emplace(path, *std::move(value));
      }
      for (const auto& [path, value] : last[i]) send(path, nullptr);  // gone
      last[i] = std::move(now);
    }
    if (!watching) events.SetWatched();
    watching = true;
  }
}

std::string Event(std::string_view tree, const ConfigStore::Change& change) {
  return DumpJson(Json({{"tree", tree},
                        {"path", change.path},
                        {"patch", change.patch},
                        {"revision", change.revision}}));
}

// `host`, a Host header, without its port and the root's dot.
std::string_view HostName(std::string_view host) {
  if (host.starts_with('[')) return host.substr(1, host.find(']') - 1);
  host = host.substr(0, host.find(':'));
  absl::ConsumeSuffix(&host, ".");
  return host;
}

// Whether `name` is an address or a name that nobody can register on the
// Internet, or one of `names`.
bool IsOurs(std::string_view name, const std::vector<std::string>& names) {
  const auto is_name = [name](std::string_view other) {
    return absl::EqualsIgnoreCase(name, other);
  };
  constexpr std::array<std::string_view, 4> kLocal = {
      ".local", ".lan", ".internal", ".home.arpa"};
  return ParseIpv4(name) || ParseIpv6(name) || !absl::StrContains(name, '.') ||
         std::ranges::any_of(kLocal,
                             [name](std::string_view domain) {
                               return absl::EndsWithIgnoreCase(name, domain);
                             }) ||
         std::ranges::any_of(names, is_name);
}

// Refuses what a web page of somebody else's makes a browser on this network
// send: a request from another site names it in Origin, and a page whose own
// name points to this server (DNS rebinding) sends that name as Host.
absl::Status CheckSender(const httplib::Request& req,
                         const std::vector<std::string>& names) {
  const std::string host = req.get_header_value("Host");
  if (!IsOurs(HostName(host), names)) {
    return config::Error(config::kForbidden,
                         absl::StrCat("\"", host,
                                      "\" is not a name of this server; add it "
                                      "to /server/api_hosts"),
                         {{"header", "Host"}, {"value", host}});
  }
  if (!req.has_header("Origin")) return absl::OkStatus();  // not a browser
  const std::string origin = req.get_header_value("Origin");
  std::string_view site = origin;
  if ((absl::ConsumePrefix(&site, "http://") ||
       absl::ConsumePrefix(&site, "https://")) &&
      absl::EqualsIgnoreCase(site, host)) {
    return absl::OkStatus();
  }
  return config::Error(
      config::kForbidden,
      absl::StrCat("a web page of \"", origin, "\" may not use this API"),
      {{"header", "Origin"}, {"value", origin}});
}

void AddRoutes(httplib::Server& server, const ApiServer::Options& options,
               ApiServer::Trees trees,
               const std::shared_ptr<EventLog>& events) {
  const int max_streams = options.max_event_streams;
  const auto live = [trees](std::string_view tree) -> const config::LiveTree& {
    return tree == "state" ? trees.state : trees.info;
  };

  server.set_pre_routing_handler(
      [names = options.host_names](const httplib::Request& req,
                                   httplib::Response& res) {
        const absl::Status status = CheckSender(req, names);
        if (status.ok()) return httplib::Server::HandlerResponse::Unhandled;
        LOG_EVERY_N_SEC(WARNING, 10)
            << "API request refused: " << absl::CHexEscape(status.message());
        ReplyError(res, status);
        return httplib::Server::HandlerResponse::Handled;
      });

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
        if (tree == "info") {
          ReplyError(res, config::Error(config::kReadOnly,
                                        "the info tree is read-only",
                                        {{"tree", tree}}));
          return;
        }
        const std::optional<uint64_t> if_match = IfMatch(req);
        if (tree == "state" && if_match) {
          ReplyError(res, config::Error(config::kNoRevision,
                                        "the state tree has no revision for "
                                        "If-Match to compare",
                                        {{"tree", tree}}));
          return;
        }
        const absl::StatusOr<Json> patch = config::ParseJson(req.body);
        if (!patch.ok()) {
          ReplyError(res, patch.status());
          return;
        }
        if (tree == "state") {
          if (const absl::Status status = trees.state.Patch(path, *patch);
              !status.ok()) {
            ReplyError(res, status);
            return;
          }
          ReplyResult(res, trees.state.Get(path));
          return;
        }
        const absl::StatusOr<uint64_t> revision =
            trees.cfg.Patch(path, *patch, if_match);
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
        const auto schema_of = [&](std::string_view at) {
          return tree == "cfg" ? trees.cfg.Schema(at) : live(tree).Schema(at);
        };
        if (const auto known = schema_of(path); !known.ok()) {
          ReplyError(res, known.status());
          return;
        }
        // The whole tree's: a title is made from the key above its schema.
        absl::StatusOr<Json> schema = schema_of("");
        if (!schema.ok()) {
          ReplyError(res, schema.status());
          return;
        }
        const std::string language =
            ChooseLanguage(req.get_param_value("lang"),
                           req.get_header_value("Accept-Language"));
        AddTexts(*schema, language);
        res.set_header("Content-Language", language);
        res.set_header("Vary", "Accept-Language");
        const Json* part =
            config::SubSchema(*schema, config::ParsePointer(path).value());
        // A node may have gone in between.
        ReplyResult(res, part != nullptr
                             ? absl::StatusOr<Json>(*part)
                             : absl::StatusOr<Json>(config::NotFound(path)));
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
        events->AwaitWatcher();
        res.set_header("Cache-Control", "no-cache");
        res.set_chunked_content_provider(
            "text/event-stream",
            [events, next = events->end()](size_t offset,
                                           httplib::DataSink& sink) mutable {
              // Firefox reports a stream as open once it gets something.
              if (offset == 0) return sink.write(": open\n\n", 8);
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
                  res.set_content(DumpJson(restart()), std::string(kJson));
                });
  }

  // Last, since the first route that matches a request gets it. A path that
  // is no file is answered by the error handler.
  server.Get("/.*", [files = options.web_files](const httplib::Request& req,
                                                httplib::Response& res) {
    const auto file = std::ranges::find(files, req.path, &WebFile::path);
    if (file == files.end()) {
      res.status = 404;
      return;
    }
    // The app loads nothing from elsewhere, runs no script inside its pages
    // and is shown in no page of another site. It may run WebAssembly and set
    // styles, which Flutter does.
    res.set_header("Content-Security-Policy",
                   "default-src 'self'; script-src 'self' 'wasm-unsafe-eval'; "
                   "style-src 'self' 'unsafe-inline'; base-uri 'self'; "
                   "form-action 'none'; frame-ancestors 'none'");
    res.set_header("X-Content-Type-Options", "nosniff");
    // The browser keeps the file and asks each time whether it is current:
    // another version of the server brings other files.
    res.set_header("Cache-Control", "no-cache");
    res.set_header("ETag", std::string(file->etag));
    if (req.get_header_value("If-None-Match") == file->etag) {
      res.status = 304;
      return;
    }
    res.set_header("Content-Encoding", "gzip");
    res.set_content(file->gzip.data(), file->gzip.size(),
                    std::string(file->type));
  });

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
  // Each change stream holds a thread for as long as it is open. The others
  // are for the requests alone, so these are answered whatever is streaming.
  server->new_task_queue = [streams = options.max_event_streams] {
    return new httplib::ThreadPool(
        kThreads, kRequestThreads + static_cast<size_t>(streams));
  };
  // Its default shares the port with other programs.
  server->set_socket_options(
      [](socket_t socket) { ListenAlone(static_cast<std::intptr_t>(socket)); });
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
