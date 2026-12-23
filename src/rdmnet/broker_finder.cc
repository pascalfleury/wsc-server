#include "src/rdmnet/broker_finder.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"

namespace wsc_server::rdmnet {
namespace {

constexpr std::string_view kServiceType = "_rdmnet._tcp";

}  // namespace

std::optional<BrokerHost> ChooseBroker(
    const std::vector<MdnsService>& services, std::string_view scope,
    const std::optional<BrokerHost>& current) {
  std::optional<BrokerHost> first;
  for (const MdnsService& service : services) {
    const bool ours = std::ranges::any_of(service.txt, [&](const auto& entry) {
      return absl::EqualsIgnoreCase(entry.first, "E133Scope") &&
             entry.second == scope;
    });
    if (!ours) continue;
    BrokerHost broker = {.host = service.host, .port = service.port};
    if (broker == current) return broker;
    if (!first) first = std::move(broker);
  }
  return first;
}

BrokerFinder::BrokerFinder(asio::strand<asio::any_io_executor> strand,
                           std::string scope, std::optional<BrokerHost> host,
                           Live<size_t> max_services, BrokerLookup lookup,
                           OnBroker on_broker)
    : strand_(std::move(strand)),
      scope_(std::move(scope)),
      lookup_(std::move(lookup)),
      on_broker_(std::move(on_broker)),
      host_(std::move(host)),
      resolver_(strand_),
      retry_(strand_) {
  if (host_) {
    asio::post(strand_, [this] { Resolve(); });
    return;
  }
  browser_ = std::make_unique<MdnsBrowser>(
      std::vector<std::string>{std::string(kServiceType)}, max_services,
      [this](const std::vector<MdnsService>& services) {
        asio::post(strand_, [this, services] { OnServices(services); });
      });
}

void BrokerFinder::OnServices(const std::vector<MdnsService>& services) {
  std::optional<BrokerHost> broker = ChooseBroker(services, scope_, host_);
  // One that is no longer announced may still be there.
  if (!broker || broker == host_) return;
  LOG(INFO) << "RDMnet: Broker at " << broker->host << ":" << broker->port;
  host_ = std::move(broker);
  Resolve();
}

void BrokerFinder::Again() {
  if (due_) return;
  due_ = true;
  retry_.expires_after(absl::ToChronoNanoseconds(lookup_.retry));
  retry_.async_wait([this](const std::error_code& error) {
    if (error) return;
    due_ = false;
    Resolve();
  });
}

void BrokerFinder::Enough() {
  due_ = false;
  retry_.cancel();
}

void BrokerFinder::Resolve() {
  if (!host_) return;
  const BrokerLookup::Done done =
      [this](const absl::StatusOr<BrokerAddress>& address) {
        if (address.ok()) {
          on_broker_(*address);
          return;
        }
        LOG_EVERY_N_SEC(WARNING, 60)
            << "RDMnet: cannot find the host of the Broker: "
            << address.status().message();
        Again();
      };
  if (lookup_.resolve) {
    lookup_.resolve(*host_, done);
  } else {
    AskSystem(*host_, done);
  }
}

void BrokerFinder::AskSystem(const BrokerHost& host, BrokerLookup::Done done) {
  resolver_.cancel();
  resolver_.async_resolve(
      asio::ip::tcp::v4(), host.host, absl::StrCat(host.port),
      [done = std::move(done)](
          const std::error_code& error,
          const asio::ip::tcp::resolver::results_type& results) {
        if (error == asio::error::operation_aborted) return;
        if (error || results.empty()) {
          done(absl::NotFoundError(error.message()));
          return;
        }
        const asio::ip::tcp::endpoint endpoint = results.begin()->endpoint();
        done(BrokerAddress{
            .ip = Ipv4Address{endpoint.address().to_v4().to_bytes()},
            .port = endpoint.port()});
      });
}

}  // namespace wsc_server::rdmnet
