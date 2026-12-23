#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDM_DEVICES_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDM_DEVICES_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/artnet/artnet.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/platform/ip_address.h"
#include "src/rdm/rdm.h"

namespace wsc_server {

// The RDM devices that Art-Net gateways find on their ports. Asks each port
// of a gateway that does RDM for its table again and again; a device leaves
// when its port lists it no more, or is silent. Pure logic: the caller
// supplies the time and runs Tick(). Not thread-safe: lives on a strand.
class RdmDevices {
 public:
  static constexpr absl::Duration kAskInterval = absl::Seconds(10);
  // After "no table yet".
  static constexpr absl::Duration kAskAgain = absl::Seconds(2);
  // Three questions without an answer.
  static constexpr absl::Duration kTimeout = absl::Seconds(35);
  // Anybody on the network can send tables: what one may hold.
  static constexpr size_t kMaxPorts = 1024;
  static constexpr size_t kMaxTables = 16;    // of one Port-Address
  static constexpr size_t kMaxDevices = 512;  // in one table

  // Never asks the Port-Addresses in `excluded`, nor lists their devices.
  // Holds `max_devices` in all tables together; a table that would make
  // more is dropped.
  RdmDevices(std::set<uint16_t> excluded, DatagramSender& sender,
             Live<size_t> max_devices)
      : excluded_(std::move(excluded)),
        sender_(sender),
        max_devices_(max_devices) {}

  void OnNode(const artnet::Node& node, absl::Time now);
  void OnTodData(const Ipv4Address& from, const artnet::TodData& tod,
                 absl::Time now);

  // Asks the ports that are due and drops what timed out; returns the next
  // deadline.
  absl::Time Tick(absl::Time now);

  // The devices by UID, one entry for each port that has it; only those of
  // `gateway` when given.
  [[nodiscard]] std::vector<RdmDevice> List(
      const std::optional<Ipv4Address>& gateway) const;
  // Grows whenever List() may give other devices or ports.
  [[nodiscard]] uint64_t changes() const { return changes_; }

 private:
  // One table of devices. Two physical ports may have the same Port-Address,
  // each with its table.
  struct Table {
    std::vector<rdm::Uid> uids;
    absl::Time last_seen = absl::InfinitePast();
    std::vector<rdm::Uid> partial;  // the blocks so far of the next table
    int next_block = 0;             // -1: none until the next block 0
  };
  struct Port {
    std::map<std::pair<uint8_t, uint8_t>, Table> tables;  // bind index, port
    absl::Time last_heard;                                // a table or a reply
    absl::Time next_ask;
  };

  // The port's entry, new if need be; null when it must not be used.
  Port* Heard(const GatewayPort& port, absl::Time now);

  const std::set<uint16_t> excluded_;
  DatagramSender& sender_;
  const Live<size_t> max_devices_;
  std::map<GatewayPort, Port> ports_;
  uint64_t changes_ = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDM_DEVICES_H_
