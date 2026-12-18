#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDM_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDM_ADAPTER_H_

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "src/artnet/artnet.h"
#include "src/core/uuid.h"
#include "src/metrics/metrics.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/rdm/rdm_devices.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdm_query.h"
#include "src/outputs/rdm/rdm_transactions.h"
#include "src/outputs/rdm/rdmnet_devices.h"
#include "src/outputs/rdm/rdmnet_requests.h"
#include "src/platform/deadline_timer.h"
#include "src/rdm/rdm.h"
#include "src/rdmnet/controller.h"
#include "src/rdmnet/link.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "src/shaping/policy.h"
#include "src/shaping/source_id.h"
#include "src/usb_dmx/api/dmx_ports.h"

namespace wsc_server {

// The UID of the server (F-46), always the same for one server ID. In ESTA's
// range for prototypes until the server has a manufacturer ID.
rdm::Uid ServerRdmUid(const Uuid& server_id);

struct RdmConfig {
  bool enabled = false;
  rdm::Uid server;  // what the server sends as
  // Whether RDM through Art-Net gateways works: the server has the Art-Net
  // port.
  bool artnet = true;
  std::set<uint16_t> excluded = {};  // Port-Addresses without RDM
  // Devices held from Art-Net, and from RDMnet: anybody on the network can
  // list devices.
  size_t max_devices = 4096;
  // A device appeared or moved to another port (present), or is gone.
  // Called on the adapter's strand.
  absl::AnyInvocable<void(const RdmDevice&, bool present)> on_change = {};
  // A device reports a parameter that it, or another controller, changed.
  // RDMnet only. Called on the adapter's strand.
  absl::AnyInvocable<void(const rdmnet::Answer&)> on_parameter = {};
};

// The RDM module (ADAPTERS.org): TD protocol RDM, on iface UDP through
// Art-Net gateways, on USB and SERIAL through the outputs of USB DMX devices
// and on TCP through an RDMnet Broker. Knows their RDM devices, and answers the
// queries DISCOVER, RDM_GET and RDM_SET. Sends through `sender`, which must
// send from the Art-Net port: gateways answer there. Must outlive the
// io_context's run; destroy it only after the io_context has stopped.
class RdmAdapter final : public OutputAdapter {
 public:
  // Without `rdmnet` there is no RDMnet. Counts into `metrics` under
  // /outputs/rdm.
  RdmAdapter(const asio::any_io_executor& executor, const Clock& clock,
             RdmConfig config, DatagramSender& sender,
             usb_dmx::DmxPortDirectory& usb_ports,
             rdmnet::CommandSender* rdmnet, Metrics& metrics);

  [[nodiscard]] std::span<const wsc::Protocol> protocols() const override {
    return kProtocols;
  }
  [[nodiscard]] std::span<const wsc::Iface> ifaces() const override {
    return kIfaces;
  }
  [[nodiscard]] DeliveryModel model() const override {
    return DeliveryModel::kTransactional;
  }
  [[nodiscard]] Placement Place(const wsc::Packet& /*packet*/) const override {
    return config_.enabled ? Placement::kHere : Placement::kOff;
  }
  [[nodiscard]] bool TakesQueries() const override { return true; }

  void Submit(Message message) override;
  void RemoveSource(SourceId source) override;

  // What the Art-Net listener received from a gateway.
  void OnNode(const artnet::Node& node);
  void OnTodData(const std::array<uint8_t, 4>& from, artnet::TodData tod);
  void OnRdm(const std::array<uint8_t, 4>& from,
             const artnet::RdmPacket& packet);

  // What a USB DMX output received, and all the devices it has now.
  void OnUsbRdm(uint32_t port_id, std::vector<uint8_t> message);
  void OnUsbDevices(uint32_t port_id, std::vector<rdm::Uid> uids);

  // What the link to the RDMnet Broker reports (rdmnet::LinkEvents).
  void OnRdmnetBroker(const std::optional<rdmnet::BrokerAddress>& broker);
  void OnRdmnetDevices(std::set<rdm::Uid> devices);
  void OnRdmnetAnswer(rdmnet::Answer answer);
  void OnRdmnetNoAnswer(uint32_t id);

  // Runs `use` on the strand with the devices and the RDMnet Broker that the
  // server is connected to.
  void WithDevices(
      absl::AnyInvocable<void(std::vector<RdmDevice>,
                              std::optional<rdmnet::BrokerAddress>)>
          use);

  [[nodiscard]] const rdm::Uid& uid() const { return config_.server; }

 private:
  static constexpr std::array kProtocols = {wsc::Protocol::kRdm};
  static constexpr std::array kIfaces = {wsc::Iface::kUdp, wsc::Iface::kUsb,
                                         wsc::Iface::kSerial, wsc::Iface::kTcp};

  struct UsbDevices {
    UsbPort port;
    std::vector<rdm::Uid> uids;
    absl::Time last_seen;
  };

  // On the strand.
  void Handle(const Message& message);
  // Why the query cannot be answered at all.
  [[nodiscard]] absl::Status Check(const RdmQuery& query) const;
  void Tick();
  void ReportChanges();
  absl::Status Send(const RdmPort& port, std::span<const uint8_t> message);
  // The devices that the query's Transport Descriptor reaches, by UID.
  [[nodiscard]] std::vector<RdmDevice> Devices(const RdmQuery& query) const;
  [[nodiscard]] std::vector<RdmDevice> UsbDevicesOf(
      const RdmQuery& query) const;
  [[nodiscard]] std::vector<RdmDevice> AllDevices() const;

  asio::strand<asio::any_io_executor> strand_;
  DeadlineTimer timer_;
  const Clock& clock_;
  RdmConfig config_;
  DatagramSender& sender_;
  usb_dmx::DmxPortDirectory& usb_ports_;
  RdmDevices devices_;
  std::map<uint32_t, UsbDevices> usb_devices_;  // by port ID
  RdmTransactions transactions_;
  rdmnet::CommandSender* const rdmnet_;  // or null
  uint32_t last_command_ = 0;
  std::optional<rdmnet::BrokerAddress> broker_;
  RdmnetDevices rdmnet_devices_;
  RdmnetRequests rdmnet_requests_;
  std::map<rdm::Uid, RdmPort> known_;  // as last reported to on_change
  Counter& applied_;
  Counter& rejected_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDM_ADAPTER_H_
