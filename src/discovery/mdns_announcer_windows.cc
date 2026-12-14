// MdnsAnnouncer on the DNS-SD API of Windows 10 and later (windns.h, D-10).
#include "src/discovery/mdns_announcer.h"

// clang-format off
#include <windows.h>
#include <windns.h>
// clang-format on

#include <array>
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
  DWORD size = host.size();
  if (GetComputerNameExW(ComputerNameDnsHostname, host.data(), &size) == 0) {
    return L"wsc-server.local";
  }
  return std::wstring(host.data(), size) + L".local";
}

// One service's registration. The OS calls back on its own threads, once
// when the registration completes and once when the deregistration does.
struct Registration {
  DNS_SERVICE_REGISTER_REQUEST request{};
  PDNS_SERVICE_INSTANCE instance = nullptr;
  std::string type;
  absl::Mutex mutex;
  int callbacks ABSL_GUARDED_BY(mutex) = 0;
};

VOID WINAPI OnRegistered(DWORD status, PVOID context,
                         PDNS_SERVICE_INSTANCE instance) {
  auto* registration = static_cast<Registration*>(context);
  if (instance != nullptr) DnsServiceFreeInstance(instance);
  if (status != ERROR_SUCCESS) {
    LOG(WARNING) << "DNS-SD registration of " << registration->type
                 << " failed: error " << status;
  }
  const absl::MutexLock lock(&registration->mutex);
  ++registration->callbacks;
}

}  // namespace

struct MdnsAnnouncer::State {
  State(const asio::any_io_executor& executor, Announcement announcement)
      : strand(asio::make_strand(executor)),
        announcement(std::move(announcement)) {}
  ~State() { Unregister(); }
  State(const State&) = delete;
  State& operator=(const State&) = delete;

  absl::Status Register() {
    const std::string name = EscapeLabel(InstanceName(announcement.name));
    const TxtEntries txt = Txt(announcement);
    std::vector<std::wstring> keys;
    std::vector<std::wstring> values;
    for (const auto& [key, value] : txt) {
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
    const std::array<std::pair<std::string_view, uint16_t>, 2> services = {
        {{kWscServiceType, announcement.port},
         {kApiServiceType, announcement.api_port}}};
    for (size_t i = 0; i < services.size(); ++i) {
      const auto [type, port] = services[i];
      auto registration = std::make_unique<Registration>();
      registration->type = type;
      const std::wstring service_name =
          Wide(absl::StrCat(name, ".", type, ".local"));
      registration->instance = DnsServiceConstructInstance(
          service_name.c_str(), host.c_str(), nullptr, nullptr, port, 0, 0,
          static_cast<DWORD>(key_pointers.size()), key_pointers.data(),
          value_pointers.data());
      registration->request = {.Version = DNS_QUERY_REQUEST_VERSION1,
                               .InterfaceIndex = 0,
                               .pServiceInstance = registration->instance,
                               .pRegisterCompletionCallback = &OnRegistered,
                               .pQueryContext = registration.get(),
                               .hCredentials = nullptr,
                               .unicastEnabled = FALSE};
      const DWORD status =
          registration->instance == nullptr
              ? ERROR_OUTOFMEMORY
              : DnsServiceRegister(&registration->request, nullptr);
      if (status != DNS_REQUEST_PENDING) {
        if (registration->instance != nullptr) {
          DnsServiceFreeInstance(registration->instance);
        }
        Unregister();
        return absl::UnavailableError(absl::StrCat("DNS-SD does not register ",
                                                   type, ": error ", status));
      }
      LOG(INFO) << "Announcing \"" << announcement.name << "\" as " << type;
      registrations[i] = std::move(registration);
    }
    return absl::OkStatus();
  }

  void Unregister() {
    for (std::unique_ptr<Registration>& registration : registrations) {
      if (registration == nullptr) continue;
      const DWORD status =
          DnsServiceDeRegister(&registration->request, nullptr);
      bool done = status != DNS_REQUEST_PENDING;
      if (!done) {
        const absl::MutexLock lock(&registration->mutex);
        done = registration->mutex.AwaitWithTimeout(
            absl::Condition(
                +[](Registration* r) ABSL_EXCLUSIVE_LOCKS_REQUIRED(r->mutex) {
                  return r->callbacks >= 2;
                },
                registration.get()),
            kDeregisterWait);
      }
      if (!done) {
        // The OS may still call back with it: leave it allocated.
        LOG(WARNING) << "DNS-SD did not end the registration of "
                     << registration->type;
        (void)registration.release();
        continue;
      }
      DnsServiceFreeInstance(registration->instance);
      registration.reset();
    }
  }

  asio::strand<asio::any_io_executor> strand;
  Announcement announcement;
  std::array<std::unique_ptr<Registration>, 2> registrations;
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
