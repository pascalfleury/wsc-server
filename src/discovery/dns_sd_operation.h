#ifndef WSC_SERVER_SRC_DISCOVERY_DNS_SD_OPERATION_H_
#define WSC_SERVER_SRC_DISCOVERY_DNS_SD_OPERATION_H_

#include <dns_sd.h>

#include <memory>

#include "absl/functional/any_invocable.h"
#include "libwsc_server/asio.h"

namespace wsc_server {

// A running dns_sd.h operation (a registration, browse or resolve): its
// replies reach the operation's callback on the executor, which runs one
// thread or is a strand. Deleted on it, or once it has stopped, but not from
// inside the operation's own callback.
class DnsSdOperation {
 public:
  // Owns `ref`. `on_stopped` runs when the OS service stops answering.
  DnsSdOperation(const asio::any_io_executor& executor, DNSServiceRef ref,
                 absl::AnyInvocable<void(DNSServiceErrorType)> on_stopped);
  ~DnsSdOperation();
  DnsSdOperation(const DnsSdOperation&) = delete;
  DnsSdOperation& operator=(const DnsSdOperation&) = delete;

 private:
  void Wait();

  DNSServiceRef ref_;
  asio::posix::stream_descriptor socket_;  // `ref_`'s, which closes it
  absl::AnyInvocable<void(DNSServiceErrorType)> on_stopped_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);  // see Wait()
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_DISCOVERY_DNS_SD_OPERATION_H_
