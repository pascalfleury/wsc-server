#include "src/rdmnet/broker_finder.h"

#include <algorithm>
#include <chrono>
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
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"

namespace wsc_server::rdmnet {
namespace {

constexpr std::chrono::seconds kRetry{10};
constexpr std::string_view kServiceType = "_rdmnet._tcp";

}  // namespace

absl::StatusOr<BrokerHost> ParseBrokerHost(std::string_view text) {
  const size_t colon = text.rfind(':');
  uint32_t port = 0;
  if (colon == std::string_view::npos || colon == 0 ||
      !absl::SimpleAtoi(text.substr(colon + 1), &port) || port == 0 ||
      port > 0xFFFF) {
    return absl::InvalidArgumentError(
        "a Broker is <host>:<port>, such as 10.0.0.5:8888");
  }
  return BrokerHost{.host = std::string(text.substr(0, colon)),
                    .port = static_cast<uint16_t>(port)};
}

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
                           OnBroker on_broker)
    : strand_(std::move(strand)),
      scope_(std::move(scope)),
      on_broker_(std::move(on_broker)),
      host_(std::move(host)),
      resolver_(strand_),
      retry_(strand_) {
  if (host_) {
    asio::post(strand_, [this] { Resolve(); });
    return;
  }
  browser_ = std::make_unique<MdnsBrowser>(
      std::vector<std::string>{std::string(kServiceType)},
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
  retry_.expires_after(kRetry);
  retry_.async_wait([this](const std::error_code& error) {
    if (!error) Resolve();
  });
}

void BrokerFinder::Resolve() {
  if (!host_) return;
  resolver_.cancel();
  resolver_.async_resolve(
      asio::ip::tcp::v4(), host_->host, absl::StrCat(host_->port),
      [this](const std::error_code& error,
             const asio::ip::tcp::resolver::results_type& results) {
        if (error == asio::error::operation_aborted) return;
        if (error || results.empty()) {
          LOG_EVERY_N_SEC(WARNING, 60)
              << "RDMnet: cannot find the host of the Broker: "
              << error.message();
          Again();
          return;
        }
        const asio::ip::tcp::endpoint endpoint = results.begin()->endpoint();
        on_broker_({.ip = endpoint.address().to_v4().to_bytes(),
                    .port = endpoint.port()});
      });
}

}  // namespace wsc_server::rdmnet
