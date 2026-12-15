// MdnsRegistration on dns_sd.h: mDNSResponder on macOS, Avahi's
// compatibility library on Linux (D-10).
#include <arpa/inet.h>
#include <dns_sd.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/asio.h"
#include "src/discovery/dns_sd_operation.h"
#include "src/discovery/mdns_announcer.h"
#include "src/platform/net_interfaces.h"

namespace wsc_server {

struct MdnsRegistration {
  std::function<void(absl::Status)> on_failed;
  std::vector<std::unique_ptr<DnsSdOperation>> services;
};

namespace {

void DNSSD_API OnRegistered(DNSServiceRef /*ref*/, DNSServiceFlags /*flags*/,
                            DNSServiceErrorType error, const char* name,
                            const char* type, const char* domain,
                            void* context) {
  if (error != kDNSServiceErr_NoError) {
    static_cast<MdnsRegistration*>(context)->on_failed(absl::UnavailableError(
        absl::StrCat("DNS-SD registration failed: error ", error)));
    return;
  }
  LOG(INFO) << "Announced \"" << name << "\" as " << type << domain;
}

// How many names RegisterMdns() tries: "name", "name (2)", ...
constexpr int kMaxNumber = 20;

}  // namespace

void MdnsRegistrationDeleter::operator()(MdnsRegistration* registration) const {
  delete registration;  // NOLINT(cppcoreguidelines-owning-memory)
}

absl::StatusOr<MdnsRegistrationPtr> RegisterMdns(
    const asio::any_io_executor& executor, const Announcement& announcement,
    const std::function<void(absl::Status)>& on_failed) {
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
    registration.reset(
        new MdnsRegistration{.on_failed = on_failed, .services = {}});
    for (const auto& [type, port] : types) {
      DNSServiceRef ref = nullptr;
      error = DNSServiceRegister(&ref, 0, interface, name.c_str(),
                                 std::string(type).c_str(), nullptr, nullptr,
                                 htons(port), static_cast<uint16_t>(txt.size()),
                                 txt.data(), &OnRegistered, registration.get());
      if (error != kDNSServiceErr_NoError) break;
      registration->services.push_back(std::make_unique<DnsSdOperation>(
          executor, ref,
          [registration = registration.get()](DNSServiceErrorType stopped) {
            registration->on_failed(absl::UnavailableError(
                absl::StrCat("DNS-SD stopped answering: error ", stopped)));
          }));
    }
  }
  if (error != kDNSServiceErr_NoError) {
    return absl::UnavailableError(absl::StrCat(
        "DNS-SD does not register \"", announcement.name, "\": error ", error));
  }
  return registration;
}

}  // namespace wsc_server
