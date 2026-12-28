#include "src/discovery/mdns_browser.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc_server/asio.h"
#include "src/discovery/mdns_announcer.h"
#include "testing/fake_value.h"

namespace wsc_server {
namespace {

using ::testing::Contains;
using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::Pair;

MdnsService Osc(const std::string& name, uint16_t port) {
  return {.key = {.type = "_osc._udp", .name = name},
          .host = "desk.local",
          .port = port,
          .txt = {}};
}

TEST(MdnsServiceTableTest, ListsAServiceOnSeveralInterfacesOnce) {
  MdnsServiceTable table(16);
  EXPECT_TRUE(table.Add(2, Osc("desk", 8000)));
  EXPECT_FALSE(table.Add(3, Osc("desk", 8000)));
  EXPECT_THAT(table.Services(), ElementsAre(Osc("desk", 8000)));

  // It stays until the last interface loses it.
  EXPECT_FALSE(table.Remove(2, Osc("desk", 8000).key));
  EXPECT_THAT(table.Services(), ElementsAre(Osc("desk", 8000)));
  EXPECT_TRUE(table.Remove(3, Osc("desk", 8000).key));
  EXPECT_THAT(table.Services(), IsEmpty());
}

TEST(MdnsServiceTableTest, LeavesOutServicesPastItsLimit) {
  MdnsServiceTable table(2);
  EXPECT_TRUE(table.Add(2, Osc("a", 8000)));
  EXPECT_TRUE(table.Add(2, Osc("b", 8000)));
  EXPECT_FALSE(table.Add(2, Osc("c", 8000)));
  EXPECT_THAT(table.Services(), ElementsAre(Osc("a", 8000), Osc("b", 8000)));
}

// The OS reports a service once, not again when there is room for it.
TEST(MdnsServiceTableTest, TakesAServiceThatWasLeftOutWhenAnotherGoes) {
  MdnsServiceTable table(2);
  table.Add(2, Osc("a", 8000));
  table.Add(2, Osc("b", 8000));
  EXPECT_FALSE(table.Add(2, Osc("c", 8000)));
  EXPECT_FALSE(table.Add(2, Osc("d", 8000)));
  EXPECT_FALSE(table.Remove(2, Osc("c", 8000).key));  // it went while it waited
  EXPECT_TRUE(table.Remove(2, Osc("a", 8000).key));
  EXPECT_THAT(table.Services(), ElementsAre(Osc("b", 8000), Osc("d", 8000)));
  EXPECT_TRUE(table.Remove(2, Osc("d", 8000).key));
  EXPECT_THAT(table.Services(), ElementsAre(Osc("b", 8000)));
}

TEST(MdnsServiceTableTest, TakesServicesThatWereLeftOutWhenTheLimitIsRaised) {
  FakeValue<size_t> limit(1);
  MdnsServiceTable table(limit);
  table.Add(2, Osc("a", 8000));
  EXPECT_FALSE(table.Add(2, Osc("b", 8000)));
  limit.value = 3;
  EXPECT_TRUE(table.Add(2, Osc("a", 8000)));
  EXPECT_THAT(table.Services(), ElementsAre(Osc("a", 8000), Osc("b", 8000)));
}

TEST(MdnsServiceTableTest, ReportsOnlyChanges) {
  MdnsServiceTable table(16);
  EXPECT_TRUE(table.Add(2, Osc("desk", 8000)));
  EXPECT_FALSE(table.Add(2, Osc("desk", 8000)));
  EXPECT_TRUE(table.Add(2, Osc("desk", 9000)));
  EXPECT_THAT(table.Services(), ElementsAre(Osc("desk", 9000)));
  EXPECT_FALSE(table.Remove(2, Osc("other", 8000).key));
  EXPECT_FALSE(table.Remove(3, Osc("desk", 8000).key));
}

TEST(MdnsServiceTableTest, KeepsServicesOfOneNameAndTwoTypesApart) {
  MdnsServiceTable table(16);
  MdnsService query = Osc("desk", 8080);
  query.key.type = "_oscjson._tcp";
  table.Add(2, Osc("desk", 8000));
  table.Add(2, query);
  EXPECT_THAT(table.Services(), ElementsAre(Osc("desk", 8000), query));
}

// The services a browser last reported.
class Found {
 public:
  void Set(const std::vector<MdnsService>& services) {
    const absl::MutexLock lock(mutex_);
    services_ = services;
  }

  // Waits up to 15 s until `expected` holds for the service `name`, null
  // when it is not listed.
  bool Wait(const std::string& name,
            const std::function<bool(const MdnsService*)>& expected) {
    const auto holds = [&]() ABSL_SHARED_LOCKS_REQUIRED(mutex_) {
      for (const MdnsService& service : services_) {
        if (service.key.name == name) return expected(&service);
      }
      return expected(nullptr);
    };
    const absl::MutexLock lock(mutex_);
    return mutex_.AwaitWithTimeout(absl::Condition(&holds), absl::Seconds(15));
  }

 private:
  absl::Mutex mutex_;
  std::vector<MdnsService> services_ ABSL_GUARDED_BY(mutex_);
};

// Whether the OS's DNS-SD service runs, asked by a browse that ends at once.
bool HasDnsSd() {
  asio::io_context io;
  const std::vector<std::string> types = {std::string(kWscServiceType)};
  return BrowseMdns(io.get_executor(), types,
                    {.added = [](uint32_t, const MdnsService&) {},
                     .removed = [](uint32_t, const MdnsServiceKey&) {},
                     .failed = [](const absl::Status&) {}})
      .ok();
}

TEST(MdnsBrowserOnTheOsTest, FollowsAServerFromAnnouncementToGoodbye) {
  if (!HasDnsSd()) GTEST_SKIP() << "no DNS-SD service";
  // A name of its own per run: others on the network may run this test.
  Announcement announcement = {
      .name = absl::StrCat("wsc-browse ", absl::ToUnixMicros(absl::Now())),
      .id = "6ba7b810-9dad-11d1-80b4-00c04fd430c8",
      .version = "1.1.0",
      .outputs = {"sacn"},
      .port = 47130,
      .api_port = 47131,
      .address = ""};
  auto announcer = std::make_unique<MdnsAnnouncer>(announcement);

  Found found;
  const MdnsBrowser browser(
      {std::string(kWscServiceType)}, 64,
      [&found](const std::vector<MdnsService>& all) { found.Set(all); });
  EXPECT_TRUE(found.Wait(announcement.name, [](const MdnsService* service) {
    if (service == nullptr) return false;
    EXPECT_EQ(service->port, 47130);
    EXPECT_FALSE(service->host.empty());
    EXPECT_THAT(service->txt, Contains(Pair("outputs", "sacn")));
    return true;
  }));

  announcement.port = 47132;
  announcer->Update(announcement);
  EXPECT_TRUE(found.Wait(announcement.name, [](const MdnsService* service) {
    return service != nullptr && service->port == 47132;
  }));

  announcer.reset();
  EXPECT_TRUE(found.Wait(announcement.name, [](const MdnsService* service) {
    return service == nullptr;
  }));
}

// Past `max_resolves` running resolves (Avahi needs a D-Bus connection for
// each), an instance is resolved once: it is still found, and still goes.
TEST(MdnsBrowserOnTheOsTest, ResolvesOncePastTheLimit) {
  if (!HasDnsSd()) GTEST_SKIP() << "no DNS-SD service";
  const Announcement announcement = {
      .name = absl::StrCat("wsc-once ", absl::ToUnixMicros(absl::Now())),
      .id = "6ba7b810-9dad-11d1-80b4-00c04fd430c9",
      .version = "1.1.0",
      .outputs = {"sacn"},
      .port = 47133,
      .api_port = 47134,
      .address = ""};
  auto announcer = std::make_unique<MdnsAnnouncer>(announcement);

  Found found;
  MdnsServiceTable table(16);
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const std::vector<std::string> types = {std::string(kWscServiceType)};
  absl::StatusOr<MdnsBrowsePtr> browse = BrowseMdns(
      io.get_executor(), types,
      {.added =
           [&](uint32_t interface_index, MdnsService service) {
             if (table.Add(interface_index, std::move(service))) {
               found.Set(table.Services());
             }
           },
       .removed =
           [&](uint32_t interface_index, const MdnsServiceKey& key) {
             if (table.Remove(interface_index, key)) {
               found.Set(table.Services());
             }
           },
       .failed = [](const absl::Status& status) { ADD_FAILURE() << status; }},
      /*max_resolves=*/0);
  ASSERT_TRUE(browse.ok()) << browse.status();
  std::thread runner([&io] { io.run(); });

  EXPECT_TRUE(found.Wait(announcement.name, [](const MdnsService* service) {
    return service != nullptr && service->port == 47133;
  }));
  announcer.reset();
  EXPECT_TRUE(found.Wait(announcement.name, [](const MdnsService* service) {
    return service == nullptr;
  }));
  asio::post(io, [&browse] { browse->reset(); });  // on its thread
  work.reset();
  runner.join();
}

}  // namespace
}  // namespace wsc_server
