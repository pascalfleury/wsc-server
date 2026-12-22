#ifndef WSC_SERVER_SRC_RDMNET_BROKER_FINDER_H_
#define WSC_SERVER_SRC_RDMNET_BROKER_FINDER_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/value.h"
#include "src/discovery/mdns_browser.h"
#include "src/rdmnet/controller.h"

namespace wsc_server::rdmnet {

// Where a Broker listens, by name.
struct BrokerHost {
  std::string host;
  uint16_t port = 0;

  friend bool operator==(const BrokerHost&, const BrokerHost&) = default;
};

// The Broker of `scope` among the services found. Should there be several:
// `current` when it is one of them, else the first by name.
std::optional<BrokerHost> ChooseBroker(
    const std::vector<MdnsService>& services, std::string_view scope,
    const std::optional<BrokerHost>& current);

// Reports the Broker of a scope, found through DNS-SD or always at the same
// host, and reports it anew when it moves.
class BrokerFinder {
 public:
  // Called on `strand`.
  using OnBroker = absl::AnyInvocable<void(const BrokerAddress&)>;

  // Searches when there is no `host`, among at most `max_services`
  // (MdnsServiceTable). Destroy it only after the io_context has stopped.
  BrokerFinder(asio::strand<asio::any_io_executor> strand, std::string scope,
               std::optional<BrokerHost> host, Live<size_t> max_services,
               OnBroker on_broker);

  // On the strand: reports the Broker again, once its name is looked up again.
  void Again();

 private:
  void OnServices(const std::vector<MdnsService>& services);
  void Resolve();

  asio::strand<asio::any_io_executor> strand_;
  const std::string scope_;
  OnBroker on_broker_;
  std::optional<BrokerHost> host_;  // the last one known
  asio::ip::tcp::resolver resolver_;
  asio::steady_timer retry_;
  std::unique_ptr<MdnsBrowser> browser_;  // last: its thread uses the rest
};

}  // namespace wsc_server::rdmnet

#endif  // WSC_SERVER_SRC_RDMNET_BROKER_FINDER_H_
