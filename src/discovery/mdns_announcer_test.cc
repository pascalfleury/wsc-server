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

#include "absl/strings/str_cat.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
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

TEST(MdnsAnnouncerTest, NumberedInstanceNamesFitOneLabel) {
  EXPECT_EQ(InstanceName("Stage Left", 1), "Stage Left");
  EXPECT_EQ(InstanceName("Stage Left", 2), "Stage Left (2)");
  EXPECT_EQ(InstanceName(std::string(70, 'a'), 12),
            std::string(58, 'a') + " (12)");
}

TEST(MdnsAnnouncerTest, TxtHoldsTheServerKeys) {
  EXPECT_THAT(
      Txt({.name = "Stage Left",
           .id = "6ba7b810-9dad-11d1-80b4-00c04fd430c8",
           .version = "1.1.0",
           .outputs = {"artnet", "dmx512", "sacn"},
           .port = 8080,
           .api_port = 8081,
           .address = ""}),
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
                              .api_port = 0,
                              .address = ""});
  EXPECT_EQ(txt[1].second, std::string(250, 'n'));  // "name=" + 250
}

TEST(MdnsAnnouncerTest, EncodesTxtWithALengthBytePerEntry) {
  const TxtEntries txt = {{"id", "x"}, {"api", "80"}};
  EXPECT_EQ(EncodeTxt(txt), std::string("\x04id=x\x06"
                                        "api=80"));
}

#ifndef _WIN32
// Whether the OS's DNS-SD service runs, asked by a browse that ends at once.
bool HasDnsSd() {
  DNSServiceRef ref = nullptr;
  if (DNSServiceBrowse(
          &ref, 0, kDNSServiceInterfaceIndexAny,
          std::string(kWscServiceType).c_str(), "local.",
          [](DNSServiceRef, DNSServiceFlags, uint32_t, DNSServiceErrorType,
             const char*, const char*, const char*, void*) {},
          nullptr) != kDNSServiceErr_NoError) {
    return false;
  }
  DNSServiceRefDeallocate(ref);
  return true;
}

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

// Resolves `name` until it answers on `port`: the announcer registers again
// on its own thread.
bool ResolvesOnPort(const std::string& name, std::string_view type,
                    uint16_t port) {
  const absl::Time deadline = absl::Now() + absl::Seconds(10);
  while (absl::Now() < deadline) {
    const std::optional<Resolved> resolved = Resolve(name, type);
    if (resolved.has_value() && resolved->port == port) return true;
  }
  return false;
}

TEST(MdnsAnnouncerOnTheOsTest, ClientsResolveTheServerAndEachUpdate) {
  if (!HasDnsSd()) GTEST_SKIP() << "no DNS-SD service";
  Announcement announcement = {.name = absl::StrCat("wsc-test-", getpid()),
                               .id = "6ba7b810-9dad-11d1-80b4-00c04fd430c8",
                               .version = "1.1.0",
                               .outputs = {"sacn"},
                               .port = 47110,
                               .api_port = 47111,
                               .address = ""};
  MdnsAnnouncer announcer(announcement);

  EXPECT_THAT(
      Resolve(announcement.name, kWscServiceType),
      Optional(AllOf(Field(&Resolved::port, 47110),
                     Field(&Resolved::txt, HasSubstr("\x0coutputs=sacn")))));
  EXPECT_TRUE(ResolvesOnPort(announcement.name, kApiServiceType, 47111));

  // A new name, new ports, and only the loopback interface.
  announcement.name += " renamed";
  announcement.port = 47112;
  announcement.api_port = 47113;
  announcement.address = "127.0.0.1";
  announcer.Update(announcement);
  EXPECT_TRUE(ResolvesOnPort(announcement.name, kWscServiceType, 47112));
  EXPECT_TRUE(ResolvesOnPort(announcement.name, kApiServiceType, 47113));
  EXPECT_THAT(
      Resolve(announcement.name, kWscServiceType),
      Optional(Field(&Resolved::txt, HasSubstr("name=" + announcement.name))));
}

#ifdef __linux__
// Avahi refuses a name another program on this host has, and the announcer
// numbers it. mDNSResponder (macOS) renames by itself, after its probing.
TEST(MdnsAnnouncerOnTheOsTest, ASecondServerOfTheSameNameGetsANumber) {
  if (!HasDnsSd()) GTEST_SKIP() << "no DNS-SD service";
  const Announcement first = {.name = absl::StrCat("wsc-twin-", getpid()),
                              .id = "6ba7b810-9dad-11d1-80b4-00c04fd430c8",
                              .version = "1.1.0",
                              .outputs = {},
                              .port = 47120,
                              .api_port = 47121,
                              .address = ""};
  const MdnsAnnouncer one(first);
  ASSERT_TRUE(ResolvesOnPort(first.name, kWscServiceType, 47120));
  Announcement second = first;
  second.port = 47122;
  second.api_port = 47123;
  const MdnsAnnouncer two(second);

  EXPECT_TRUE(ResolvesOnPort(first.name + " (2)", kWscServiceType, 47122));
  EXPECT_TRUE(ResolvesOnPort(first.name + " (2)", kApiServiceType, 47123));
}
#endif  // __linux__
#endif

}  // namespace
}  // namespace wsc_server
