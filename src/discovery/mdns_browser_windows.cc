// MdnsBrowse on the DNS-SD API of Windows 10 and later (windns.h, D-10).
#include "src/discovery/mdns_browser.h"

// clang-format off
#include <windows.h>
#include <windns.h>
// clang-format on

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "absl/container/btree_set.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/strip.h"
#include "absl/synchronization/mutex.h"
#include "libwsc_server/asio.h"
#include "src/discovery/windows_names.h"

namespace wsc_server {
namespace {

// The browse as the OS's callbacks reach it, on threads of the OS and maybe
// after it has ended.
struct Link {
  absl::Mutex mutex;
  MdnsBrowse* browse ABSL_GUARDED_BY(mutex) = nullptr;  // null: ended
};

// The browse of one type. The OS does not say which callback is the last, so
// once started it is never freed: a few bytes per browse.
struct TypeBrowse {
  std::shared_ptr<Link> link;
  std::string type;
  std::wstring query;
  DNS_SERVICE_CANCEL cancel{};
};

// A resolve, freed by its one callback.
struct Resolve {
  std::shared_ptr<Link> link;
  MdnsServiceKey key;
  std::wstring query;
  DNS_SERVICE_CANCEL cancel{};
};

}  // namespace

struct MdnsBrowse {
  MdnsBrowse(asio::any_io_executor on, MdnsBrowseEvents to)
      : executor(std::move(on)), events(std::move(to)) {
    const absl::MutexLock lock(link->mutex);
    link->browse = this;
  }
  ~MdnsBrowse() {
    for (TypeBrowse* type : types) DnsServiceBrowseCancel(&type->cancel);
    const absl::MutexLock lock(link->mutex);
    link->browse = nullptr;
  }
  MdnsBrowse(const MdnsBrowse&) = delete;
  MdnsBrowse& operator=(const MdnsBrowse&) = delete;

  // On the executor.
  void Found(const MdnsServiceKey& key, std::wstring full_name);
  void Lost(const MdnsServiceKey& key) {
    if (present.erase(key) != 0) events.removed(0, key);
  }

  asio::any_io_executor executor;
  MdnsBrowseEvents events;
  std::shared_ptr<Link> link = std::make_shared<Link>();
  std::vector<TypeBrowse*> types;           // see TypeBrowse
  absl::btree_set<MdnsServiceKey> present;  // resolved or being resolved
};

namespace {

// Runs `task` with the browse on its executor, unless it ends before.
template <typename Task>
void Post(const std::shared_ptr<Link>& link, Task task) {
  const absl::MutexLock lock(link->mutex);
  if (link->browse == nullptr) return;
  asio::post(link->browse->executor, [link, task = std::move(task)]() mutable {
    MdnsBrowse* browse = nullptr;
    {
      const absl::MutexLock posted_lock(link->mutex);
      browse = link->browse;
    }
    // It ends only on this thread.
    if (browse != nullptr) task(*browse);
  });
}

VOID WINAPI OnResolved(DWORD status, PVOID context,
                       PDNS_SERVICE_INSTANCE instance) {
  const std::unique_ptr<Resolve> resolve(static_cast<Resolve*>(context));
  if (status != ERROR_SUCCESS || instance == nullptr) {
    if (instance != nullptr) DnsServiceFreeInstance(instance);
    LOG(INFO) << "DNS-SD does not resolve \"" << resolve->key.name << "\" ("
              << resolve->key.type << "): error " << status;
    return;
  }
  MdnsService service{
      .key = resolve->key, .host = {}, .port = instance->wPort, .txt = {}};
  if (instance->pszHostName != nullptr) {
    const std::string host = Utf8(instance->pszHostName);
    service.host = std::string(absl::StripSuffix(host, "."));
  }
  for (DWORD i = 0; i < instance->dwPropertyCount; ++i) {
    const PWSTR value = instance->values[i];
    service.txt.emplace_back(Utf8(instance->keys[i]),
                             value == nullptr ? std::string() : Utf8(value));
  }
  DnsServiceFreeInstance(instance);
  Post(resolve->link, [service = std::move(service)](MdnsBrowse& browse) {
    // Lost while it was being resolved?
    if (browse.present.contains(service.key)) browse.events.added(0, service);
  });
}

VOID WINAPI OnBrowsed(DWORD status, PVOID context, PDNS_RECORD records) {
  const auto* type = static_cast<const TypeBrowse*>(context);
  if (status == ERROR_CANCELLED) {
    if (records != nullptr) DnsRecordListFree(records, DnsFreeRecordList);
    return;
  }
  if (status != ERROR_SUCCESS) {
    if (records != nullptr) DnsRecordListFree(records, DnsFreeRecordList);
    Post(type->link, [status](MdnsBrowse& browse) {
      browse.events.failed(absl::UnavailableError(
          absl::StrCat("DNS-SD stopped answering: error ", status)));
    });
    return;
  }
  const std::string suffix = absl::StrCat(".", type->type, ".local");
  // The header types the records by UNICODE, which is not set here; the
  // DNS-SD functions always hand over wide strings.
  for (const auto* record = reinterpret_cast<const DNS_RECORDW*>(records);
       record != nullptr; record = record->pNext) {
    if (record->wType != DNS_TYPE_PTR ||
        record->Data.PTR.pNameHost == nullptr) {
      continue;
    }
    std::wstring full_name = record->Data.PTR.pNameHost;
    const std::string utf8 = Utf8(full_name);
    std::string_view name = absl::StripSuffix(utf8, ".");
    if (!absl::ConsumeSuffix(&name, suffix)) continue;
    MdnsServiceKey key{.type = type->type, .name = UnescapeLabel(name)};
    // A time to live of 0 is the service's goodbye.
    const bool lost = record->dwTtl == 0;
    Post(type->link, [key = std::move(key), full_name = std::move(full_name),
                      lost](MdnsBrowse& browse) {
      if (lost) {
        browse.Lost(key);
      } else {
        browse.Found(key, full_name);
      }
    });
  }
  if (records != nullptr) DnsRecordListFree(records, DnsFreeRecordList);
}

}  // namespace

// The OS reports a service again when it announces itself again, e.g. with
// another port, so each report is resolved.
void MdnsBrowse::Found(const MdnsServiceKey& key, std::wstring full_name) {
  present.insert(key);
  auto resolve = std::make_unique<Resolve>();
  resolve->link = link;
  resolve->key = key;
  resolve->query = std::move(full_name);
  DNS_SERVICE_RESOLVE_REQUEST request{};
  request.Version = DNS_QUERY_REQUEST_VERSION1;
  request.QueryName = resolve->query.data();
  request.pResolveCompletionCallback = &OnResolved;
  request.pQueryContext = resolve.get();
  const DWORD status = DnsServiceResolve(&request, &resolve->cancel);
  if (status != DNS_REQUEST_PENDING) {
    LOG(WARNING) << "DNS-SD does not resolve \"" << key.name << "\" ("
                 << key.type << "): error " << status;
    return;
  }
  std::ignore = resolve.release();  // OnResolved's
}

void MdnsBrowseDeleter::operator()(MdnsBrowse* browse) const {
  delete browse;  // NOLINT(cppcoreguidelines-owning-memory)
}

absl::StatusOr<MdnsBrowsePtr> BrowseMdns(const asio::any_io_executor& executor,
                                         std::span<const std::string> types,
                                         MdnsBrowseEvents events,
                                         size_t /*max_resolves*/) {
  MdnsBrowsePtr browse(new MdnsBrowse(executor, std::move(events)));
  for (const std::string& name : types) {
    auto type = std::make_unique<TypeBrowse>();
    type->link = browse->link;
    type->type = name;
    type->query = Wide(absl::StrCat(name, ".local"));
    DNS_SERVICE_BROWSE_REQUEST request{};
    request.Version = DNS_QUERY_REQUEST_VERSION1;
    request.QueryName = type->query.c_str();
    request.pBrowseCallback = &OnBrowsed;
    request.pQueryContext = type.get();
    const DNS_STATUS status = DnsServiceBrowse(&request, &type->cancel);
    if (status != DNS_REQUEST_PENDING) {
      return absl::UnavailableError(
          absl::StrCat("DNS-SD does not browse ", name, ": error ", status));
    }
    browse->types.push_back(type.release());
  }
  return browse;
}

}  // namespace wsc_server
