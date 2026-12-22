#ifndef WSC_SERVER_SRC_FEEDBACK_FEEDBACK_ROUTER_H_
#define WSC_SERVER_SRC_FEEDBACK_FEEDBACK_ROUTER_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/container/btree_map.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/packet_handler.h"
#include "libwsc_server/value.h"
#include "src/common/address_pattern.h"
#include "src/feedback/feedback.h"
#include "src/metrics/metrics.h"
#include "src/platform/deadline_timer.h"
#include "src/shaping/param_streams.h"

namespace wsc_server {

// The IP address in `text`, "a.b.c.d", "a.b.c.d:port", "v6" or "[v6]:port",
// written in the one usual way (an IPv4-mapped IPv6 address as IPv4);
// nullopt when there is none.
std::optional<std::string> HostAddress(std::string_view text);

// Which sessions get the feedback that matches.
struct FeedbackRoute {
  std::optional<std::string> source;      // "midi", "rdm", ...; nullopt: any
  std::optional<AddressPattern> address;  // nullopt: any, also none
  std::vector<std::string> sessions;      // HostAddress() of the clients
};

// What the router holds at most (/limits); more is dropped.
struct FeedbackLimits {
  // Per session: events that wait, and parameters that are remembered.
  Live<size_t> events = 1024;
  Live<size_t> params = 4096;
  Live<int> queued = 4096;  // messages published and not delivered yet
};

// Delivers feedback to the sessions (F-41, F-44, DATAPATH.org): the first
// route that matches a message says which sessions get it; without one, all
// do. Each session has its own streams of latest values and its own queue of
// events, which wait while its client does not keep up. Runs on its own
// strand. Thread-safe; must outlive the io_context's run, destroy it only
// after the io_context has stopped.
class FeedbackRouter {
 public:
  static constexpr absl::Duration kMinSendInterval = absl::Milliseconds(10);

  // Counts into `metrics` under /feedback.
  FeedbackRouter(const asio::any_io_executor& executor, const Clock& clock,
                 std::vector<FeedbackRoute> routes, FeedbackLimits limits,
                 Metrics& metrics);

  void Publish(Feedback feedback);

  // Adds a session; `peer` is its client's address. Returns the id to
  // Disconnect() it with.
  uint64_t Connect(std::weak_ptr<FeedbackSink> session, std::string_view peer);
  void Disconnect(uint64_t id);

 private:
  using Text = std::shared_ptr<const std::string>;
  struct Client {
    std::weak_ptr<FeedbackSink> session;
    std::string host;
    ParamStreams<std::string, Text> params;
    std::deque<Text> events;
  };

  // On the strand.
  void Deliver(const Feedback& feedback);
  void Tick();
  absl::Time Tick(Client& client, absl::Time now);

  asio::strand<asio::any_io_executor> strand_;
  DeadlineTimer timer_;
  const Clock& clock_;
  const std::vector<FeedbackRoute> routes_;
  const FeedbackLimits limits_;
  const StreamCounters params_;
  Counter& received_;
  Counter& events_sent_;
  Counter& dropped_;
  std::atomic<uint64_t> last_id_ = 0;
  std::atomic<int> queued_ = 0;
  bool tick_posted_ = false;  // on the strand
  absl::btree_map<uint64_t, std::unique_ptr<Client>> clients_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_FEEDBACK_FEEDBACK_ROUTER_H_
