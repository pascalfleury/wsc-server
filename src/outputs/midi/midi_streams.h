#ifndef WSC_SERVER_SRC_OUTPUTS_MIDI_MIDI_STREAMS_H_
#define WSC_SERVER_SRC_OUTPUTS_MIDI_MIDI_STREAMS_H_

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/container/btree_map.h"
#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc/address.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/metrics/metrics.h"
#include "src/midi/midi.h"
#include "src/midi/midi_sender.h"
#include "src/outputs/address_pattern.h"
#include "src/outputs/midi/midi_map.h"
#include "src/shaping/param_streams.h"
#include "src/shaping/policy.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

struct MidiConfig {
  std::vector<MidiMapping> map;  // the first entry that matches is used
  // Per parameter; the updates between two sends are coalesced.
  absl::Duration min_send_interval = absl::Milliseconds(10);
};

// The logic of the MIDI output (ADAPTERS.org "MIDI"), run by a
// StreamsAdapter: turns cues and parameters into MIDI messages or MSC, and
// timecode into MTC. Cues go out at once and in order; each parameter is a
// stream of its latest value, held back while its port is busy. Not
// thread-safe: lives on the adapter's strand.
class MidiStreams {
 public:
  using Config = MidiConfig;
  using Sender = MidiSender;
  // MSC and MTC go to the same ports as MIDI.
  static constexpr std::array kProtocols = {
      wsc::Protocol::kMidi, wsc::Protocol::kMsc, wsc::Protocol::kMtc};
  static constexpr std::array kIfaces = {wsc::Iface::kUsb, wsc::Iface::kSerial};
  static constexpr std::string_view kName = "midi";
  static constexpr DeliveryModel kModel = DeliveryModel::kEvent;

  // Counts into `metrics` under /outputs/midi.
  MidiStreams(Config config, MidiSender& sender, Metrics& metrics);

  // Whether the packet's port is one of this server's, plugged or not.
  // Thread-safe as `sender` is.
  static bool Reaches(const MidiSender& sender, const wsc::Packet& packet);

  // Takes a CONTROL_CUE, CONTROL_PARAM or STREAM_TIMECODE; Tick() sends it.
  absl::Status Apply(SourceId source, const wsc::Packet& packet);

  // The source is lost: the parameters it owns apply their loss action, and
  // its timecode stops.
  void Remove(SourceId source);

  // Sends what is due; returns when to call again.
  absl::Time Tick(absl::Time now);

 private:
  struct Key {
    uint8_t port;
    midi::Kind kind = {};
    uint8_t channel = 0;
    uint8_t number = 0;

    friend auto operator<=>(const Key&, const Key&) = default;
  };
  struct Cue {
    uint8_t port;
    midi::Bytes message;
  };
  struct QuarterFrame {
    absl::Time due;
    int piece;
  };
  // The timecode of one port.
  struct Clock {
    std::optional<SourceId> owner;
    std::optional<midi::Timecode> received;  // not handled by Tick() yet
    std::optional<midi::Timecode> last;
    // MTC spreads one time over the quarter frames of two frames.
    midi::Timecode sending{};
    int next_piece = 0;
    std::vector<QuarterFrame> waiting;
  };
  // The map's entry for a message, with the address's indices.
  struct Found {
    const MidiMapping* mapping;
    AddressPattern::Indices indices;
  };

  // For MSC entries with `msc`, else for the others.
  [[nodiscard]] std::optional<Found> Find(uint8_t port,
                                          const wsc::Segments& address,
                                          std::optional<wsc::CueAction> action,
                                          bool msc) const;
  absl::Status ApplyMsc(uint8_t port, const wsc::ControlCue& cue);
  absl::Status ApplyCue(uint8_t port, const wsc::ControlCue& cue);
  absl::Status ApplyParam(SourceId source, uint8_t port,
                          const wsc::ControlParam& param);
  absl::Status ApplyTimecode(SourceId source, uint8_t port,
                             const wsc::StreamTimecode& time);
  void Advance(uint8_t port, Clock& clock, const midi::Timecode& time,
               absl::Time now);
  void Send(uint8_t port, const midi::Bytes& message, absl::Time now);

  const Config config_;
  MidiSender& sender_;
  ParamStreams<Key, uint8_t> params_;
  std::vector<Cue> cues_;  // until the next Tick()
  absl::btree_map<uint8_t, Clock> clocks_;
  // When each port has put everything on the wire, at MIDI's 31250 baud.
  absl::btree_map<uint8_t, absl::Time> busy_until_;
  Counter& cues_sent_;
  Counter& timecode_sent_;
  Counter& send_errors_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_MIDI_MIDI_STREAMS_H_
