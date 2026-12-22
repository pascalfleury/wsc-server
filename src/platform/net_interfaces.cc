#include "src/platform/net_interfaces.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/asio.h"
#include "src/platform/ip_address.h"

#if defined(_WIN32)
// clang-format off: winsock2.h must come before the other Windows headers.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
// clang-format on
#else
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <unistd.h>
#endif

namespace wsc_server {
namespace {

// The bytes of an IPv4 socket address, most significant first.
std::array<uint8_t, 4> Bytes(const sockaddr* address) {
  std::array<uint8_t, 4> bytes{};
  in_addr in{};
  std::memcpy(&in, &reinterpret_cast<const sockaddr_in*>(address)->sin_addr,
              sizeof(in));
  std::memcpy(bytes.data(), &in, bytes.size());  // network byte order
  return bytes;
}

// Whether socket address `address` holds `wanted`.
bool Holds(const sockaddr* address, const asio::ip::address& wanted) {
  if (address == nullptr) return false;
  if (address->sa_family == AF_INET && wanted.is_v4()) {
    const std::array<uint8_t, 4> bytes = Bytes(address);
    return asio::ip::make_address_v4(bytes) == wanted.to_v4();
  }
  if (address->sa_family == AF_INET6 && wanted.is_v6()) {
    asio::ip::address_v6::bytes_type bytes{};
    std::memcpy(bytes.data(),
                &reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr,
                bytes.size());
    return asio::ip::address_v6(bytes).to_bytes() == wanted.to_v6().to_bytes();
  }
  return false;
}

absl::StatusOr<asio::ip::address> ParseAddress(std::string_view text) {
  if (const auto v4 = ParseIpv4(text)) return asio::ip::address_v4(*v4);
  if (const auto v6 = ParseIpv6(text)) return asio::ip::address_v6(*v6);
  return absl::InvalidArgumentError(
      absl::StrCat("\"", text, "\" is no IP address"));
}

absl::Status NoInterfaceHas(std::string_view address) {
  return absl::NotFoundError(
      absl::StrCat("no interface has the address ", address));
}

#if defined(_WIN32)
std::string Utf8(std::wstring_view wide) {
  const int length = static_cast<int>(wide.size());
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), length,
                                        nullptr, 0, nullptr, nullptr);
  if (bytes <= 0) return "";
  std::string text(static_cast<size_t>(bytes), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), length, text.data(), bytes,
                      nullptr, nullptr);
  return text;
}
#endif

}  // namespace

std::array<uint8_t, 4> DirectedBroadcast(const Ipv4Interface& iface) {
  std::array<uint8_t, 4> broadcast{};
  for (size_t i = 0; i < broadcast.size(); ++i) {
    broadcast[i] = static_cast<uint8_t>(iface.address[i] | ~iface.netmask[i]);
  }
  return broadcast;
}

#if defined(_WIN32)

absl::StatusOr<std::vector<Ipv4Interface>> ListBroadcastInterfaces() {
  constexpr ULONG kFlags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                           GAA_FLAG_SKIP_DNS_SERVER;
  ULONG size = 16 * 1024;
  std::vector<uint8_t> buffer;
  ULONG result = ERROR_BUFFER_OVERFLOW;
  for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW;
       ++attempt) {
    buffer.resize(size);
    result = GetAdaptersAddresses(
        AF_INET, kFlags, nullptr,
        reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
  }
  if (result == ERROR_NO_DATA) return std::vector<Ipv4Interface>{};
  if (result != NO_ERROR) {
    return absl::UnavailableError(
        absl::StrCat("GetAdaptersAddresses failed: ", result));
  }
  std::vector<Ipv4Interface> found;
  for (const auto* adapter =
           reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data());
       adapter != nullptr; adapter = adapter->Next) {
    if (adapter->OperStatus != IfOperStatusUp ||
        adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK ||
        adapter->IfType == IF_TYPE_PPP || adapter->IfType == IF_TYPE_TUNNEL) {
      continue;
    }
    for (const IP_ADAPTER_UNICAST_ADDRESS* unicast =
             adapter->FirstUnicastAddress;
         unicast != nullptr; unicast = unicast->Next) {
      const sockaddr* address = unicast->Address.lpSockaddr;
      if (address == nullptr || address->sa_family != AF_INET) continue;
      Ipv4Interface entry{.name = Utf8(adapter->FriendlyName),
                          .address = Bytes(address),
                          .netmask = {},
                          .index = adapter->IfIndex};
      const unsigned prefix = unicast->OnLinkPrefixLength;
      for (unsigned bit = 0; bit < prefix && bit < 32; ++bit) {
        entry.netmask[bit / 8] |= static_cast<uint8_t>(0x80 >> (bit % 8));
      }
      found.push_back(std::move(entry));
    }
  }
  return found;
}

absl::StatusOr<uint32_t> InterfaceIndexOf(std::string_view text) {
  const absl::StatusOr<asio::ip::address> wanted = ParseAddress(text);
  if (!wanted.ok()) return wanted.status();
  if (wanted->is_unspecified()) return 0;
  ULONG size = 16 * 1024;
  std::vector<uint8_t> buffer;
  ULONG result = ERROR_BUFFER_OVERFLOW;
  for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW;
       ++attempt) {
    buffer.resize(size);
    result = GetAdaptersAddresses(
        AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr,
        reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
  }
  if (result != NO_ERROR) return NoInterfaceHas(text);
  for (const auto* adapter =
           reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data());
       adapter != nullptr; adapter = adapter->Next) {
    for (const IP_ADAPTER_UNICAST_ADDRESS* unicast =
             adapter->FirstUnicastAddress;
         unicast != nullptr; unicast = unicast->Next) {
      if (Holds(unicast->Address.lpSockaddr, *wanted)) {
        return wanted->is_v4() ? adapter->IfIndex : adapter->Ipv6IfIndex;
      }
    }
  }
  return NoInterfaceHas(text);
}

#else

absl::StatusOr<uint32_t> InterfaceIndexOf(std::string_view text) {
  const absl::StatusOr<asio::ip::address> wanted = ParseAddress(text);
  if (!wanted.ok()) return wanted.status();
  if (wanted->is_unspecified()) return 0;
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return NoInterfaceHas(text);
  uint32_t index = 0;
  for (const ifaddrs* entry = list; entry != nullptr && index == 0;
       entry = entry->ifa_next) {
    if (Holds(entry->ifa_addr, *wanted)) {
      index = if_nametoindex(entry->ifa_name);
    }
  }
  freeifaddrs(list);
  if (index == 0) return NoInterfaceHas(text);
  return index;
}

absl::StatusOr<std::vector<Ipv4Interface>> ListBroadcastInterfaces() {
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) {
    return absl::UnavailableError("getifaddrs failed");
  }
  std::vector<Ipv4Interface> found;
  for (const ifaddrs* entry = list; entry != nullptr; entry = entry->ifa_next) {
    const unsigned flags = entry->ifa_flags;
    if (entry->ifa_addr == nullptr || entry->ifa_netmask == nullptr ||
        entry->ifa_addr->sa_family != AF_INET || (flags & IFF_UP) == 0 ||
        (flags & IFF_BROADCAST) == 0 || (flags & IFF_LOOPBACK) != 0 ||
        (flags & IFF_POINTOPOINT) != 0) {
      continue;
    }
    found.push_back({.name = entry->ifa_name,
                     .address = Bytes(entry->ifa_addr),
                     .netmask = Bytes(entry->ifa_netmask),
                     .index = if_nametoindex(entry->ifa_name)});
  }
  freeifaddrs(list);
  return found;
}

#endif

std::string HostLabel(std::string_view host) {
  constexpr size_t kMaxBytes = 63;
  host = host.substr(0, host.find('.'));
  if (host.size() <= kMaxBytes) return std::string(host);
  size_t end = kMaxBytes;
  while (end > 0 && (static_cast<uint8_t>(host[end]) & 0xC0) == 0x80) --end;
  return std::string(host.substr(0, end));
}

std::string HostName() {
  std::string name;
#if defined(_WIN32)
  // The DNS host name, in full and in UTF-8; GetComputerNameA gives the
  // NetBIOS name: upper case, 15 characters at most, in the ANSI code page.
  std::array<wchar_t, 256> wide{};
  auto size = static_cast<DWORD>(wide.size());
  if (GetComputerNameExW(ComputerNameDnsHostname, wide.data(), &size) != 0) {
    name = Utf8(std::wstring_view(wide.data(), size));
  }
#else
  std::array<char, 256> buffer{};
  if (gethostname(buffer.data(), buffer.size() - 1) == 0) {
    name = buffer.data();
  }
#endif
  name = HostLabel(name);
  return name.empty() ? "wsc-server" : name;
}

}  // namespace wsc_server
