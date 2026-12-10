#ifndef WSC_SERVER_SRC_PLATFORM_DEADLINE_TIMER_H_
#define WSC_SERVER_SRC_PLATFORM_DEADLINE_TIMER_H_

#include <algorithm>
#include <utility>

#include "absl/functional/any_invocable.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"

namespace wsc_server {

// Wakes its owner once at an absl::Time deadline, on the owner's strand. The
// owners compute deadlines as policy code does (an injected Clock); arming
// again for the deadline already armed costs nothing. Not thread-safe: used
// on that strand only.
class DeadlineTimer {
 public:
  DeadlineTimer(const asio::strand<asio::any_io_executor>& strand,
                absl::AnyInvocable<void()> on_due)
      : timer_(strand), on_due_(std::move(on_due)) {}

  // Calls on_due at `deadline` (seen from `now`); InfiniteFuture disarms.
  void ArmFor(absl::Time deadline, absl::Time now) {
    if (deadline == armed_for_) return;
    armed_for_ = deadline;
    if (deadline == absl::InfiniteFuture()) {
      timer_.cancel();
      return;
    }
    timer_.expires_after(absl::ToChronoNanoseconds(
        std::max(deadline - now, absl::ZeroDuration())));
    timer_.async_wait([this](const asio::error_code& ec) {
      if (ec) return;  // cancelled or re-armed
      armed_for_ = absl::InfiniteFuture();
      on_due_();
    });
  }

 private:
  asio::steady_timer timer_;
  absl::AnyInvocable<void()> on_due_;
  absl::Time armed_for_ = absl::InfiniteFuture();
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_DEADLINE_TIMER_H_
