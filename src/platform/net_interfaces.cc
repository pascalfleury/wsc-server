#include "src/platform/net_interfaces.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"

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
      Ipv4Interface entry{.name = adapter->AdapterName,
                          .address = Bytes(address),
                          .netmask = {}};
      const unsigned prefix = unicast->OnLinkPrefixLength;
      for (unsigned bit = 0; bit < prefix && bit < 32; ++bit) {
        entry.netmask[bit / 8] |= static_cast<uint8_t>(0x80 >> (bit % 8));
      }
      found.push_back(std::move(entry));
    }
  }
  return found;
}

#else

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
                     .netmask = Bytes(entry->ifa_netmask)});
  }
  freeifaddrs(list);
  return found;
}

#endif

std::string HostName() {
  std::string name;
#if defined(_WIN32)
  char buffer[MAX_COMPUTERNAME_LENGTH + 1] = {};
  DWORD size = sizeof(buffer);
  if (GetComputerNameA(buffer, &size)) name.assign(buffer, size);
#else
  std::array<char, 256> buffer{};
  if (gethostname(buffer.data(), buffer.size() - 1) == 0) {
    name = buffer.data();
  }
#endif
  name = name.substr(0, name.find('.'));
  return name.empty() ? "wsc-server" : name;
}

}  // namespace wsc_server
