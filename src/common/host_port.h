#ifndef WSC_SERVER_SRC_COMMON_HOST_PORT_H_
#define WSC_SERVER_SRC_COMMON_HOST_PORT_H_

#include <cstdint>
#include <string>
#include <string_view>

#include "absl/status/statusor.h"
#include "libwsc/transport.h"

// Hosts and addresses as the cfg and the JSON API write them.
namespace wsc_server {

// An IPv4 address, an IPv6 address or a DNS name, and a port.
struct HostPort {
  std::string host;  // an IPv6 address without its brackets
  uint16_t port = 0;

  friend bool operator==(const HostPort&, const HostPort&) = default;
};

// "a.b.c.d:port", "[IPv6 address]:port" or "name:port", the port 1-65535;
// invalid_argument naming these forms for anything else.
absl::StatusOr<HostPort> ParseHostPort(std::string_view text);

// Whether `host` is an IPv6 address, as HostPort holds it.
bool IsIpv6(std::string_view host);

// `host` as it goes before ":port" in a URL: an IPv6 address in brackets.
std::string UrlHost(std::string_view host);

// "a.b.c.d" or "a.b.c.d:port", as the address of a transport descriptor.
absl::StatusOr<wsc::Ipv4AddrData> ParseIpv4AddrData(std::string_view text,
                                                    uint16_t default_port);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_COMMON_HOST_PORT_H_
