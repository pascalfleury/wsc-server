#ifndef WSC_SERVER_SRC_APP_INFO_H_
#define WSC_SERVER_SRC_APP_INFO_H_

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/value.h"
#include "libwsc_server/ws_server.h"
#include "src/config/config_store.h"
#include "src/config/live_tree.h"
#include "src/core/uuid.h"
#include "src/metrics/metrics.h"
#include "src/midi_ports/midi_ports.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/device_table.h"
#include "src/outputs/network_interfaces.h"
#include "src/outputs/rdm/rdm_adapter.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdmnet_rdm.h"
#include "src/peers/peer_directory.h"
#include "src/peers/reach.h"
#include "src/rdm/rdm.h"
#include "src/rdmnet/controller.h"
#include "src/shaping/range_locks.h"
#include "src/shaping/universe_stream.h"
#include "src/usb_dmx/api/device_list.h"
#include "src/usb_dmx/api/dmx_ports.h"

namespace wsc_server {

// Shows the times of a monotonic Clock as dates. The wall clock may be set
// while the server runs: a computer without a clock chip gets the time only
// once it has a network. Otherwise a time always reads the same, so that the
// change stream sees no change. Thread-safe.
class WallTime {
 public:
  explicit WallTime(const Clock& clock) : clock_(clock) {}
  [[nodiscard]] absl::Time Of(absl::Time time) const
      ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  const Clock& clock_;
  mutable absl::Mutex mutex_;
  mutable absl::Duration offset_ ABSL_GUARDED_BY(mutex_) =
      absl::InfiniteDuration();
};

// What /info/server says about the running generation (CONFIG.org,
// "Restart"), and when the state tree last changed. Thread-safe.
class ServerStatus {
 public:
  explicit ServerStatus(const Clock& clock) : clock_(clock), wall_(clock) {}

  // A generation is running, built from the settings asked for
  // (`as_asked`, which clears last_restart) or from the last ones that
  // worked.
  void Started(uint64_t generation, uint16_t ws_port, uint16_t api_port,
               bool as_asked) ABSL_LOCKS_EXCLUDED(mutex_);
  // A restart could not start the settings asked for.
  void Failed(const absl::Status& error) ABSL_LOCKS_EXCLUDED(mutex_);

  // An entry of the state tree came, went or changed.
  void StateChanged() ABSL_LOCKS_EXCLUDED(mutex_);
  // When it last did (UTC), as text.
  [[nodiscard]] std::string StateUpdated() const ABSL_LOCKS_EXCLUDED(mutex_);

  [[nodiscard]] uint64_t generation() const ABSL_LOCKS_EXCLUDED(mutex_);
  // generation, started, port, api_port, last_restart (null after a
  // restart that started what it was asked to; else {error, at}).
  [[nodiscard]] config::Json ToJson() const ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  struct Failure {
    std::string error;
    absl::Time at;
  };

  const Clock& clock_;
  const WallTime wall_;
  mutable absl::Mutex mutex_;
  uint64_t generation_ ABSL_GUARDED_BY(mutex_) = 0;
  absl::Time started_ ABSL_GUARDED_BY(mutex_);
  absl::Time state_changed_ ABSL_GUARDED_BY(mutex_);
  uint16_t ws_port_ ABSL_GUARDED_BY(mutex_) = 0;
  uint16_t api_port_ ABSL_GUARDED_BY(mutex_) = 0;
  std::optional<Failure> last_restart_ ABSL_GUARDED_BY(mutex_);
};

// The nodes that live as long as the process: /server, /config,
// /interfaces, /metrics.
absl::Status RegisterProcessInfo(config::LiveTree& info, const Uuid& server_id,
                                 const Value<std::string>& name,
                                 const config::ConfigStore& store,
                                 const ServerStatus& status,
                                 const Metrics& metrics,
                                 const NetworkInterfaces& network);

// What a generation's info nodes read; it must outlive their registration.
struct GenerationInfo {
  const WsServer& ws;
  const usb_dmx::DmxPortDirectory& usb_dmx;
  const MidiPorts& midi;
  RdmAdapter& rdm;
  const RdmnetRdm* rdmnet;  // null: none
  // The devices behind each protocol (F-54), at /{protocol}/devices.
  const DeviceTable& artnet_devices;
  const DeviceTable& dmx512_devices;
  const DeviceTable& midi_devices;
  const DeviceTable& osc_devices;
  const DeviceTable& sacn_devices;
  const Clock& clock;  // monotonic: times are shown as wall clock time
  const NetworkInterfaces& network;
  // This server at /placement (D-46); what it reaches is read from `network`
  // and `usb_dmx`.
  std::string id;
  uint16_t port;
  std::vector<std::string> outputs;
  const PeerDirectory* peers;  // null: none
};

// Registers a generation's nodes; `info` goes before its components. /rdm waits
// up to a second for its output's strand and is null when it does not answer.
absl::Status RegisterGenerationInfo(config::LiveNodes& info,
                                    GenerationInfo sources);

// {"since_start": {...}, "since_restart": {...}}, each counter at its path.
config::Json MetricsJson(const std::vector<Metrics::Sample>& samples);

// The JSON of each node, for tests; times are wall clock times.
config::Json SessionsJson(const std::vector<WsServer::SessionInfo>& sessions);
config::Json UsbDmxJson(const usb_dmx::DeviceList& table);
config::Json RdmJson(const rdm::Uid& server,
                     const std::vector<RdmDevice>& devices,
                     const std::optional<rdmnet::BrokerAddress>& broker);

// The entries of the device tables of USB DMX and MIDI. A SERIAL address
// reaches what has its number in "port_index".
std::vector<DeviceTable::Device> UsbDmxDevices(
    const usb_dmx::DeviceList& table);
std::vector<DeviceTable::Device> MidiDevices(const MidiPorts::Table& outputs,
                                             const MidiPorts::Table& inputs);

// Runs its argument on an output's strand with the output's streams.
using WithStreams = std::function<void(
    absl::AnyInvocable<void(std::span<UniverseStream* const>)>)>;

// Registers the state node /last_updated: when a node of the state tree last
// changed, or the generation started.
absl::Status RegisterStateUpdated(config::LiveNodes& state,
                                  const ServerStatus& status);

// Registers the state node /outputs/{output}/locks: those of `locks` that
// are the output's (D-23), keyed "<universe>:<first>-<last>@<where>". A merge
// patch that sets a key to null releases that range, also in the streams.
absl::Status RegisterLocks(config::LiveNodes& state, std::string_view output,
                           RangeLocks& locks, const WithStreams& with_streams);

// Registers the state node /outputs/{output}/held: the streams that no source
// feeds and that go on by their loss action (D-23), keyed
// "<universe>@<where>"; null when the output does not answer. A merge patch
// that sets a key to null ends that stream, once it has no locked range.
absl::Status RegisterHeld(config::LiveNodes& state, std::string_view output,
                          const WithStreams& with_streams);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_APP_INFO_H_
