// MdnsRegistration on the DNS-SD API of Windows 10 and later (windns.h,
// D-10).
#include "src/discovery/mdns_announcer.h"

// clang-format off
#include <windows.h>
#include <windns.h>
// clang-format on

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
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"
#include "src/platform/net_interfaces.h"

namespace wsc_server {
namespace {

// How long deregistration may take before the request is left to the OS.
constexpr absl::Duration kDeregisterWait = absl::Seconds(2);

std::wstring Wide(std::string_view utf8) {
  if (utf8.empty()) return {};
  const int size = MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  std::wstring wide(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                      wide.data(), size);
  return wide;
}

// A DNS label in a name: . and \ escaped.
std::string EscapeLabel(std::string_view label) {
  std::string escaped;
  for (const char c : label) {
    if (c == '.' || c == '\\') escaped += '\\';
    escaped += c;
  }
  return escaped;
}

std::wstring LocalHostName() {
  std::array<wchar_t, 256> host{};
  auto size = static_cast<DWORD>(host.size());
  if (GetComputerNameExW(ComputerNameDnsHostname, host.data(), &size) == 0) {
    return L"wsc-server.local";
  }
  return std::wstring(host.data(), size) + L".local";
}

// One service type's registration. The OS calls back on its own threads,
// once when the registration completes and once when the deregistration
// does.
struct Service {
  DNS_SERVICE_REGISTER_REQUEST request{};
  PDNS_SERVICE_INSTANCE instance = nullptr;
  std::string type;
  absl::Mutex mutex;
  int callbacks ABSL_GUARDED_BY(mutex) = 0;
};

VOID WINAPI OnRegistered(DWORD status, PVOID context,
                         PDNS_SERVICE_INSTANCE instance) {
  auto* service = static_cast<Service*>(context);
  if (instance != nullptr) DnsServiceFreeInstance(instance);
  if (status != ERROR_SUCCESS) {
    LOG(WARNING) << "DNS-SD registration of " << service->type
                 << " failed: error " << status;
  }
  const absl::MutexLock lock(service->mutex);
  ++service->callbacks;
}

// Ends `service`'s registration and frees it, unless the OS does not answer
// in time: then it stays allocated, as the OS may still call back with it.
void Deregister(std::unique_ptr<Service> service) {
  const DWORD status = DnsServiceDeRegister(&service->request, nullptr);
  bool done = status != DNS_REQUEST_PENDING;
  if (!done) {
    const absl::MutexLock lock(service->mutex);
    done = service->mutex.AwaitWithTimeout(
        absl::Condition(
            +[](Service* s) ABSL_EXCLUSIVE_LOCKS_REQUIRED(s->mutex) {
              return s->callbacks >= 2;
            },
            service.get()),
        kDeregisterWait);
  }
  if (!done) {
    LOG(WARNING) << "DNS-SD did not end the registration of " << service->type;
    (void)service.release();
    return;
  }
  DnsServiceFreeInstance(service->instance);
}

}  // namespace

struct MdnsRegistration {
  MdnsRegistration() = default;
  ~MdnsRegistration() {
    for (std::unique_ptr<Service>& service : services) {
      if (service != nullptr) Deregister(std::move(service));
    }
  }
  MdnsRegistration(const MdnsRegistration&) = delete;
  MdnsRegistration& operator=(const MdnsRegistration&) = delete;

  std::array<std::unique_ptr<Service>, 2> services;
};

void MdnsRegistrationDeleter::operator()(MdnsRegistration* registration) const {
  delete registration;  // NOLINT(cppcoreguidelines-owning-memory)
}

absl::StatusOr<MdnsRegistrationPtr> RegisterMdns(
    const asio::any_io_executor& /*executor*/, const Announcement& announcement,
    std::function<void(absl::Status)> /*on_failed*/) {
  ULONG interface = 0;  // all
  if (!announcement.address.empty()) {
    const absl::StatusOr<uint32_t> index =
        InterfaceIndexOf(announcement.address);
    if (!index.ok()) return index.status();
    interface = *index;
  }
  const std::string name = EscapeLabel(InstanceName(announcement.name));
  std::vector<std::wstring> keys;
  std::vector<std::wstring> values;
  for (const auto& [key, value] : Txt(announcement)) {
    keys.push_back(Wide(key));
    values.push_back(Wide(value));
  }
  std::vector<PCWSTR> key_pointers;
  std::vector<PCWSTR> value_pointers;
  for (size_t i = 0; i < keys.size(); ++i) {
    key_pointers.push_back(keys[i].c_str());
    value_pointers.push_back(values[i].c_str());
  }
  const std::wstring host = LocalHostName();
  MdnsRegistrationPtr registration(new MdnsRegistration);
  const std::array<std::pair<std::string_view, uint16_t>, 2> types = {
      {{kWscServiceType, announcement.port},
       {kApiServiceType, announcement.api_port}}};
  for (size_t i = 0; i < types.size(); ++i) {
    const auto [type, port] = types[i];
    auto service = std::make_unique<Service>();
    service->type = type;
    const std::wstring service_name =
        Wide(absl::StrCat(name, ".", type, ".local"));
    service->instance = DnsServiceConstructInstance(
        service_name.c_str(), host.c_str(), nullptr, nullptr, port, 0, 0,
        static_cast<DWORD>(key_pointers.size()), key_pointers.data(),
        value_pointers.data());
    if (service->instance == nullptr) {
      return absl::UnavailableError(
          absl::StrCat("DNS-SD does not build an instance of ", type));
    }
    service->request = {.Version = DNS_QUERY_REQUEST_VERSION1,
                        .InterfaceIndex = interface,
                        .pServiceInstance = service->instance,
                        .pRegisterCompletionCallback = &OnRegistered,
                        .pQueryContext = service.get(),
                        .hCredentials = nullptr,
                        .unicastEnabled = FALSE};
    const DWORD status = DnsServiceRegister(&service->request, nullptr);
    if (status != DNS_REQUEST_PENDING) {
      DnsServiceFreeInstance(service->instance);
      return absl::UnavailableError(
          absl::StrCat("DNS-SD does not register ", type, ": error ", status));
    }
    LOG(INFO) << "Announcing \"" << announcement.name << "\" as " << type;
    registration->services[i] = std::move(service);
  }
  return registration;
}

}  // namespace wsc_server
