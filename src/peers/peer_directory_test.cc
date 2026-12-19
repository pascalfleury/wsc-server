#include "src/peers/peer_directory.h"

#include <memory>
#include <string>
#include <thread>
#include <vector>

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
#include "src/metrics/metrics.h"
#include "src/peers/reach.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::IsEmpty;

constexpr absl::Duration kWait = absl::Seconds(10);

// A JSON API that answers /api/v1/info/placement with `body`.
class PlacementServer {
 public:
  explicit PlacementServer(std::string body, std::string host = "127.0.0.1")
      : body_(std::move(body)), host_(std::move(host)) {
    server_.Get("/api/v1/info/placement",
                [this](const httplib::Request&, httplib::Response& response) {
                  response.set_content(body_, "application/json");
                });
    port_ = server_.bind_to_any_port(host_);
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

  // Waits until the directory knows `n` peers.
  bool WaitKnown(size_t n) {
    for (const absl::Time end = absl::Now() + kWait; absl::Now() < end;) {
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

TEST_F(PeerDirectoryTest, ASilentPeerDoesNotDelayTheOthers) {
  // Listening, so a connect succeeds, but never answering: each costs its
  // read timeout.
  std::vector<asio::ip::tcp::acceptor> silent;
  std::vector<std::string> listed;
  for (int i = 0; i < 4; ++i) {
    silent.emplace_back(io_, asio::ip::tcp::endpoint(
                                 asio::ip::make_address("127.0.0.1"), 0));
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

}  // namespace
}  // namespace wsc_server
