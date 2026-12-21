#include "src/discovery/dns_sd_operation.h"

#include <dns_sd.h>
#include <poll.h>
#ifdef __linux__
#include <avahi-common/malloc.h>
#endif

#include <cstddef>
#include <cstdlib>
#include <memory>
#include <system_error>
#include <utility>

#include "absl/functional/any_invocable.h"
#include "libwsc_server/asio.h"

namespace wsc_server {
namespace {

// Avahi's library warns on stderr at each start unless this is set. Set
// while static objects are built, before any thread reads the environment.
[[maybe_unused]] const bool kAvahiQuiet =
    setenv("AVAHI_COMPAT_NOWARN", "1", 0) == 0;

#ifdef __linux__
// Avahi's library calls a callback that DNSServiceResolve left unset when the
// daemon stops during a resolve, and so crashes the server (libdns_sd 0.8). It
// skips one that is null, so its memory starts as zeros.
// shortcut: needed up to Avahi 0.8; remove this and avahi_memory_test.cc once
// the oldest supported Linux has Avahi 0.9 (Avahi commit dffd549).
void* ZeroedMalloc(size_t size) { return std::calloc(1, size); }
constexpr AvahiAllocator kZeroedMemory = {.malloc = &ZeroedMalloc,
                                          .free = &std::free,
                                          .realloc = &std::realloc,
                                          .calloc = &std::calloc};
[[maybe_unused]] const bool kAvahiZeroed =
    (avahi_set_allocator(&kZeroedMemory), true);
#endif

}  // namespace

DnsSdOperation::DnsSdOperation(
    const asio::any_io_executor& executor, DNSServiceRef ref,
    absl::AnyInvocable<void(DNSServiceErrorType)> on_stopped)
    : ref_(ref),
      socket_(executor, DNSServiceRefSockFD(ref)),
      on_stopped_(std::move(on_stopped)) {
  Wait();
}

DnsSdOperation::~DnsSdOperation() {
  (void)socket_.release();
  DNSServiceRefDeallocate(ref_);
}

void DnsSdOperation::Wait() {
  socket_.async_wait(
      asio::posix::stream_descriptor::wait_read,
      [this, token = std::weak_ptr<int>(alive_)](const std::error_code& error) {
        // The operation may have ended after the reply was queued; it ends
        // only on this thread, so it lives on once checked here.
        if (error || token.expired()) return;
        // Readiness may be spurious (select(2), BUGS), and Avahi's
        // DNSServiceProcessResult then blocks in its read while holding the
        // lock its own thread needs: a deadlock. Wait again instead.
        pollfd ready = {
            .fd = DNSServiceRefSockFD(ref_), .events = POLLIN, .revents = 0};
        if (poll(&ready, 1, 0) != 1) {
          Wait();
          return;
        }
        const DNSServiceErrorType result = DNSServiceProcessResult(ref_);
        if (result != kDNSServiceErr_NoError) {
          on_stopped_(result);
          return;
        }
        Wait();
      });
}

}  // namespace wsc_server
