#ifndef WSC_SERVER_SRC_RDMNET_LINK_H_
#define WSC_SERVER_SRC_RDMNET_LINK_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>

#include "absl/functional/any_invocable.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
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
  // Connects to `broker`, or to the one it finds when there is none
  // (BrokerFinder, with `max_services`).
  static absl::StatusOr<std::unique_ptr<Link>> Create(
      const asio::any_io_executor& executor, Controller::Config config,
      std::optional<BrokerHost> broker, size_t max_services,
      LinkEvents events);

  void Send(uint32_t id, Command command) override;

 private:
  // What the library never answers is forgotten in the end.
  static constexpr size_t kMaxSent = 4096;

  Link(const asio::any_io_executor& executor, LinkEvents events);

  // On the strand.
  void OnBroker(const BrokerAddress& broker);
  void OnDisconnected(bool retries);
  std::optional<uint32_t> TakeId(uint32_t sequence);

  asio::strand<asio::any_io_executor> strand_;
  LinkEvents events_;
  bool connected_ = false;
  std::map<uint32_t, uint32_t> sent_;  // ids by sequence number
  std::unique_ptr<BrokerFinder> finder_;
  std::unique_ptr<Controller> controller_;  // last: its thread uses the rest
};

}  // namespace wsc_server::rdmnet

#endif  // WSC_SERVER_SRC_RDMNET_LINK_H_
