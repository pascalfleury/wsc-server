#ifndef WSC_SERVER_SRC_SHAPING_COMMAND_QUEUE_H_
#define WSC_SERVER_SRC_SHAPING_COMMAND_QUEUE_H_

#include <algorithm>
#include <cstddef>
#include <deque>
#include <limits>
#include <utility>

#include "absl/container/btree_map.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc_server/value.h"

namespace wsc_server {

// The commands of an event output (DATAPATH.org, kFifo): each destination
// gets its own in order, no faster than the maximum rate. None is dropped or
// merged. Not thread-safe: lives on its adapter's strand.
template <class Destination, class Command>
class CommandQueue {
 public:
  // Per destination: 4 s at 250 a second.
  static constexpr size_t kMaxWaiting = 1024;

  // A zero interval is no limit.
  explicit CommandQueue(
      Live<absl::Duration> min_send_interval,
      Live<size_t> max_destinations = std::numeric_limits<size_t>::max())
      : min_send_interval_(min_send_interval),
        max_destinations_(max_destinations) {}

  // CONFIG_ERROR when too many wait already.
  absl::Status Push(const Destination& to, Command command) {
    if (!lines_.contains(to) && lines_.size() >= max_destinations_.Get()) {
      return wsc::Error(wsc::ErrorCode::kConfigError,
                        "commands wait for too many destinations");
    }
    Line& line = lines_[to];
    if (line.waiting.size() >= kMaxWaiting) {
      return wsc::Error(wsc::ErrorCode::kConfigError,
                        absl::StrCat("already ", kMaxWaiting,
                                     " commands wait for this destination"));
    }
    line.waiting.push_back(std::move(command));
    return absl::OkStatus();
  }

  // Calls send(to, command) for each command that is due, unless ready_at(to),
  // when its destination takes more, is later. Returns when to call again.
  absl::Time Poll(absl::Time now, auto ready_at, auto send) {
    const absl::Duration interval = min_send_interval_.Get();
    absl::Time next = absl::InfiniteFuture();
    for (auto& [to, line] : lines_) {
      while (!line.waiting.empty()) {
        const absl::Time due =
            std::max<absl::Time>(line.last_sent + interval, ready_at(to));
        if (due > now) {
          next = std::min(next, due);
          break;
        }
        line.last_sent = now;
        send(to, line.waiting.front());
        line.waiting.pop_front();
      }
    }
    absl::erase_if(lines_, [&](const auto& entry) {
      return entry.second.waiting.empty() &&
             entry.second.last_sent + interval <= now;
    });
    return next;
  }

 private:
  struct Line {
    std::deque<Command> waiting;
    absl::Time last_sent = absl::InfinitePast();
  };

  const Live<absl::Duration> min_send_interval_;
  const Live<size_t> max_destinations_;
  absl::btree_map<Destination, Line> lines_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_COMMAND_QUEUE_H_
