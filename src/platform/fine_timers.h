#ifndef WSC_SERVER_SRC_PLATFORM_FINE_TIMERS_H_
#define WSC_SERVER_SRC_PLATFORM_FINE_TIMERS_H_

namespace wsc_server {

// While one exists, this process's timers and sleeps are exact to about 1 ms.
// Windows rounds them up to its 15.6 ms tick otherwise, so that 44 Hz (every
// 22.7 ms) becomes 32 Hz; the other systems always are that exact.
class FineTimers {
 public:
  FineTimers();
  // NOLINTNEXTLINE(performance-trivially-destructible): not so on Windows
  ~FineTimers();
  FineTimers(const FineTimers&) = delete;
  FineTimers& operator=(const FineTimers&) = delete;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_FINE_TIMERS_H_
