// MdnsAnnouncer on dns_sd.h: mDNSResponder on macOS, Avahi's compatibility
// library on Linux (D-10).
#include <arpa/inet.h>
#include <dns_sd.h>
#include <poll.h>

#include <array>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/asio.h"
#include "src/discovery/mdns_announcer.h"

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

}  // namespace

// The registrations live on the strand: the descriptors' handlers and
// Rename() never run at once.
struct MdnsAnnouncer::State {
  struct Service {
    std::string_view type;
    uint16_t port = 0;
    DNSServiceRef ref = nullptr;
    std::unique_ptr<asio::posix::stream_descriptor> socket;
  };

  State(const asio::any_io_executor& executor, Announcement announcement)
      : strand(asio::make_strand(executor)),
        announcement(std::move(announcement)),
        services{{{.type = kWscServiceType,
                   .port = this->announcement.port,
                   .ref = nullptr,
                   .socket = nullptr},
                  {.type = kApiServiceType,
                   .port = this->announcement.api_port,
                   .ref = nullptr,
                   .socket = nullptr}}} {}
  ~State() { Unregister(); }
  State(const State&) = delete;
  State& operator=(const State&) = delete;

  absl::Status Register() {
    const std::string name = InstanceName(announcement.name);
    const std::string txt = EncodeTxt(Txt(announcement));
    for (Service& service : services) {
      const std::string type(service.type);
      const DNSServiceErrorType error = DNSServiceRegister(
          &service.ref, 0, kDNSServiceInterfaceIndexAny, name.c_str(),
          type.c_str(), nullptr, nullptr, htons(service.port),
          static_cast<uint16_t>(txt.size()), txt.data(), &OnRegistered,
          nullptr);
      if (error != kDNSServiceErr_NoError) {
        service.ref = nullptr;
        Unregister();
        return absl::UnavailableError(
            absl::StrCat("DNS-SD does not register ", type, ": error ", error));
      }
      service.socket = std::make_unique<asio::posix::stream_descriptor>(
          strand, DNSServiceRefSockFD(service.ref));
      Wait(service);
    }
    return absl::OkStatus();
  }

  // Hands the service's replies to the registration callback.
  void Wait(Service& service) {
    service.socket->async_wait(
        asio::posix::stream_descriptor::wait_read,
        [this, &service, ref = service.ref](const std::error_code& error) {
          // A reply queued before Rename() replaced the registration
          // belongs to the old one.
          if (error || service.ref != ref) return;
          // Readiness may be spurious (select(2), BUGS), and Avahi's
          // DNSServiceProcessResult then blocks in its read while holding
          // the lock its own thread needs: a deadlock. Wait again instead.
          pollfd ready = {
              .fd = DNSServiceRefSockFD(ref), .events = POLLIN, .revents = 0};
          if (poll(&ready, 1, 0) != 1) {
            Wait(service);
            return;
          }
          const DNSServiceErrorType result = DNSServiceProcessResult(ref);
          if (result != kDNSServiceErr_NoError) {
            LOG(WARNING) << "DNS-SD stopped answering for " << service.type
                         << ": error " << result;
            return;
          }
          Wait(service);
        });
  }

  void Unregister() {
    for (Service& service : services) {
      if (service.ref == nullptr) continue;
      // The registration owns the socket and closes it.
      if (service.socket != nullptr) (void)service.socket->release();
      service.socket.reset();
      DNSServiceRefDeallocate(service.ref);
      service.ref = nullptr;
    }
  }

  asio::strand<asio::any_io_executor> strand;
  Announcement announcement;
  std::array<Service, 2> services;
};

absl::StatusOr<std::unique_ptr<MdnsAnnouncer>> MdnsAnnouncer::Create(
    const asio::any_io_executor& executor, Announcement announcement) {
  auto state = std::make_unique<State>(executor, std::move(announcement));
  if (absl::Status registered = state->Register(); !registered.ok()) {
    return registered;
  }
  return std::unique_ptr<MdnsAnnouncer>(new MdnsAnnouncer(std::move(state)));
}

MdnsAnnouncer::MdnsAnnouncer(std::unique_ptr<State> state)
    : state_(std::move(state)) {}

MdnsAnnouncer::~MdnsAnnouncer() = default;

void MdnsAnnouncer::Rename(std::string name) {
  asio::post(state_->strand, [state = state_.get(), name = std::move(name)] {
    if (name == state->announcement.name) return;
    state->Unregister();
    state->announcement.name = name;
    if (absl::Status registered = state->Register(); !registered.ok()) {
      LOG(WARNING) << "Not announced as \"" << name << "\": " << registered;
    }
  });
}

}  // namespace wsc_server
