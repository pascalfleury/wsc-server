#ifndef WSC_SERVER_SRC_PLATFORM_CALL_OR_STOP_H_
#define WSC_SERVER_SRC_PLATFORM_CALL_OR_STOP_H_

#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace wsc_server {

// The result of `call`, which may block for seconds and cannot be cancelled,
// as a name lookup; nullopt when `stop` comes first. The call then runs on by
// itself, so it must own all that it uses.
template <typename Call>
auto CallOrStop(const std::stop_token& stop,
                Call call) -> std::optional<decltype(call())> {
  struct State {
    std::mutex mutex;
    std::condition_variable_any done;
    std::optional<decltype(call())> result;
  };
  const auto state = std::make_shared<State>();
  std::thread([state, call = std::move(call)]() mutable {
    auto result = call();
    const std::scoped_lock lock(state->mutex);
    state->result = std::move(result);
    state->done.notify_one();
  }).detach();
  std::unique_lock lock(state->mutex);
  state->done.wait(lock, stop, [&state] { return state->result.has_value(); });
  return std::move(state->result);
}

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_CALL_OR_STOP_H_
