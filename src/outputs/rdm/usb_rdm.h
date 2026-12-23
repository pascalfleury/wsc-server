#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_USB_RDM_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_USB_RDM_H_

#include <cstdint>
#include <map>
#include <vector>

#include "absl/time/time.h"
#include "src/metrics/metrics.h"
#include "src/outputs/rdm/rdm_adapter.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdm_query.h"
#include "src/outputs/rdm/rdm_transactions.h"
#include "src/outputs/rdm/rdm_transport.h"
#include "src/rdm/rdm.h"
#include "src/shaping/source_id.h"
#include "src/usb_dmx/api/dmx_ports.h"
#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server {

// RDM through the outputs of USB DMX devices, which find the devices on their
// lines themselves.
class UsbRdm final : public RdmTransport {
 public:
  // Adds itself to `adapter`.
  UsbRdm(RdmAdapter& adapter, usb_dmx::DmxPortDirectory& ports,
         Metrics& metrics);

  // What a USB DMX output received, and all the devices it has now. Thread-
  // safe.
  void OnRdm(uint32_t port_id, std::vector<uint8_t> message);
  void OnDevices(uint32_t port_id, const usb_dmx::UsbId& usb_id,
                 std::vector<rdm::Uid> uids);

  [[nodiscard]] RdmQuery::Transport kind() const override {
    return RdmQuery::Transport::kUsb;
  }
  [[nodiscard]] std::vector<RdmDevice> Devices(
      const RdmQuery& query) const override;
  [[nodiscard]] uint64_t changes() const override { return changes_; }
  void Request(const RdmPort& port, RdmQuery query, SourceId source,
               absl::Time now, Done done) override;
  void Remove(SourceId source) override { transactions_.Remove(source); }
  absl::Time Tick(absl::Time now) override { return transactions_.Tick(now); }

 private:
  struct Output {
    UsbPort port;
    std::vector<rdm::Uid> uids;
    absl::Time last_seen;
  };

  RdmAdapter& adapter_;
  usb_dmx::DmxPortDirectory& ports_;
  std::map<uint32_t, Output> outputs_;  // with devices, by port ID
  uint64_t changes_ = 0;
  RdmTransactions transactions_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_USB_RDM_H_
