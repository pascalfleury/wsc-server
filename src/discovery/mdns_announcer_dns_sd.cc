// MdnsRegistration on dns_sd.h: mDNSResponder on macOS, Avahi's
// compatibility library on Linux (D-10).
#include <arpa/inet.h>
#include <dns_sd.h>
#include <poll.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/asio.h"
#include "src/discovery/mdns_announcer.h"
#include "src/platform/net_interfaces.h"

namespace wsc_server {
namespace {

// Avahi's library warns on stderr at each start unless this is set. Set
// while static objects are built, before any thread reads the environment.
[[maybe_unused]] const bool kAvahiQuiet =
    setenv("AVAHI_COMPAT_NOWARN", "1", 0) == 0;

void DNSSD_API OnRegistered(DNSServiceRef /*ref*/, DNSServiceFlags /*flags*/,
                            DNSServiceErrorType error, const char* name,
                            const char* type, const char* domain,
                            void* /*context*/) {
  if (error != kDNSServiceErr_NoError) {
    LOG(WARNING) << "DNS-SD registration of " << type << " failed: error "
                 << error;
    return;
  }
  LOG(INFO) << "Announced \"" << name << "\" as " << type << domain;
}

// How many names RegisterMdns() tries: "name", "name (2)", ...
constexpr int kMaxNumber = 20;

}  // namespace

struct MdnsRegistration {
  struct Service {
    DNSServiceRef ref = nullptr;
    std::unique_ptr<asio::posix::stream_descriptor> socket;
  };

  MdnsRegistration() = default;
  ~MdnsRegistration() {
    for (Service& service : services) {
      if (service.ref == nullptr) continue;
      // The registration owns the socket and closes it.
      if (service.socket != nullptr) (void)service.socket->release();
      service.socket.reset();
      DNSServiceRefDeallocate(service.ref);
    }
  }
  MdnsRegistration(const MdnsRegistration&) = delete;
  MdnsRegistration& operator=(const MdnsRegistration&) = delete;

  // Hands the service's replies to OnRegistered.
  void Wait(Service& service) {
    service.socket->async_wait(
        asio::posix::stream_descriptor::wait_read,
        [this, &service,
         token = std::weak_ptr<int>(alive)](const std::error_code& error) {
          // The registration may have ended after the reply was queued; it
          // ends only on this thread, so it lives on once checked here.
          if (error || token.expired()) return;
          // Readiness may be spurious (select(2), BUGS), and Avahi's
          // DNSServiceProcessResult then blocks in its read while holding
          // the lock its own thread needs: a deadlock. Wait again instead.
          pollfd ready = {.fd = DNSServiceRefSockFD(service.ref),
                          .events = POLLIN,
                          .revents = 0};
          if (poll(&ready, 1, 0) != 1) {
            Wait(service);
            return;
          }
          const DNSServiceErrorType result =
              DNSServiceProcessResult(service.ref);
          if (result != kDNSServiceErr_NoError) {
            LOG(WARNING) << "DNS-SD stopped answering: error " << result;
            return;
          }
          Wait(service);
        });
  }

  std::array<Service, 2> services;
  std::shared_ptr<int> alive = std::make_shared<int>(0);  // see Wait()
};

void MdnsRegistrationDeleter::operator()(MdnsRegistration* registration) const {
  delete registration;  // NOLINT(cppcoreguidelines-owning-memory)
}

absl::StatusOr<MdnsRegistrationPtr> RegisterMdns(
    const asio::any_io_executor& executor, const Announcement& announcement) {
  uint32_t interface = kDNSServiceInterfaceIndexAny;
  if (!announcement.address.empty()) {
    const absl::StatusOr<uint32_t> index =
        InterfaceIndexOf(announcement.address);
    if (!index.ok()) return index.status();
    if (*index != 0) interface = *index;
  }
  const std::string txt = EncodeTxt(Txt(announcement));
  const std::array<std::pair<std::string_view, uint16_t>, 2> types = {
      {{kWscServiceType, announcement.port},
       {kApiServiceType, announcement.api_port}}};
  // Avahi refuses a name another program on this host has, where
  // mDNSResponder renames: try the names a responder would pick.
  MdnsRegistrationPtr registration;
  DNSServiceErrorType error = kDNSServiceErr_NameConflict;
  for (int number = 1;
       number <= kMaxNumber && error == kDNSServiceErr_NameConflict; ++number) {
    const std::string name = InstanceName(announcement.name, number);
    registration.reset(new MdnsRegistration);
    for (size_t i = 0; i < types.size(); ++i) {
      const std::string type(types[i].first);
      MdnsRegistration::Service& service = registration->services[i];
      error = DNSServiceRegister(
          &service.ref, 0, interface, name.c_str(), type.c_str(), nullptr,
          nullptr, htons(types[i].second), static_cast<uint16_t>(txt.size()),
          txt.data(), &OnRegistered, nullptr);
      if (error != kDNSServiceErr_NoError) {
        service.ref = nullptr;
        break;
      }
      service.socket = std::make_unique<asio::posix::stream_descriptor>(
          executor, DNSServiceRefSockFD(service.ref));
    }
  }
  if (error != kDNSServiceErr_NoError) {
    return absl::UnavailableError(absl::StrCat(
        "DNS-SD does not register \"", announcement.name, "\": error ", error));
  }
  for (MdnsRegistration::Service& service : registration->services) {
    registration->Wait(service);
  }
  return registration;
}

}  // namespace wsc_server
