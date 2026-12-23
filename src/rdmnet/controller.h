#ifndef WSC_SERVER_SRC_RDMNET_CONTROLLER_H_
#define WSC_SERVER_SRC_RDMNET_CONTROLLER_H_

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "src/core/uuid.h"
#include "src/platform/ip_address.h"
#include "src/rdm/rdm.h"

// RDMnet (ANSI E1.33) with ETC's library: RDM over TCP, through a Broker that
// every controller and device connects to.
namespace wsc_server::rdmnet {

// The endpoint of the RDMnet device itself. The others are its ports, with
// the RDM devices behind them.
inline constexpr uint16_t kRootEndpoint = 0;

struct BrokerAddress {
  Ipv4Address ip{};
  uint16_t port = 0;

  friend bool operator==(const BrokerAddress&, const BrokerAddress&) = default;
};

// "10.0.0.5:8888"
std::string ToString(const BrokerAddress& address);

// A GET or SET.
struct Command {
  rdm::Uid gateway;  // the RDMnet device
  uint16_t endpoint = kRootEndpoint;
  rdm::Uid uid;  // the RDM device behind the endpoint, or `gateway` itself
  uint16_t sub_device = 0;
  bool set = false;
  uint16_t pid = 0;
  std::vector<uint8_t> data;
};

struct Answer {
  // That of the command; nullopt for a change that the device reports
  // without being asked, or that another controller made.
  std::optional<uint32_t> sequence = std::nullopt;
  rdm::Uid gateway = {};
  uint16_t endpoint = kRootEndpoint;
  rdm::Uid uid = {};
  uint16_t sub_device = 0;
  uint16_t pid = 0;
  bool nack = false;          // refused; the data is the reason, two bytes
  std::vector<uint8_t> data;  // complete, however many messages it took
};

// Called on a thread of the library; must not call the Controller.
struct Events {
  absl::AnyInvocable<void(BrokerAddress)> connected;
  // Also when no connection came about. The library connects again by itself
  // when `retries`; else the Controller needs another Connect().
  absl::AnyInvocable<void(bool retries)> disconnected;
  // All the RDMnet devices at the Broker, after each change.
  absl::AnyInvocable<void(std::set<rdm::Uid>)> devices;
  absl::AnyInvocable<void(Answer)> answer;
  // The Broker or the gateway says that no answer comes.
  absl::AnyInvocable<void(uint32_t sequence)> no_answer;
};

// The server as an RDMnet controller. One per process, as the library allows
// no more. Not thread-safe.
class Controller {
 public:
  struct Config {
    Uuid cid;
    rdm::Uid uid;
    std::string scope;    // the Broker's, 1 to 62 bytes
    std::string label;    // the server's name
    std::string version;  // and version, for who asks over RDM
  };

  static absl::StatusOr<std::unique_ptr<Controller>> Create(Config config,
                                                            Events events);
  // Says goodbye to the Broker. No event comes after it.
  ~Controller();
  Controller(const Controller&) = delete;
  Controller& operator=(const Controller&) = delete;

  // Connects to this Broker, and again whenever the connection breaks,
  // instead of the one before.
  absl::Status Connect(const BrokerAddress& broker);

  // Asks the Broker for its devices, once it is connected. It reports changes
  // by itself after that.
  absl::Status AskForDevices();

  // Returns the sequence number of the command, which its answer carries.
  absl::StatusOr<uint32_t> Send(const Command& command);

 private:
  struct Callbacks;

  Controller(Config config, Events events);

  const Config config_;
  // Used on the library's thread only.
  Events events_;
  std::set<rdm::Uid> devices_;

  int handle_ = -1;
  int scope_ = -1;
};

}  // namespace wsc_server::rdmnet

#endif  // WSC_SERVER_SRC_RDMNET_CONTROLLER_H_
