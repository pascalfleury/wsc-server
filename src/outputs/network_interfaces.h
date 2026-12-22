#ifndef WSC_SERVER_SRC_OUTPUTS_NETWORK_INTERFACES_H_
#define WSC_SERVER_SRC_OUTPUTS_NETWORK_INTERFACES_H_

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "libwsc/packet.h"
#include "src/outputs/local_networks.h"
#include "src/platform/net_interfaces.h"

namespace wsc_server {

// The addresses of the interfaces for multicast; nullopt: the OS chooses one.
using MulticastInterfaces = std::optional<std::vector<std::array<uint8_t, 4>>>;

// The network interfaces that the server uses (D-47): those the operator
// names, or all that can broadcast. Read again while the server runs.
// Thread-safe, but for Refresh().
class NetworkInterfaces {
 public:
  using List = std::function<absl::StatusOr<std::vector<Ipv4Interface>>()>;

  struct Current {
    std::vector<Ipv4Interface> interfaces;
    // nullopt when the OS does not say: then every target counts as here.
    std::optional<LocalNetworks> networks;
    MulticastInterfaces multicast;

    friend bool operator==(const Current&, const Current&) = default;
  };
  // An interface that is there, or named and is not.
  struct Listed {
    std::string name;
    std::optional<Ipv4Interface> interface;
    bool used = false;
  };

  explicit NetworkInterfaces(List list) : list_(std::move(list)) {}

  // Reads the interfaces; `names`: those to use, none: all. Returns whether
  // current() changed. When the OS does not answer, the last ones stay.
  bool Refresh(const std::vector<std::string>& names)
      ABSL_LOCKS_EXCLUDED(mutex_);

  [[nodiscard]] std::shared_ptr<const Current> current() const
      ABSL_LOCKS_EXCLUDED(mutex_);
  [[nodiscard]] std::vector<Listed> All() const ABSL_LOCKS_EXCLUDED(mutex_);
  // LocalNetworks::Sees() of the interfaces in use.
  [[nodiscard]] bool Sees(const wsc::Packet& packet) const;

 private:
  const List list_;
  mutable absl::Mutex mutex_;
  std::shared_ptr<const Current> current_ ABSL_GUARDED_BY(mutex_) =
      std::make_shared<const Current>();
  std::vector<Listed> all_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_NETWORK_INTERFACES_H_
