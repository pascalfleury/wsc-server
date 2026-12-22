#include "src/platform/fine_timers.h"

#ifdef _WIN32
// clang-format off: timeapi.h needs windows.h first.
#include <windows.h>
#include <timeapi.h>
// clang-format on
#endif

namespace wsc_server {

#ifdef _WIN32
FineTimers::FineTimers() { timeBeginPeriod(1); }
FineTimers::~FineTimers() { timeEndPeriod(1); }
#else
FineTimers::FineTimers() = default;
FineTimers::~FineTimers() = default;
#endif

}  // namespace wsc_server
