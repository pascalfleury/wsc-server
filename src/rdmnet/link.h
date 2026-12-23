#ifndef WSC_SERVER_SRC_RDMNET_LINK_H_
#define WSC_SERVER_SRC_RDMNET_LINK_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>

#include "absl/functional/any_invocable.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/value.h"
#include "src/rdm/rdm.h"
#include "src/rdmnet/broker_finder.h"
#include "src/rdmnet/controller.h"

namespace wsc_server::rdmnet {

class CommandSender {
 public:
  virtual ~CommandSender() = default;

  // Sends the command; its answer, or that there is none, comes with `id`.
  virtual void Send(uint32_t id, Command command) = 0;
};

// Called on the link's strand.
struct LinkEvents {
  // The Broker that the server is connected to now, or none any more: no
  // answer comes to the commands before.
  absl::AnyInvocable<void(std::optional<BrokerAddress>)> on_broker;
  // All the RDMnet devices at the Broker, after each change.
  absl::AnyInvocable<void(std::set<rdm::Uid>)> on_devices;
  // `sequence` is the command's id.
  absl::AnyInvocable<void(Answer)> on_answer;
  absl::AnyInvocable<void(uint32_t id)> on_no_answer;
};

// The server's connection to the Broker of its scope: finds the Broker,
// connects, and connects again when it is lost or moves. Destroy it only
// after the io_context has stopped.
class Link final : public CommandSender {
 public:
  struct Limits {                // /limits
    Live<size_t> services = 64;  // BrokerFinder's `max_services`
    Live<size_t> commands =
        4096;  // waiting for an answer; the oldest is forgotten
  };

  static absl::StatusOr<std::unique_ptr<Link>> Create(
      const asio::any_io_executor& executor, Controller::Config config,
      std::optional<BrokerHost> broker, Limits limits,
      BrokerLookup lookup = {});

  // Connects to `broker`, or looks for one when there is none; call once.
  void Start(LinkEvents events);

  void Send(uint32_t id, Command command) override;

 private:
  Link(const asio::any_io_executor& executor, std::string scope,
       std::optional<BrokerHost> broker, Limits limits, BrokerLookup lookup);

  // On the strand.
  void OnBroker(const BrokerAddress& broker);
  void OnDisconnected(bool retries);
  std::optional<uint32_t> TakeId(uint32_t sequence);

  asio::strand<asio::any_io_executor> strand_;
  const std::string scope_;
  const std::optional<BrokerHost> broker_;
  const Limits limits_;
  const BrokerLookup lookup_;
  LinkEvents events_;
  bool connected_ = false;
  // Where the library connects to, and tries again by itself.
  std::optional<BrokerAddress> address_;
  std::map<uint32_t, uint32_t> sent_;  // ids by sequence number
  std::unique_ptr<BrokerFinder> finder_;
  std::unique_ptr<Controller> controller_;  // last: its thread uses the rest
};

}  // namespace wsc_server::rdmnet

#endif  // WSC_SERVER_SRC_RDMNET_LINK_H_
