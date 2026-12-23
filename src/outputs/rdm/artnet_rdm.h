#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_ARTNET_RDM_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_ARTNET_RDM_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/artnet/artnet.h"
#include "src/metrics/metrics.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/rdm/rdm_adapter.h"
#include "src/outputs/rdm/rdm_devices.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdm_query.h"
#include "src/outputs/rdm/rdm_transactions.h"
#include "src/outputs/rdm/rdm_transport.h"
#include "src/platform/ip_address.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// RDM through the ports of Art-Net gateways.
class ArtNetRdm final : public RdmTransport {
 public:
  // Adds itself to `adapter`. Sends through `sender`, which must send from the
  // Art-Net port: gateways answer there. Never uses the Port-Addresses in
  // `excluded`, and holds `max_devices`: anybody on the network can list some.
  ArtNetRdm(RdmAdapter& adapter, DatagramSender& sender,
            std::set<uint16_t> excluded, Live<size_t> max_devices,
            Metrics& metrics);

  // What the Art-Net listener received from a gateway. Thread-safe.
  void OnNode(const artnet::Node& node);
  void OnTodData(const Ipv4Address& from, artnet::TodData tod);
  void OnRdm(const Ipv4Address& from, const artnet::RdmPacket& packet);

  [[nodiscard]] RdmQuery::Transport kind() const override {
    return RdmQuery::Transport::kArtNet;
  }
  [[nodiscard]] std::vector<RdmDevice> Devices(
      const RdmQuery& query) const override {
    return devices_.List(query.gateway);
  }
  [[nodiscard]] uint64_t changes() const override { return devices_.changes(); }
  void Request(const RdmPort& port, RdmQuery query, SourceId source,
               absl::Time now, Done done) override;
  void Remove(SourceId source) override { transactions_.Remove(source); }
  absl::Time Tick(absl::Time now) override;

 private:
  RdmAdapter& adapter_;
  RdmDevices devices_;
  RdmTransactions transactions_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_ARTNET_RDM_H_
