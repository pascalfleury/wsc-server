#include "src/peers/peer_directory.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "httplib.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "src/discovery/mdns_browser.h"
#include "src/metrics/metrics.h"
#include "src/peers/reach.h"

namespace wsc_server {
namespace {

// Stands in for the OS's DNS-SD service; reset by each test that browses.
struct FakeDnsSd {
  absl::Mutex mutex;
  int refusals ABSL_GUARDED_BY(mutex) = 0;       // of the next browses
  uint16_t api_port ABSL_GUARDED_BY(mutex) = 0;  // of the server announced
  MdnsBrowse* browse ABSL_GUARDED_BY(mutex) = nullptr;  // the one that runs
};

FakeDnsSd& DnsSd() {
  static FakeDnsSd fake;
  return fake;
}

}  // namespace

// Linked instead of the library's: these are its OS seam (mdns_browser.h).
struct MdnsBrowse {
  asio::any_io_executor executor;
  MdnsBrowseEvents events;
};

void MdnsBrowseDeleter::operator()(MdnsBrowse* browse) const {
  {
    const absl::MutexLock lock(DnsSd().mutex);
    if (DnsSd().browse == browse) DnsSd().browse = nullptr;
  }
  delete browse;
}

absl::StatusOr<MdnsBrowsePtr> BrowseMdns(const asio::any_io_executor& executor,
                                         std::span<const std::string> types,
                                         MdnsBrowseEvents events,
                                         size_t /*max_resolves*/) {
  const absl::MutexLock lock(DnsSd().mutex);
  if (DnsSd().refusals > 0) {
    --DnsSd().refusals;
    return absl::UnavailableError("no DNS-SD");
  }
  MdnsBrowsePtr browse(new MdnsBrowse{executor, std::move(events)});
  DnsSd().browse = browse.get();
  asio::post(executor,
             [browse = browse.get(), type = types[0], port = DnsSd().api_port] {
               browse->events.added(
                   1, {.key = {.type = type, .name = "b"},
                       .host = "127.0.0.1",
                       .port = 8080,
                       .txt = {{"id", "b"}, {"api", std::to_string(port)}}});
             });
  return browse;
}

namespace {

using ::testing::AllOf;
using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::IsEmpty;

constexpr absl::Duration kWait = absl::Seconds(10);

// A JSON API that answers /api/v1/info/placement with `body`.
class PlacementServer {
 public:
  explicit PlacementServer(std::string body, std::string host = "127.0.0.1",
                           int port = 0)
      : body_(std::move(body)), host_(std::move(host)) {
    server_.Get("/api/v1/info/placement",
                [this](const httplib::Request&, httplib::Response& response) {
                  response.set_content(body_, "application/json");
                });
    if (port == 0) {
      port_ = server_.bind_to_any_port(host_);
    } else {
      port_ = server_.bind_to_port(host_, port) ? port : 0;
    }
    if (port_ <= 0) return;
    thread_ = std::thread([this] { server_.listen_after_bind(); });
    server_.wait_until_ready();
  }
  ~PlacementServer() { Stop(); }
  PlacementServer(const PlacementServer&) = delete;
  PlacementServer& operator=(const PlacementServer&) = delete;

  void Stop() {
    server_.stop();
    if (thread_.joinable()) thread_.join();
  }
  [[nodiscard]] bool listening() const { return port_ > 0; }
  [[nodiscard]] uint16_t port() const { return static_cast<uint16_t>(port_); }
  [[nodiscard]] std::string address() const {
    const bool v6 = host_.find(':') != std::string::npos;
    return (v6 ? "[" + host_ + "]" : host_) + ":" + std::to_string(port_);
  }

 private:
  const std::string body_;
  const std::string host_;
  httplib::Server server_;
  int port_ = 0;
  std::thread thread_;
};

wsc::Packet ArtNet() {
  return {
      .header = {.flags = static_cast<uint16_t>(wsc::flags::kTransport |
                                                wsc::flags::kGateway),
                 .id = 1},
      .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kArtNet,
                                            .iface = wsc::Iface::kUdp,
                                            .addr_type = wsc::AddrType::kNone,
                                            .addr_data = {},
                                            .params = {}},
      .body =
          wsc::StreamChannels{.universe = 1, .start_channel = 1, .values = {}}};
}

class PeerDirectoryTest : public testing::Test {
 protected:
  ~PeerDirectoryTest() override {
    directory_.reset();  // its links, before the io_context
  }

  void Start(std::vector<std::string> listed) {
    directory_ = std::make_unique<PeerDirectory>(
        io_.get_executor(), clock_,
        PeerDirectory::Options{
            .self = "a", .listed = std::move(listed), .find = false},
        metrics_);
    directory_->Start();
  }

  // Finds its peers through FakeDnsSd, which refuses the first `refusals`
  // browses and then announces the server at `api_port`.
  void StartFinding(uint16_t api_port, int refusals) {
    {
      const absl::MutexLock lock(DnsSd().mutex);
      DnsSd().refusals = refusals;
      DnsSd().api_port = api_port;
    }
    directory_ = std::make_unique<PeerDirectory>(
        io_.get_executor(), clock_,
        PeerDirectory::Options{.self = "a", .listed = {}}, metrics_);
    directory_->Start();
  }

  // A listed peer whose name `resolve` looks up.
  void StartNamed(uint16_t port, PeerDirectory::Resolve resolve) {
    directory_ = std::make_unique<PeerDirectory>(
        io_.get_executor(), clock_,
        PeerDirectory::Options{.self = "a",
                               .listed = {"b.local:" + std::to_string(port)},
                               .find = false,
                               .resolve = std::move(resolve)},
        metrics_);
    directory_->Start();
  }

  // Waits until the directory knows `n` peers.
  bool WaitKnown(size_t n, absl::Duration wait = kWait) {
    for (const absl::Time end = absl::Now() + wait; absl::Now() < end;) {
      if (directory_->Known().size() == n) return true;
      absl::SleepFor(absl::Milliseconds(20));
    }
    return false;
  }

  SystemClock clock_;
  Metrics metrics_;
  asio::io_context io_;
  std::unique_ptr<PeerDirectory> directory_;
};

TEST_F(PeerDirectoryTest, ChoosesAListedPeerForWhatItOutputs) {
  PlacementServer self(R"({"id": "a", "port": 8080, "outputs": ["artnet"]})");
  PlacementServer peer(R"({"id": "b", "port": 8080, "outputs": ["artnet"]})");
  Start({self.address(), peer.address()});
  ASSERT_TRUE(WaitKnown(1));
  EXPECT_THAT(directory_->Known(), ElementsAre(Field(&Reach::id, "b")));
  EXPECT_EQ(directory_->Choose(ArtNet(), false).size(), 1u);
  EXPECT_THAT(directory_->Choose(ArtNet(), true), IsEmpty());
}

TEST_F(PeerDirectoryTest, ReachesAPeerListedByItsIpv6Address) {
  PlacementServer peer(R"({"id": "b", "port": 8080, "outputs": ["artnet"]})",
                       "::1");
  if (!peer.listening()) GTEST_SKIP() << "no IPv6 loopback";
  Start({peer.address()});
  ASSERT_TRUE(WaitKnown(1));
  EXPECT_THAT(directory_->Known(), ElementsAre(Field(&Reach::id, "b")));
}

TEST_F(PeerDirectoryTest, ForgetsAPeerThatStopsAnswering) {
  PlacementServer peer(R"({"id": "b", "port": 8080, "outputs": ["artnet"]})");
  Start({peer.address(), "127.0.0.1:notaport"});
  ASSERT_TRUE(WaitKnown(1));
  peer.Stop();
  ASSERT_TRUE(WaitKnown(0));
  EXPECT_THAT(directory_->Choose(ArtNet(), false), IsEmpty());
}

TEST_F(PeerDirectoryTest, ListsAServerThatStoppedAnsweringAsNotConnected) {
  using Server = PeerDirectory::Server;
  PlacementServer self(R"({"id": "a", "port": 8080})");
  PlacementServer peer(R"({"id": "b", "port": 8081})");
  // The second name of the same server adds none.
  const std::string port = std::to_string(peer.port());
  Start({self.address(), peer.address(), "localhost:" + port});
  ASSERT_TRUE(WaitKnown(1));
  const auto listed = [&](bool connected) {
    return ElementsAre(AllOf(Field(&Server::id, "b"),
                             Field(&Server::api, peer.address()),
                             Field(&Server::url, "ws://127.0.0.1:8081"),
                             Field(&Server::connected, connected)));
  };
  EXPECT_THAT(directory_->Servers(), listed(true));
  peer.Stop();
  ASSERT_TRUE(WaitKnown(0));
  EXPECT_THAT(directory_->Servers(), listed(false));
}

TEST_F(PeerDirectoryTest, ListsAFoundServerThatNeverAnswered) {
  using Server = PeerDirectory::Server;
  uint16_t port = 0;
  {
    const PlacementServer gone("{}");
    port = gone.port();
  }
  StartFinding(port, /*refusals=*/0);
  for (const absl::Time end = absl::Now() + kWait;
       directory_->Servers().empty() && absl::Now() < end;) {
    absl::SleepFor(absl::Milliseconds(20));
  }
  EXPECT_THAT(
      directory_->Servers(),
      ElementsAre(AllOf(Field(&Server::name, "b"), Field(&Server::id, "b"),
                        Field(&Server::url, "ws://127.0.0.1:8080"),
                        Field(&Server::connected, false))));
}

TEST_F(PeerDirectoryTest, ASilentPeerDoesNotDelayTheOthers) {
  // Listening, so a connect succeeds, but never answering: each costs its
  // read timeout.
  std::vector<asio::ip::tcp::acceptor> silent;
  std::vector<std::string> listed;
  for (int i = 0; i < 4; ++i) {
    silent.emplace_back(
        io_, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
    listed.push_back("127.0.0.1:" +
                     std::to_string(silent.back().local_endpoint().port()));
  }
  PlacementServer peer(R"({"id": "b", "port": 8080, "outputs": ["artnet"]})");
  listed.push_back(peer.address());
  const absl::Time start = absl::Now();
  Start(std::move(listed));
  ASSERT_TRUE(WaitKnown(1));
  EXPECT_LT(absl::Now() - start, absl::Seconds(2));
}

TEST_F(PeerDirectoryTest, SurvivesADeeplyNestedAnswer) {
  constexpr size_t kDepth = 200000;
  PlacementServer hostile(R"({"id": "c", "port": 8080, "outputs": )" +
                          std::string(kDepth, '[') + std::string(kDepth, ']') +
                          "}");
  PlacementServer peer(R"({"id": "b", "port": 8080, "outputs": ["artnet"]})");
  Start({hostile.address(), peer.address()});
  ASSERT_TRUE(WaitKnown(1));
  EXPECT_THAT(directory_->Known(), ElementsAre(Field(&Reach::id, "b")));
}

TEST_F(PeerDirectoryTest, APeerThatDripsItsAnswerDoesNotHoldUpTheStop) {
  httplib::Server slow;
  std::atomic<bool> asked = false;
  slow.Get("/api/v1/info/placement", [&asked](const httplib::Request&,
                                              httplib::Response& response) {
    asked = true;
    response.set_content_provider(1000, "application/json",
                                  [](size_t, size_t, httplib::DataSink& sink) {
                                    absl::SleepFor(absl::Milliseconds(200));
                                    return sink.write(" ", 1);
                                  });
  });
  const int port = slow.bind_to_any_port("127.0.0.1");
  ASSERT_GT(port, 0);
  std::thread serving([&slow] { slow.listen_after_bind(); });
  slow.wait_until_ready();
  Start({"127.0.0.1:" + std::to_string(port)});
  while (!asked) absl::SleepFor(absl::Milliseconds(5));
  const absl::Time stop = absl::Now();
  directory_.reset();
  EXPECT_LT(absl::Now() - stop, absl::Seconds(5));
  slow.stop();
  serving.join();
}

// A device could announce ever new addresses, and a link lives on until the
// io_context has stopped.
// The outputs are off while a restart waits for this.
TEST_F(PeerDirectoryTest, StopsAtOnceWhileAPeerIsSilent) {
  asio::ip::tcp::acceptor silent(
      io_, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
  Start({"127.0.0.1:" + std::to_string(silent.local_endpoint().port())});
  const asio::ip::tcp::socket asked = silent.accept();
  const absl::Time start = absl::Now();
  directory_.reset();
  EXPECT_LT(absl::Now() - start, absl::Milliseconds(300));
}

TEST_F(PeerDirectoryTest, KeepsNoMoreLinksThanItsLimit) {
  PlacementServer b(R"({"id": "b", "port": 8080, "outputs": ["artnet"]})");
  PlacementServer c(R"({"id": "c", "port": 8081, "outputs": ["artnet"]})");
  directory_ = std::make_unique<PeerDirectory>(
      io_.get_executor(), clock_,
      PeerDirectory::Options{.self = "a",
                             .listed = {b.address(), c.address()},
                             .find = false,
                             .max_links = 1},
      metrics_);
  directory_->Start();
  ASSERT_TRUE(WaitKnown(1));
  EXPECT_FALSE(WaitKnown(2, 2 * PeerDirectory::kPoll));
  EXPECT_THAT(directory_->Known(), ElementsAre(Field(&Reach::id, "b")));
}

TEST_F(PeerDirectoryTest, SearchesAgainWhenDnsSdWasNotReadyAtTheStart) {
  PlacementServer peer(R"({"id": "b", "port": 8080, "outputs": ["artnet"]})");
  StartFinding(peer.port(), /*refusals=*/1);
  // The browser tries again after 10 s.
  ASSERT_TRUE(WaitKnown(1, absl::Seconds(20)));
  EXPECT_THAT(directory_->Known(), ElementsAre(Field(&Reach::id, "b")));
}

TEST_F(PeerDirectoryTest, KeepsThePeersFoundWhileDnsSdIsDown) {
  PlacementServer peer(R"({"id": "b", "port": 8080, "outputs": ["artnet"]})");
  StartFinding(peer.port(), /*refusals=*/0);
  ASSERT_TRUE(WaitKnown(1));
  {
    const absl::MutexLock lock(DnsSd().mutex);
    ASSERT_NE(DnsSd().browse, nullptr);
    DnsSd().refusals = 1000;
    asio::post(DnsSd().browse->executor, [browse = DnsSd().browse] {
      browse->events.failed(absl::UnavailableError("DNS-SD stopped"));
    });
  }
  // Over some polls: the peer still answers, so it stays.
  EXPECT_FALSE(WaitKnown(0, 3 * PeerDirectory::kPoll));
}

// A name under .local has no address any more once the mDNS service stops.
TEST_F(PeerDirectoryTest, KeepsAPeerWhoseNameIsNoLongerFound) {
  PlacementServer peer(R"({"id": "b", "port": 8080, "outputs": ["artnet"]})");
  const auto found = std::make_shared<std::atomic<bool>>(true);
  StartNamed(peer.port(), [found](const std::string& host) {
    EXPECT_EQ(host, "b.local");
    return *found ? std::vector<std::string>{"127.0.0.1"}
                  : std::vector<std::string>{};
  });
  ASSERT_TRUE(WaitKnown(1));
  *found = false;
  EXPECT_FALSE(WaitKnown(0, 3 * PeerDirectory::kPoll));
  peer.Stop();
  EXPECT_TRUE(WaitKnown(0));
}

TEST_F(PeerDirectoryTest, LooksANameUpAgainWhenAnotherServerHasItsAddress) {
  auto peer = std::make_unique<PlacementServer>(
      R"({"id": "b", "port": 8080, "outputs": ["artnet"]})");
  PlacementServer moved(R"({"id": "b", "port": 8081, "outputs": ["artnet"]})",
                        "127.0.0.2", peer->port());
  if (!moved.listening()) GTEST_SKIP() << "no second loopback address";
  const auto address = std::make_shared<std::atomic<const char*>>("127.0.0.1");
  StartNamed(peer->port(), [address](const std::string&) {
    return std::vector<std::string>{address->load()};
  });
  ASSERT_TRUE(WaitKnown(1));
  EXPECT_THAT(directory_->Known(), ElementsAre(Field(&Reach::port, 8080)));
  *address = "127.0.0.2";
  const uint16_t port = peer->port();
  peer.reset();
  PlacementServer other(R"({"id": "c", "port": 8082, "outputs": ["artnet"]})",
                        "127.0.0.1", port);
  ASSERT_TRUE(other.listening());
  const absl::Time end = absl::Now() + kWait;
  while (absl::Now() < end && (directory_->Known().size() != 1 ||
                               directory_->Known()[0].port != 8081)) {
    absl::SleepFor(absl::Milliseconds(20));
  }
  EXPECT_THAT(directory_->Known(), ElementsAre(Field(&Reach::port, 8081)));
}

}  // namespace
}  // namespace wsc_server
