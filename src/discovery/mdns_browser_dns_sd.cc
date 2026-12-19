// MdnsBrowse on dns_sd.h: mDNSResponder on macOS, Avahi's compatibility
// library on Linux (D-10).
#include <arpa/inet.h>
#include <dns_sd.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/container/btree_map.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/strip.h"
#include "libwsc_server/asio.h"
#include "src/discovery/dns_sd_operation.h"
#include "src/discovery/mdns_browser.h"

namespace wsc_server {
namespace {

TxtEntries DecodeTxt(uint16_t size, const unsigned char* txt) {
  TxtEntries entries;
  const uint16_t count = TXTRecordGetCount(size, txt);
  for (uint16_t i = 0; i < count; ++i) {
    std::array<char, 256> key{};  // the longest entry, and a 0
    uint8_t value_size = 0;
    const void* value = nullptr;
    if (TXTRecordGetItemAtIndex(size, txt, i, key.size(), key.data(),
                                &value_size,
                                &value) != kDNSServiceErr_NoError) {
      continue;
    }
    entries.emplace_back(
        key.data(),
        value == nullptr
            ? std::string()
            : std::string(static_cast<const char*>(value), value_size));
  }
  return entries;
}

}  // namespace

struct MdnsBrowse {
  // The browse of one type: the context of OnBrowsed.
  struct Type {
    MdnsBrowse* browse = nullptr;
    std::string type;
    std::unique_ptr<DnsSdOperation> operation;
  };
  // The resolve of one instance on one interface: the context of OnResolved.
  // It runs as long as the instance is there, unless `once` (BrowseMdns()).
  struct Instance {
    MdnsBrowse* browse = nullptr;
    MdnsServiceKey key;
    uint32_t interface = 0;
    bool once = false;
    std::unique_ptr<DnsSdOperation> operation;
  };

  void Stopped(DNSServiceErrorType error) {
    events.failed(absl::UnavailableError(
        absl::StrCat("DNS-SD stopped answering: error ", error)));
  }
  void Add(const std::string& type, const char* name, const char* domain,
           uint32_t interface);

  // Ends the resolve of an instance resolved once; posted, since the
  // operation may not end inside its own callback.
  void EndResolve(const Instance& instance);

  asio::any_io_executor executor;
  MdnsBrowseEvents events;
  size_t max_resolves = 0;
  std::shared_ptr<int> alive = std::make_shared<int>(0);  // see EndResolve()
  std::vector<std::unique_ptr<Type>> types;
  absl::btree_map<std::pair<MdnsServiceKey, uint32_t>,
                  std::unique_ptr<Instance>>
      instances;
};

namespace {

void DNSSD_API OnResolved(DNSServiceRef /*ref*/, DNSServiceFlags /*flags*/,
                          uint32_t /*interface*/, DNSServiceErrorType error,
                          const char* /*full_name*/, const char* host,
                          uint16_t port, uint16_t txt_size,
                          const unsigned char* txt, void* context) {
  const auto* instance = static_cast<const MdnsBrowse::Instance*>(context);
  if (error != kDNSServiceErr_NoError) {
    LOG(INFO) << "DNS-SD does not resolve \"" << instance->key.name << "\" ("
              << instance->key.type << "): error " << error;
    return;
  }
  instance->browse->events.added(
      instance->interface, {.key = instance->key,
                            .host = std::string(absl::StripSuffix(host, ".")),
                            .port = ntohs(port),
                            .txt = DecodeTxt(txt_size, txt)});
  if (instance->once) instance->browse->EndResolve(*instance);
}

void DNSSD_API OnBrowsed(DNSServiceRef /*ref*/, DNSServiceFlags flags,
                         uint32_t interface, DNSServiceErrorType error,
                         const char* name, const char* /*type*/,
                         const char* domain, void* context) {
  const auto* type = static_cast<const MdnsBrowse::Type*>(context);
  MdnsBrowse* browse = type->browse;
  if (error != kDNSServiceErr_NoError) {
    browse->Stopped(error);
    return;
  }
  if ((flags & kDNSServiceFlagsAdd) != 0) {
    browse->Add(type->type, name, domain, interface);
    return;
  }
  const MdnsServiceKey key = {.type = type->type, .name = name};
  if (browse->instances.erase({key, interface}) != 0) {
    browse->events.removed(interface, key);
  }
}

}  // namespace

void MdnsBrowse::EndResolve(const Instance& instance) {
  asio::post(executor, [this, token = std::weak_ptr<int>(alive),
                        at = std::pair(instance.key, instance.interface)] {
    if (token.expired()) return;
    if (const auto it = instances.find(at); it != instances.end()) {
      it->second->operation.reset();
    }
  });
}

void MdnsBrowse::Add(const std::string& type, const char* name,
                     const char* domain, uint32_t interface) {
  const MdnsServiceKey key = {.type = type, .name = name};
  // Avahi reports an instance once per address family.
  if (instances.contains({key, interface})) return;
  const auto running = absl::c_count_if(
      instances, [](const auto& entry) { return !entry.second->once; });
  auto instance = std::make_unique<Instance>(
      Instance{.browse = this,
               .key = key,
               .interface = interface,
               .once = static_cast<size_t>(running) >= max_resolves,
               .operation = {}});
  DNSServiceRef ref = nullptr;
  const DNSServiceErrorType error =
      DNSServiceResolve(&ref, 0, interface, name, type.c_str(), domain,
                        &OnResolved, instance.get());
  if (error != kDNSServiceErr_NoError) {
    LOG(WARNING) << "DNS-SD does not resolve \"" << name << "\" (" << type
                 << "): error " << error;
    return;
  }
  instance->operation = std::make_unique<DnsSdOperation>(
      executor, ref, [this](DNSServiceErrorType stopped) { Stopped(stopped); });
  instances.emplace(std::pair(key, interface), std::move(instance));
}

void MdnsBrowseDeleter::operator()(MdnsBrowse* browse) const {
  delete browse;  // NOLINT(cppcoreguidelines-owning-memory)
}

absl::StatusOr<MdnsBrowsePtr> BrowseMdns(const asio::any_io_executor& executor,
                                         std::span<const std::string> types,
                                         MdnsBrowseEvents events,
                                         size_t max_resolves) {
  MdnsBrowsePtr browse(new MdnsBrowse{.executor = executor,
                                      .events = std::move(events),
                                      .max_resolves = max_resolves,
                                      .types = {},
                                      .instances = {}});
  for (const std::string& name : types) {
    auto type = std::make_unique<MdnsBrowse::Type>(MdnsBrowse::Type{
        .browse = browse.get(), .type = name, .operation = {}});
    DNSServiceRef ref = nullptr;
    const DNSServiceErrorType error =
        DNSServiceBrowse(&ref, 0, kDNSServiceInterfaceIndexAny, name.c_str(),
                         "local.", &OnBrowsed, type.get());
    if (error != kDNSServiceErr_NoError) {
      return absl::UnavailableError(
          absl::StrCat("DNS-SD does not browse ", name, ": error ", error));
    }
    type->operation = std::make_unique<DnsSdOperation>(
        executor, ref, [browse = browse.get()](DNSServiceErrorType stopped) {
          browse->Stopped(stopped);
        });
    browse->types.push_back(std::move(type));
  }
  return browse;
}

}  // namespace wsc_server
