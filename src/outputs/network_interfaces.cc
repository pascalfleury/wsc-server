#include "src/outputs/network_interfaces.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/log/log.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "libwsc/packet.h"
#include "src/common/host_port.h"
#include "src/outputs/local_networks.h"
#include "src/platform/ip_address.h"
#include "src/platform/net_interfaces.h"

namespace wsc_server {

bool NetworkInterfaces::Refresh(const std::vector<std::string>& names) {
  const absl::StatusOr<std::vector<Ipv4Interface>> found = list_();
  if (!found.ok()) {
    LOG_EVERY_N_SEC(WARNING, 60)
        << "cannot read the network interfaces: " << found.status();
    return false;
  }
  Current now;
  std::vector<Listed> all;
  std::vector<Ipv4Network> networks;
  std::vector<Ipv4Address> addresses;
  std::string text;
  for (const Ipv4Interface& iface : *found) {
    const bool used = names.empty() || absl::c_linear_search(names, iface.name);
    all.push_back({.name = iface.name, .interface = iface, .used = used});
    if (!used) continue;
    now.interfaces.push_back(iface);
    networks.push_back({.address = iface.address, .netmask = iface.netmask});
    addresses.push_back(iface.address);
    absl::StrAppend(&text, " ", iface.name, " ", ToString(iface.address));
  }
  for (const std::string& name : names) {
    if (absl::c_none_of(*found, [&name](const Ipv4Interface& iface) {
          return iface.name == name;
        })) {
      all.push_back({.name = name, .interface = std::nullopt});
      absl::StrAppend(&text, " ", name, " (missing)");
    }
  }
  now.networks = LocalNetworks(std::move(networks));
  // The OS must not choose one that the operator left out.
  if (!addresses.empty() || !names.empty()) {
    now.multicast = std::move(addresses);
  }
  const auto changed = std::make_shared<const Current>(std::move(now));
  {
    const absl::MutexLock lock(mutex_);
    all_ = std::move(all);
    if (*changed == *current_) return false;
    current_ = changed;
  }
  LOG(INFO) << "network interfaces:" << (text.empty() ? " none" : text);
  std::erase_if(followers_, [&changed](const auto& weak) {
    const Follower follower = weak.lock();
    if (follower == nullptr) return true;
    (*follower)(*changed);
    return false;
  });
  return true;
}

NetworkInterfaces::Follower NetworkInterfaces::Follow(
    std::function<void(const Current&)> tell) {
  auto follower = std::make_shared<const std::function<void(const Current&)>>(
      std::move(tell));
  followers_.push_back(follower);
  return follower;
}

std::shared_ptr<const NetworkInterfaces::Current> NetworkInterfaces::current()
    const {
  const absl::MutexLock lock(mutex_);
  return current_;
}

std::vector<NetworkInterfaces::Listed> NetworkInterfaces::All() const {
  const absl::MutexLock lock(mutex_);
  return all_;
}

bool NetworkInterfaces::Sees(const wsc::Packet& packet) const {
  const std::shared_ptr<const Current> now = current();
  const std::optional<LocalNetworks>& networks = now->networks;
  return !networks || networks->Sees(packet);
}

}  // namespace wsc_server
