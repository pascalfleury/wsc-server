#include "src/api/api_server.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "httplib.h"
#include "libwsc_server/asio.h"
#include "src/api/web_file.h"
#include "src/config/config_store.h"
#include "src/config/live_tree.h"

namespace wsc_server {
namespace {

using config::Json;

const Json kArtNetSchema = Json::parse(R"({
  "type": "object",
  "additionalProperties": false,
  "properties": {
    "merge": {"type": "string", "enum": ["htp", "ltp"]},
    "sync": {"type": "boolean"}
  }})");

// The server sends the content as it is, so any bytes do.
constexpr std::array kWebFiles = {
    WebFile{.path = "/", .type = "text/html", .etag = "\"1\"", .gzip = "page"},
    WebFile{.path = "/a/b.js",
            .type = "text/javascript",
            .etag = "\"2\"",
            .gzip = std::string_view("\0\1", 2)}};

class ApiServerTest : public testing::Test {
 protected:
  void SetUp() override {
    const auto* info = testing::UnitTest::GetInstance()->current_test_info();
    dir_ = std::filesystem::path(testing::TempDir()) /
           (std::string("wsc_api_") + info->name());
    std::filesystem::remove_all(dir_, ignored_);
    store_ = *config::ConfigStore::Open(dir_ / "config.json");
    ASSERT_TRUE(store_
                    ->Register({.path = "/outputs/artnet",
                                .schema = kArtNetSchema,
                                .defaults = {{"merge", "htp"}, {"sync", false}},
                                .check = nullptr,
                                .apply = nullptr},
                               {{"sync", true}})
                    .ok());
    ASSERT_TRUE(info_
                    .Register({.path = "/server",
                               .schema = {{"type", "object"}},
                               .get = [] { return Json({{"version", "1"}}); }})
                    .ok());
    absl::StatusOr<std::unique_ptr<ApiServer>> api = ApiServer::Start(
        {.port = 0,
         .bind_address = "127.0.0.1",
         .max_event_streams = 1,
         .server_id = "0a1b2c3d-0000-4000-8000-000000000001",
         .restart =
             [this] {
               ++restarts_;
               return Json({{"generation", 2}, {"api_restart", false}});
             },
         .web_files = kWebFiles},
        {.cfg = *store_, .state = state_, .info = info_});
    ASSERT_TRUE(api.ok()) << api.status();
    api_ = *std::move(api);
    client_ = std::make_unique<httplib::Client>("127.0.0.1", api_->port());
  }
  void TearDown() override {
    api_.reset();
    std::filesystem::remove_all(dir_, ignored_);
  }

  static std::string Etag(uint64_t revision) {
    return absl::StrCat("\"", revision, "\"");
  }
  static Json Body(const httplib::Result& result) {
    return Json::parse(result->body, nullptr, false);
  }
  httplib::Result Patch(const std::string& path, const Json& patch,
                        const httplib::Headers& headers = {}) {
    return client_->Patch(path, headers, patch.dump(),
                          "application/merge-patch+json");
  }

  std::filesystem::path dir_;
  std::error_code ignored_;
  std::unique_ptr<config::ConfigStore> store_;
  config::LiveTree state_;
  config::LiveTree info_;
  std::unique_ptr<ApiServer> api_;
  std::unique_ptr<httplib::Client> client_;
  std::atomic<int> restarts_ = 0;
};

TEST_F(ApiServerTest, EveryResponseNamesTheServer) {
  for (const char* path : {"/api/v1/info/server", "/api/v1/nowhere"}) {
    const httplib::Result result = client_->Get(path);
    ASSERT_TRUE(result) << path;
    EXPECT_EQ(result->get_header_value("X-WSC-Server-Id"),
              "0a1b2c3d-0000-4000-8000-000000000001")
        << path << " " << result->status;
  }
}

TEST_F(ApiServerTest, FailsWhenThePortIsTaken) {
  const auto second =
      ApiServer::Start({.port = api_->port(),
                        .bind_address = "127.0.0.1",
                        .server_id = "",
                        .restart = nullptr},
                       {.cfg = *store_, .state = state_, .info = info_});
  EXPECT_EQ(second.status().code(), absl::StatusCode::kUnavailable);
}

TEST_F(ApiServerTest, ReadsTreesLayersAndSchemas) {
  httplib::Result cfg = client_->Get("/api/v1/cfg/outputs/artnet");
  ASSERT_TRUE(cfg);
  EXPECT_EQ(cfg->status, 200);
  EXPECT_EQ(Body(cfg), Json({{"merge", "htp"}, {"sync", true}}));
  EXPECT_EQ(cfg->get_header_value("ETag"), Etag(store_->revision()));

  EXPECT_EQ(Body(client_->Get("/api/v1/cfg/outputs/artnet?layer=defaults")),
            Json({{"merge", "htp"}, {"sync", false}}));
  EXPECT_EQ(Body(client_->Get("/api/v1/cfg/outputs/artnet/merge?layer=flags")),
            nullptr);
  EXPECT_EQ(Body(client_->Get("/api/v1/info"))["server"]["version"], "1");
  Json titled = kArtNetSchema;
  titled["title"] = "Art-Net";
  titled["properties"]["merge"]["title"] = "Merge";
  titled["properties"]["sync"]["title"] = "ArtSync";
  EXPECT_EQ(Body(client_->Get("/api/v1/schema/cfg/outputs/artnet")), titled);

  httplib::Result bad_layer = client_->Get("/api/v1/cfg?layer=mine");
  EXPECT_EQ(bad_layer->status, 400);
  EXPECT_EQ(Body(bad_layer)["error"]["code"], "bad_query");
}

TEST_F(ApiServerTest, SchemasSpeakTheLanguageOfTheClient) {
  const std::string path = "/api/v1/schema/cfg/outputs/artnet/merge";
  const auto title = [](const httplib::Result& answer) {
    return Body(answer)["title"];
  };
  const httplib::Result german = client_->Get(
      path, httplib::Headers{{"Accept-Language", "de-CH,de;q=0.9,en;q=0.5"}});
  EXPECT_EQ(title(german), "Zusammenführen");
  EXPECT_EQ(german->get_header_value("Content-Language"), "de");
  EXPECT_EQ(german->get_header_value("Vary"), "Accept-Language");
  EXPECT_EQ(title(client_->Get(path + "?lang=de")), "Zusammenführen");
  EXPECT_EQ(title(client_->Get(path + "?lang=en",
                               httplib::Headers{{"Accept-Language", "de"}})),
            "Merge");
  EXPECT_EQ(client_->Get("/api/v1/schema/cfg/nothing?lang=de")->status, 404);
}

TEST_F(ApiServerTest, PatchesCfgAndReturnsTheNewValue) {
  const uint64_t before = store_->revision();
  httplib::Result result =
      Patch("/api/v1/cfg/outputs/artnet", {{"merge", "ltp"}});
  ASSERT_TRUE(result);
  EXPECT_EQ(result->status, 200);
  EXPECT_EQ(Body(result), Json({{"merge", "ltp"}, {"sync", true}}));
  EXPECT_EQ(result->get_header_value("ETag"), Etag(before + 1));
  EXPECT_EQ(store_->Get("/outputs/artnet/merge").value(), "ltp");
}

TEST_F(ApiServerTest, ErrorsAreMachineReadable) {
  httplib::Result rejected =
      Patch("/api/v1/cfg/outputs/artnet", {{"merge", "xtp"}});
  EXPECT_EQ(rejected->status, 400);
  const Json error = Body(rejected)["error"];
  EXPECT_EQ(error["code"], "validation_failed");
  EXPECT_EQ(error["details"][0]["params"]["allowed"], Json({"htp", "ltp"}));

  httplib::Result not_json = client_->Patch("/api/v1/cfg", "{", "text/plain");
  EXPECT_EQ(not_json->status, 400);
  EXPECT_EQ(Body(not_json)["error"]["code"], "bad_json");

  httplib::Result missing = client_->Get("/api/v1/cfg/nope");
  EXPECT_EQ(missing->status, 404);
  EXPECT_EQ(Body(missing)["error"]["params"]["path"], "/nope");
  EXPECT_EQ(Body(client_->Get("/elsewhere"))["error"]["code"], "not_found");

  httplib::Result read_only = Patch("/api/v1/info/server", {{"version", "2"}});
  EXPECT_EQ(read_only->status, 405);
  EXPECT_EQ(read_only->get_header_value("Allow"), "GET");
  EXPECT_EQ(Body(read_only)["error"]["code"], "read_only");
}

// Request text is quoted in error documents; bytes that are not UTF-8 must
// not abort the server (JSON_NOEXCEPTION).
TEST_F(ApiServerTest, AnswersRequestsThatAreNotUtf8) {
  httplib::Result path = client_->Get("/%FF");
  ASSERT_TRUE(path);
  EXPECT_EQ(path->status, 404);
  EXPECT_EQ(Body(path)["error"]["params"]["path"], "/\uFFFD");

  httplib::Result layer = client_->Get("/api/v1/cfg?layer=%FF");
  ASSERT_TRUE(layer);
  EXPECT_EQ(layer->status, 400);

  httplib::Result patch = client_->Patch("/api/v1/cfg/server/name/%FF",
                                         R"("x")", "application/json");
  ASSERT_TRUE(patch);
  EXPECT_EQ(patch->status, 404);
}

// The store copies and merges a patch recursively: a deep one would overflow
// the stack.
TEST_F(ApiServerTest, RejectsDeeplyNestedPatches) {
  constexpr int kDepth = 50000;
  const std::string body =
      "{\"merge\":" + std::string(kDepth, '[') + std::string(kDepth, ']') + "}";
  httplib::Result deep = client_->Patch("/api/v1/cfg/outputs/artnet", body,
                                        "application/merge-patch+json");
  ASSERT_TRUE(deep);
  EXPECT_EQ(deep->status, 400);
  EXPECT_EQ(Body(deep)["error"]["code"], "bad_json");
}

TEST_F(ApiServerTest, PatchesStateNodes) {
  Json locks = {{"a", 1}};
  ASSERT_TRUE(
      state_
          .Register({.path = "/outputs/sacn",
                     .schema = {{"type", "object"}},
                     .get = [&locks] { return Json({{"locks", locks}}); },
                     .patch =
                         [&locks](const Json& patch) {
                           locks.merge_patch(patch["locks"]);
                           return absl::OkStatus();
                         }})
          .ok());

  httplib::Result patched =
      Patch("/api/v1/state/outputs/sacn/locks", {{"a", nullptr}});
  ASSERT_TRUE(patched);
  EXPECT_EQ(patched->status, 200);
  EXPECT_EQ(Body(patched), Json::object());
  EXPECT_EQ(locks, Json::object());
  state_.Unregister("/outputs/sacn");  // `locks` goes before the server
}

TEST_F(ApiServerTest, StaleIfMatchIsRejected) {
  const uint64_t seen = store_->revision();
  const httplib::Headers if_seen = {{"If-Match", Etag(seen)}};
  ASSERT_EQ(Patch("/api/v1/cfg/outputs/artnet/sync", false, if_seen)->status,
            200);
  httplib::Result stale =
      Patch("/api/v1/cfg/outputs/artnet/sync", true, if_seen);
  EXPECT_EQ(stale->status, 412);
  EXPECT_EQ(Body(stale)["error"]["params"],
            Json({{"expected", seen}, {"actual", seen + 1}}));
  EXPECT_EQ(
      Patch("/api/v1/cfg/outputs/artnet/sync", true, {{"If-Match", "garbage"}})
          ->status,
      412);
}

// The state has no revision: a client must not think it is protected.
TEST_F(ApiServerTest, RefusesIfMatchOnTheState) {
  Json locks = {{"a", 1}};
  ASSERT_TRUE(state_
                  .Register({.path = "/locks",
                             .schema = {{"type", "object"}},
                             .get = [&locks] { return locks; },
                             .patch =
                                 [&locks](const Json& patch) {
                                   locks.merge_patch(patch);
                                   return absl::OkStatus();
                                 }})
                  .ok());
  const Json release = {{"a", nullptr}};
  const httplib::Result refused =
      Patch("/api/v1/state/locks", release, {{"If-Match", "\"1\""}});
  EXPECT_EQ(refused->status, 412);
  EXPECT_EQ(Body(refused)["error"]["code"], "no_revision");
  EXPECT_EQ(locks, Json({{"a", 1}}));
  // "*" asks only that it is there.
  EXPECT_EQ(Patch("/api/v1/state/locks", release, {{"If-Match", "*"}})->status,
            200);
  EXPECT_EQ(locks, Json::object());
  state_.Unregister("/locks");  // `locks` goes before the server
}

// The first event in what came from the change stream, or "": comments, which
// start with a colon, are none.
std::string EventIn(const std::string& received) {
  const size_t begin = received.find("data: ");
  const size_t end = received.find("\n\n", begin);
  if (end == std::string::npos) return "";
  return received.substr(begin + 6, end - begin - 6);
}

TEST_F(ApiServerTest, TellsAtOnceThatTheChangeStreamIsOpen) {
  std::string received;
  client_->set_read_timeout(std::chrono::seconds(2));
  client_->Get("/api/v1/events", [&received](const char* data, size_t size) {
    received.append(data, size);
    return false;
  });
  EXPECT_EQ(received, ": open\n\n");
}

TEST_F(ApiServerTest, StreamsCfgChanges) {
  httplib::Client stream_client("127.0.0.1", api_->port());
  std::string received;  // the reader's until it is done
  std::atomic<bool> done = false;
  std::thread reader([&] {
    stream_client.Get("/api/v1/events", [&](const char* data, size_t size) {
      received.append(data, size);
      return EventIn(received).empty();
    });
    done = true;
  });
  // The stream starts at the log's end when it opens; patch until the
  // reader has seen an event.
  for (int i = 0; i < 100 && !done; ++i) {
    Patch("/api/v1/cfg/outputs/artnet/merge", i % 2 == 0 ? "ltp" : "htp");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  reader.join();
  ASSERT_FALSE(EventIn(received).empty()) << received;
  const Json event = Json::parse(EventIn(received));
  EXPECT_EQ(event["tree"], "cfg");
  EXPECT_EQ(event["path"], "/outputs/artnet");
  EXPECT_TRUE(event["patch"].contains("merge"));
  EXPECT_EQ(event["revision"], store_->revision());
}

TEST_F(ApiServerTest, StreamsInfoChanges) {
  std::atomic<int> count = 0;
  ASSERT_TRUE(info_
                  .Register({.path = "/count",
                             .schema = {{"type", "object"}},
                             .get =
                                 [&count] {
                                   return Json(
                                       {{"n", count.load()}, {"same", 1}});
                                 }})
                  .ok());
  httplib::Client stream_client("127.0.0.1", api_->port());
  std::string received;  // the reader's until it is done
  std::atomic<bool> done = false;
  std::thread reader([&] {
    stream_client.Get("/api/v1/events", [&](const char* data, size_t size) {
      received.append(data, size);
      return EventIn(received).empty();
    });
    done = true;
  });
  for (int i = 0; i < 100 && !done; ++i) {
    ++count;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  reader.join();
  info_.Unregister("/count");
  ASSERT_FALSE(EventIn(received).empty()) << received;
  const Json event = Json::parse(EventIn(received));
  EXPECT_EQ(event["tree"], "info");
  EXPECT_EQ(event["path"], "/count");
  EXPECT_EQ(event["patch"].size(), 1u) << event;  // only what changed
  EXPECT_TRUE(event["patch"]["n"].is_number()) << event;
}

// A client opens the stream, loads the trees and applies the events to them:
// no change after the stream opened may be missing.
TEST_F(ApiServerTest, StreamsAChangeRightAfterTheStreamOpened) {
  std::atomic<int> count = 0;
  ASSERT_TRUE(info_
                  .Register({.path = "/count",
                             .schema = {{"type", "integer"}},
                             .get = [&count] { return Json(count.load()); }})
                  .ok());
  httplib::Client stream_client("127.0.0.1", api_->port());
  stream_client.set_read_timeout(std::chrono::seconds(2));
  std::string received;
  stream_client.Get(
      "/api/v1/events",
      [&count](const httplib::Response& /*response*/) {
        count = 1;
        return true;
      },
      [&received](const char* data, size_t size) {
        received.append(data, size);
        return EventIn(received).empty();
      });
  info_.Unregister("/count");
  EXPECT_THAT(received, testing::HasSubstr(R"("path":"/count")"));
}

TEST_F(ApiServerTest, ReadsSlowNodesLessOftenForTheChangeStream) {
  std::atomic<int> read = 0;
  std::atomic<int> read_slow = 0;
  const auto node = [](const char* path, std::atomic<int>& count, bool slow) {
    return config::LiveTree::Node{.path = path,
                                  .schema = {{"type", "integer"}},
                                  .get = [&count] { return Json(++count); },
                                  .slow = slow};
  };
  ASSERT_TRUE(info_.Register(node("/count", read, false)).ok());
  ASSERT_TRUE(info_.Register(node("/slow", read_slow, true)).ok());
  httplib::Client stream_client("127.0.0.1", api_->port());
  std::string received;
  const httplib::Result ended =
      stream_client.Get("/api/v1/events", [&](const char* data, size_t size) {
        received.append(data, size);
        return !received.contains("/slow");
      });
  info_.Unregister("/count");
  info_.Unregister("/slow");
  EXPECT_GE(read, 10);
  EXPECT_THAT(read_slow, testing::AllOf(testing::Ge(2), testing::Le(3)));
  EXPECT_FALSE(received.contains("null")) << received;  // it never went away
}

TEST_F(ApiServerTest, LimitsTheOpenChangeStreams) {
  httplib::Client first("127.0.0.1", api_->port());
  std::atomic<bool> streaming = false;
  std::thread reader([&] {
    first.Get("/api/v1/events", [&](const char* /*data*/, size_t /*size*/) {
      streaming = true;
      return true;
    });
  });
  // The first stream is open once it delivers an event.
  for (int i = 0; i < 100 && !streaming; ++i) {
    Patch("/api/v1/cfg/outputs/artnet/merge", i % 2 == 0 ? "ltp" : "htp");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_TRUE(streaming);

  httplib::Result refused = client_->Get("/api/v1/events");
  ASSERT_TRUE(refused);
  EXPECT_EQ(refused->status, 503);
  EXPECT_EQ(Body(refused)["error"]["code"], "too_many_streams");
  EXPECT_EQ(Body(refused)["error"]["params"]["limit"], 1);

  // A closed stream frees its place once the server writes to it again.
  first.stop();
  reader.join();
  int status = 0;
  for (int i = 0; i < 100 && status != 200; ++i) {
    Patch("/api/v1/cfg/outputs/artnet/merge", i % 2 == 0 ? "ltp" : "htp");
    httplib::Client again("127.0.0.1", api_->port());
    // Read the status, then hang up: an accepted stream would wait.
    again.Get(
        "/api/v1/events",
        [&status](const httplib::Response& response) {
          status = response.status;
          return false;
        },
        [](const char* /*data*/, size_t /*size*/) { return false; });
  }
  EXPECT_EQ(status, 200);
}

// Each stream holds a thread; the other requests have threads of their own.
TEST_F(ApiServerTest, AnswersWhileAllChangeStreamsAreOpen) {
  constexpr int kStreams = 40;
  api_ = *ApiServer::Start({.port = 0,
                            .bind_address = "127.0.0.1",
                            .max_event_streams = kStreams,
                            .server_id = "",
                            .restart = nullptr},
                           {.cfg = *store_, .state = state_, .info = info_});
  asio::io_context io;
  std::vector<asio::ip::tcp::socket> streams;
  for (int i = 0; i < kStreams; ++i) {
    asio::ip::tcp::socket& socket = streams.emplace_back(io);
    asio::error_code ec;
    ASSERT_FALSE(socket.connect(
        {asio::ip::make_address_v4("127.0.0.1"), api_->port()}, ec));
    asio::write(socket,
                asio::buffer(std::string_view(
                    "GET /api/v1/events HTTP/1.1\r\nHost: test\r\n\r\n")),
                ec);
    ASSERT_FALSE(ec) << ec.message();
  }
  httplib::Client client("127.0.0.1", api_->port());
  client.set_read_timeout(std::chrono::seconds(2));
  int refused = 0;  // once all are open, one more is too many
  for (int i = 0; i < 100 && refused != 503; ++i) {
    const httplib::Result result = client.Get(
        "/api/v1/events",
        [&refused](const httplib::Response& response) {
          refused = response.status;
          return false;
        },
        [](const char* /*data*/, size_t /*size*/) { return false; });
    if (refused == 0) break;  // no answer at all
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_EQ(refused, 503);
  const httplib::Result result = client.Get("/api/v1/info/server");
  ASSERT_TRUE(result) << httplib::to_string(result.error());
  EXPECT_EQ(result->status, 200);
}

TEST_F(ApiServerTest, RestartAnswersBeforeRestarting) {
  httplib::Result result = client_->Post("/api/v1/restart");
  ASSERT_TRUE(result);
  EXPECT_EQ(result->status, 202);
  EXPECT_EQ(Body(result), Json({{"generation", 2}, {"api_restart", false}}));
  EXPECT_EQ(restarts_, 1);
  EXPECT_EQ(client_->Get("/api/v1/restart")->status, 404);  // POST only
}

TEST_F(ApiServerTest, ServesTheWebApp) {
  client_->set_decompress(false);
  const httplib::Result page = client_->Get("/");
  ASSERT_TRUE(page);
  EXPECT_EQ(page->status, 200);
  EXPECT_EQ(page->body, "page");
  EXPECT_EQ(page->get_header_value("Content-Type"), "text/html");
  EXPECT_EQ(page->get_header_value("Content-Encoding"), "gzip");
  EXPECT_THAT(page->get_header_value("Content-Security-Policy"),
              testing::HasSubstr("frame-ancestors 'none'"));
  EXPECT_EQ(client_->Get("/a/b.js")->body, std::string_view("\0\1", 2));
  for (const char* path : {"/a/bxjs", "/a", "/a/b.js/", "/../a", "/api/v1"}) {
    const httplib::Result result = client_->Get(path);
    EXPECT_EQ(result->status, 404) << path;
    EXPECT_EQ(Body(result)["error"]["code"], "not_found") << path;
  }
  EXPECT_EQ(
      client_->Get("/", httplib::Headers{{"Host", "evil.example"}})->status,
      403);
}

TEST_F(ApiServerTest, SendsAWebFileOnlyWhenItChanged) {
  client_->set_decompress(false);
  const std::string etag = client_->Get("/")->get_header_value("ETag");
  const httplib::Result same =
      client_->Get("/", httplib::Headers{{"If-None-Match", etag}});
  EXPECT_EQ(same->status, 304);
  EXPECT_EQ(same->body, "");
  EXPECT_EQ(
      client_->Get("/", httplib::Headers{{"If-None-Match", "\"0\""}})->status,
      200);
}

// A page in a browser on the same network must not reach the API: not from
// its own site, and not through a name of its own that points here.
TEST_F(ApiServerTest, RefusesRequestsFromOtherWebPages) {
  const std::string here = "127.0.0.1:" + std::to_string(api_->port());
  for (const char* origin :
       {"http://evil.example", "null", "http://127.0.0.1:1", ""}) {
    const httplib::Result result =
        client_->Post("/api/v1/restart", httplib::Headers{{"Origin", origin}});
    ASSERT_TRUE(result) << origin;
    EXPECT_EQ(result->status, 403) << origin;
    EXPECT_EQ(Body(result)["error"]["code"], "forbidden") << origin;
    EXPECT_EQ(Body(result)["error"]["params"]["value"], origin);
  }
  EXPECT_EQ(restarts_, 0);
  for (const std::string scheme : {"http://", "https://"}) {
    EXPECT_EQ(client_
                  ->Post("/api/v1/restart",
                         httplib::Headers{{"Origin", scheme + here}})
                  ->status,
              202);
  }
}

TEST_F(ApiServerTest, AnswersOnlyToNamesOfTheLocalNetwork) {
  const auto status = [this](const std::string& host) {
    const httplib::Result result =
        client_->Get("/api/v1/info/server", httplib::Headers{{"Host", host}});
    return result ? result->status : 0;
  };
  for (const char* host :
       {"127.0.0.1", "10.0.0.5:4516", "[fe80::1]:4516", "[::1]", "localhost",
        "stage:4516", "Desk.LOCAL:4516", "desk.local.:4516", "desk.lan",
        "desk.home.arpa", "desk.internal"}) {
    EXPECT_EQ(status(host), 200) << host;
  }
  for (const char* host : {"evil.example:4516", "local.evil.example",
                           "evillocal.example", "10.0.0.5.evil.example"}) {
    EXPECT_EQ(status(host), 403) << host;
  }
}

}  // namespace
}  // namespace wsc_server
