#include "src/discovery/mdns_announcer.h"

#include <cstdint>
#include <string>
#include <utility>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

#ifndef _WIN32
#include <arpa/inet.h>
#include <dns_sd.h>
#include <poll.h>
#include <unistd.h>

#include <optional>
#include <thread>

#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"
#endif

namespace wsc_server {
namespace {

using ::testing::AllOf;
using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::HasSubstr;
using ::testing::Optional;
using ::testing::Pair;

TEST(MdnsAnnouncerTest, InstanceNameFitsOneLabelAtACharacterBoundary) {
  EXPECT_EQ(InstanceName("Stage Left"), "Stage Left");
  EXPECT_EQ(InstanceName(std::string(70, 'a')), std::string(63, 'a'));
  // "é" is two bytes: at bytes 63-64 it does not fit, and goes whole.
  EXPECT_EQ(InstanceName(std::string(62, 'a') + "\xC3\xA9"),
            std::string(62, 'a'));
}

TEST(MdnsAnnouncerTest, TxtHoldsTheServerKeys) {
  EXPECT_THAT(
      Txt({.name = "Stage Left",
           .id = "6ba7b810-9dad-11d1-80b4-00c04fd430c8",
           .version = "1.1.0",
           .outputs = {"artnet", "dmx512", "sacn"},
           .port = 8080,
           .api_port = 8081}),
      ElementsAre(Pair("id", "6ba7b810-9dad-11d1-80b4-00c04fd430c8"),
                  Pair("name", "Stage Left"), Pair("ver", "1.1.0"),
                  Pair("outputs", "artnet,dmx512,sacn"), Pair("api", "8081")));
}

TEST(MdnsAnnouncerTest, TxtEntriesFit255Bytes) {
  const TxtEntries txt = Txt({.name = std::string(300, 'n'),
                              .id = "",
                              .version = "",
                              .outputs = {},
                              .port = 0,
                              .api_port = 0});
  EXPECT_EQ(txt[1].second, std::string(250, 'n'));  // "name=" + 250
}

TEST(MdnsAnnouncerTest, EncodesTxtWithALengthBytePerEntry) {
  const TxtEntries txt = {{"id", "x"}, {"api", "80"}};
  EXPECT_EQ(EncodeTxt(txt), std::string("\x04id=x\x06"
                                        "api=80"));
}

#ifndef _WIN32
// What a resolve of one service instance found.
struct Resolved {
  uint16_t port = 0;
  std::string txt;
};

void DNSSD_API OnResolved(DNSServiceRef /*ref*/, DNSServiceFlags /*flags*/,
                          uint32_t /*interface*/, DNSServiceErrorType error,
                          const char* /*full_name*/, const char* /*host*/,
                          uint16_t port, uint16_t txt_size,
                          const unsigned char* txt, void* context) {
  if (error != kDNSServiceErr_NoError) return;
  *static_cast<std::optional<Resolved>*>(context) = Resolved{
      .port = ntohs(port),
      .txt = std::string(reinterpret_cast<const char*>(txt), txt_size)};
}

// Resolves `name` of `type` through the OS's DNS-SD service, as a client
// does; nullopt when nothing answers within 10 s.
std::optional<Resolved> Resolve(const std::string& name,
                                std::string_view type) {
  std::optional<Resolved> resolved;
  const absl::Time deadline = absl::Now() + absl::Seconds(10);
  while (!resolved.has_value() && absl::Now() < deadline) {
    DNSServiceRef ref = nullptr;
    if (DNSServiceResolve(&ref, 0, kDNSServiceInterfaceIndexAny, name.c_str(),
                          std::string(type).c_str(), "local.", &OnResolved,
                          &resolved) != kDNSServiceErr_NoError) {
      return std::nullopt;
    }
    pollfd fd = {
        .fd = DNSServiceRefSockFD(ref), .events = POLLIN, .revents = 0};
    // Each try waits 1 s: the registration may still be probing.
    while (!resolved.has_value() && poll(&fd, 1, 1000) == 1) {
      if (DNSServiceProcessResult(ref) != kDNSServiceErr_NoError) break;
    }
    DNSServiceRefDeallocate(ref);
  }
  return resolved;
}

class MdnsAnnouncerOnTheOsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    thread_ = std::jthread([this] { io_.run(); });
  }
  void TearDown() override {
    work_.reset();
    io_.stop();
    thread_ = {};  // joins
  }

  asio::io_context io_;
  std::optional<asio::executor_work_guard<asio::io_context::executor_type>>
      work_{asio::make_work_guard(io_)};
  std::jthread thread_;
};

TEST_F(MdnsAnnouncerOnTheOsTest, ClientsResolveTheServerAndItsNewName) {
  const std::string name = absl::StrCat("wsc-test-", getpid());
  absl::StatusOr<std::unique_ptr<MdnsAnnouncer>> announcer =
      MdnsAnnouncer::Create(io_.get_executor(),
                            {.name = name,
                             .id = "6ba7b810-9dad-11d1-80b4-00c04fd430c8",
                             .version = "1.1.0",
                             .outputs = {"sacn"},
                             .port = 47110,
                             .api_port = 47111});
  if (absl::IsUnavailable(announcer.status())) {
    GTEST_SKIP() << "no DNS-SD service: " << announcer.status();
  }
  ASSERT_TRUE(announcer.ok()) << announcer.status();

  EXPECT_THAT(
      Resolve(name, kWscServiceType),
      Optional(AllOf(Field(&Resolved::port, 47110),
                     Field(&Resolved::txt, HasSubstr("\x0coutputs=sacn")))));
  EXPECT_THAT(Resolve(name, kApiServiceType),
              Optional(Field(&Resolved::port, 47111)));

  const std::string renamed = name + " renamed";
  (*announcer)->Rename(renamed);
  EXPECT_THAT(Resolve(renamed, kWscServiceType),
              Optional(Field(&Resolved::txt, HasSubstr("name=" + renamed))));

  // Destroyed while no thread runs the executor.
  TearDown();
  announcer->reset();
}
#endif

}  // namespace
}  // namespace wsc_server
