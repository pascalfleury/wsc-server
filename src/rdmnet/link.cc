#include "src/rdmnet/link.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include "absl/log/log.h"
#include "absl/memory/memory.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace wsc_server::rdmnet {

Link::Link(const asio::any_io_executor& executor, std::string scope,
           std::optional<BrokerHost> broker, Limits limits, BrokerLookup lookup)
    : strand_(asio::make_strand(executor)),
      scope_(std::move(scope)),
      broker_(std::move(broker)),
      limits_(limits),
      lookup_(std::move(lookup)) {}

absl::StatusOr<std::unique_ptr<Link>> Link::Create(
    const asio::any_io_executor& executor, Controller::Config config,
    std::optional<BrokerHost> broker, Limits limits, BrokerLookup lookup) {
  std::unique_ptr<Link> link = absl::WrapUnique(new Link(
      executor, config.scope, std::move(broker), limits, std::move(lookup)));
  Link* self = link.get();
  absl::StatusOr<std::unique_ptr<Controller>> controller = Controller::Create(
      std::move(config),
      {.connected =
           [self](const BrokerAddress& address) {
             asio::post(self->strand_, [self, address] {
               LOG(INFO) << "RDMnet: connected to the Broker at "
                         << ToString(address);
               self->connected_ = true;
               self->finder_->Enough();
               self->events_.on_broker(address);
               const absl::Status status = self->controller_->AskForDevices();
               if (!status.ok()) LOG(WARNING) << status;
             });
           },
       .disconnected =
           [self](bool retries) {
             asio::post(self->strand_,
                        [self, retries] { self->OnDisconnected(retries); });
           },
       .devices =
           [self](std::set<rdm::Uid> devices) {
             asio::post(self->strand_,
                        [self, devices = std::move(devices)]() mutable {
                          self->events_.on_devices(std::move(devices));
                        });
           },
       .answer =
           [self](Answer answer) {
             asio::post(self->strand_,
                        [self, answer = std::move(answer)]() mutable {
                          if (answer.sequence) {
                            answer.sequence = self->TakeId(*answer.sequence);
                            if (!answer.sequence) return;
                          }
                          self->events_.on_answer(std::move(answer));
                        });
           },
       .no_answer =
           [self](uint32_t sequence) {
             asio::post(self->strand_, [self, sequence] {
               if (const auto id = self->TakeId(sequence)) {
                 self->events_.on_no_answer(*id);
               }
             });
           }});
  if (!controller.ok()) return controller.status();
  link->controller_ = *std::move(controller);
  return link;
}

void Link::Start(LinkEvents events) {
  asio::post(strand_, [this, events = std::move(events)]() mutable {
    events_ = std::move(events);
    finder_ = std::make_unique<BrokerFinder>(
        strand_, scope_, broker_, limits_.services, lookup_,
        [this](const BrokerAddress& address) { OnBroker(address); });
  });
}

void Link::Send(uint32_t id, Command command) {
  asio::post(strand_, [this, id, command = std::move(command)] {
    const absl::StatusOr<uint32_t> sequence = controller_->Send(command);
    if (!sequence.ok()) {
      LOG_EVERY_N_SEC(WARNING, 60) << sequence.status();
      events_.on_no_answer(id);
      return;
    }
    sent_[*sequence] = id;
    // What the library never answers is forgotten in the end.
    if (sent_.size() > limits_.commands.Get()) sent_.erase(sent_.begin());
  });
}

void Link::OnBroker(const BrokerAddress& broker) {
  if (broker != address_) {
    if (connected_) OnDisconnected(true);  // it has moved
    if (const absl::Status status = controller_->Connect(broker); status.ok()) {
      address_ = broker;
    } else {
      LOG_EVERY_N_SEC(WARNING, 60) << status;
      address_.reset();
    }
  }
  if (!connected_) finder_->Again();
}

void Link::OnDisconnected(bool retries) {
  if (connected_) {
    LOG(WARNING) << "RDMnet: lost the connection to the Broker";
    connected_ = false;
    sent_.clear();
    events_.on_broker(std::nullopt);
  }
  if (!retries) address_.reset();
  // Its host may come back with another address, which the library cannot know.
  finder_->Again();
}

std::optional<uint32_t> Link::TakeId(uint32_t sequence) {
  const auto found = sent_.find(sequence);
  if (found == sent_.end()) return std::nullopt;
  const uint32_t id = found->second;
  sent_.erase(found);
  return id;
}

}  // namespace wsc_server::rdmnet
