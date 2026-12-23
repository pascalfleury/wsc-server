#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDM_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDM_ADAPTER_H_

#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/time/time.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "src/core/uuid.h"
#include "src/metrics/metrics.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdm_transport.h"
#include "src/platform/deadline_timer.h"
#include "src/rdm/rdm.h"
#include "src/rdmnet/controller.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// The UID of the server (F-46), always the same for one server ID. In ESTA's
// range for prototypes until the server has a manufacturer ID.
rdm::Uid ServerRdmUid(const Uuid& server_id);

struct RdmConfig {
  bool enabled = false;
  rdm::Uid server;  // what the server sends as
  // A device appeared or moved to another port (present), or is gone.
  // Called on the adapter's strand.
  absl::AnyInvocable<void(const RdmDevice&, bool present)> on_change = {};
  // A device reports a parameter that it, or another controller, changed:
  // through RDMnet by itself, or from its queue (QUEUED_MESSAGE) through
  // Art-Net and USB DMX. Called on the adapter's strand.
  absl::AnyInvocable<void(const rdmnet::Answer&)> on_parameter = {};
};

// The RDM module (ADAPTERS.org): TD protocol RDM, on iface UDP through
// Art-Net gateways, on USB and SERIAL through the outputs of USB DMX devices
// and on TCP through an RDMnet Broker, each a RdmTransport. Answers the
// queries DISCOVER, RDM_GET and RDM_SET. Must outlive the io_context's run;
// destroy it only after the io_context has stopped.
class RdmAdapter final : public OutputAdapter {
 public:
  // Counts into `metrics` under /outputs/rdm.
  RdmAdapter(const asio::any_io_executor& executor, const Clock& clock,
             RdmConfig config, Metrics& metrics);

  // For the transports. Each adds itself once, before the io_context runs.
  void Add(RdmTransport& transport) { transports_.push_back(&transport); }
  // Runs `work` with the time on the strand, then does what is due. Thread-
  // safe.
  void Post(absl::AnyInvocable<void(absl::Time now)> work);
  // On the strand: what a device reports by itself, or had in its queue.
  void OnParameter(const rdmnet::Answer& answer);
  void OnQueued(const rdm::Response& response);

  [[nodiscard]] std::span<const wsc::Protocol> protocols() const override {
    return kProtocols;
  }
  [[nodiscard]] std::span<const wsc::Iface> ifaces() const override {
    return kIfaces;
  }
  [[nodiscard]] Placement Place(const wsc::Packet& /*packet*/) const override {
    return config_.enabled ? Placement::kHere : Placement::kOff;
  }
  [[nodiscard]] bool TakesQueries() const override { return true; }

  void Submit(Message message) override;
  void RemoveSource(SourceId source) override;

  // Runs `use` on the strand with all devices.
  void WithDevices(absl::AnyInvocable<void(std::vector<RdmDevice>)> use);

  [[nodiscard]] const rdm::Uid& uid() const { return config_.server; }

 private:
  static constexpr std::array kProtocols = {wsc::Protocol::kRdm};
  static constexpr std::array kIfaces = {wsc::Iface::kUdp, wsc::Iface::kUsb,
                                         wsc::Iface::kSerial, wsc::Iface::kTcp};

  // On the strand.
  void Handle(const Message& message);
  void Tick();
  void ReportChanges();
  asio::strand<asio::any_io_executor> strand_;
  DeadlineTimer timer_;
  const Clock& clock_;
  RdmConfig config_;
  std::vector<RdmTransport*> transports_;
  uint64_t reported_ = 0;  // the transports' changes(), as last reported
  std::map<rdm::Uid, RdmPort> known_;  // as last reported to on_change
  Counter& applied_;
  Counter& rejected_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDM_ADAPTER_H_
