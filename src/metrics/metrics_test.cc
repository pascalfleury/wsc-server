#include "src/metrics/metrics.h"

#include <thread>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::FieldsAre;

TEST(MetricsTest, CountsSinceTheStartAndSinceTheLastRestart) {
  Metrics metrics;
  Counter& sent = metrics.At({"outputs", "sacn", "sent"});
  sent.Add(5);
  metrics.Restarted();
  sent.Add(2);
  // The same path is the same counter: a new generation counts on.
  metrics.At({"outputs", "sacn", "sent"}).Add();
  metrics.At({"frame_pool", "exhausted"}).Add();  // created after the restart
  EXPECT_THAT(
      metrics.Read(),
      ElementsAre(
          FieldsAre(std::vector<std::string>{"frame_pool", "exhausted"}, 1, 1),
          FieldsAre(std::vector<std::string>{"outputs", "sacn", "sent"}, 8,
                    3)));
}

TEST(MetricsTest, StreamCountersSitUnderTheStreamsPath) {
  Metrics metrics;
  const StreamCounters counters = metrics.Stream({"s"});
  counters.repeats->Add();
  EXPECT_EQ(&metrics.At({"s", "repeats"}), counters.repeats);
  EXPECT_EQ(metrics.Read().size(), 4u);
}

TEST(MetricsTest, CountsFromManyThreads) {
  Metrics metrics;
  Counter& counter = metrics.At({"c"});
  std::vector<std::jthread> threads;
  threads.reserve(4);
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([&counter] {
      for (int i = 0; i < 10000; ++i) counter.Add();
    });
  }
  threads.clear();
  EXPECT_EQ(counter.value(), 40000u);
}

}  // namespace
}  // namespace wsc_server
