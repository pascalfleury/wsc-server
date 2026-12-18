#include "src/outputs/midi/midi_streams.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc/address.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/status_macros.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "src/midi/midi.h"
#include "src/outputs/target_map.h"

namespace wsc_server {
namespace {

constexpr int kPieces = 8;
constexpr int kPiecesPerFrame = 4;

// One byte takes ten bits at 31250 baud.
constexpr absl::Duration kByteTime = absl::Microseconds(320);
// How much a parameter may find waiting on its port: it keeps the port busy
// between two timer ticks, and a cue waits no longer than this.
constexpr absl::Duration kMaxBacklog = absl::Milliseconds(5);

absl::Status Invalid(std::string_view message) {
  return wsc::Error(wsc::ErrorCode::kValidationFailed, message);
}

absl::Status NoEntry() {
  return wsc::Error(wsc::ErrorCode::kNoRoute,
                    "no entry in /outputs/midi/map for this address");
}

}  // namespace

MidiStreams::MidiStreams(Config config, MidiSender& sender, Metrics& metrics)
    : config_(std::move(config)),
      sender_(sender),
      params_(config_.min_send_interval,
              metrics.Stream({"outputs", std::string(kName), "params"})),
      cues_sent_(metrics.At({"outputs", std::string(kName), "cues", "sent"})),
      timecode_sent_(
          metrics.At({"outputs", std::string(kName), "timecode", "sent"})),
      send_errors_(metrics.At({"outputs", std::string(kName), "send_errors"})) {
}

bool MidiStreams::Reaches(const MidiSender& sender, const wsc::Packet& packet) {
  const std::optional<wsc::TransportDescriptor>& td = packet.transport;
  return !td || td->addr_type != wsc::AddrType::kSerial ||
         td->addr_data.empty() || sender.Has(td->addr_data[0]);
}

absl::Status MidiStreams::Apply(SourceId source, const wsc::Packet& packet) {
  if (!packet.transport) return Invalid("MIDI needs a transport");
  const wsc::TransportDescriptor& td = *packet.transport;
  if (td.addr_type != wsc::AddrType::kSerial) {
    return Invalid("MIDI needs a SERIAL address: the port's number");
  }
  const uint8_t port = td.addr_data[0];
  RETURN_IF_ERROR(sender_.Check(port));
  if (const auto* time = std::get_if<wsc::StreamTimecode>(&packet.body);
      time != nullptr && td.protocol != wsc::Protocol::kMsc) {
    return ApplyTimecode(source, port, *time);
  }
  if (const auto* cue = std::get_if<wsc::ControlCue>(&packet.body)) {
    if (td.protocol == wsc::Protocol::kMsc) return ApplyMsc(port, *cue);
    if (td.protocol == wsc::Protocol::kMidi) return ApplyCue(port, *cue);
  }
  if (const auto* param = std::get_if<wsc::ControlParam>(&packet.body);
      param != nullptr && td.protocol == wsc::Protocol::kMidi) {
    return ApplyParam(source, port, *param);
  }
  return Invalid(
      "MIDI carries cues, parameters and timecode, MSC cues, MTC timecode");
}

std::optional<MidiStreams::Found> MidiStreams::Find(
    uint8_t port, const wsc::Segments& address,
    std::optional<wsc::CueAction> action, bool msc) const {
  for (const MidiMapping& mapping : config_.map) {
    if (mapping.cue != action.has_value()) continue;
    if (std::holds_alternative<MscTarget>(mapping.target) != msc) continue;
    if (mapping.action && mapping.action != action) continue;
    if (mapping.port && mapping.port != port) continue;
    if (auto indices = mapping.address.Match(address)) {
      return Found{.mapping = &mapping, .indices = *std::move(indices)};
    }
  }
  return std::nullopt;
}

absl::Status MidiStreams::ApplyMsc(uint8_t port, const wsc::ControlCue& cue) {
  const absl::StatusOr<wsc::Segments> address = wsc::ParseAddress(cue.address);
  if (!address.ok()) return address.status();
  const std::optional<midi::MscCommand> command = ToMscCommand(cue.action);
  if (!command) return Invalid("unknown cue action");
  MscTarget target;
  if (const std::optional<Found> found =
          Find(port, *address, cue.action, true)) {
    absl::StatusOr<MscTarget> resolved =
        Resolve(std::get<MscTarget>(found->mapping->target), found->indices);
    if (!resolved.ok()) return resolved.status();
    target = *std::move(resolved);
  } else if (const wsc::Segments& a = *address;
             a.size() == 3 && a[0].kind == wsc::Segment::Kind::kToken &&
             a[1] == wsc::Segment::Token(wsc::token::kCue) &&
             a[2].kind == wsc::Segment::Kind::kIndex) {
    target = {.device_id = midi::kMscAllCall,
              .format = MscFormatOf(a[0].token),
              .list = {},
              .cue = absl::StrCat(a[2].index)};
  } else {
    return NoEntry();
  }
  cues_.push_back(
      {.port = port,
       .message = midi::ShowControl(target.device_id, target.format, *command,
                                    target.cue, target.list)});
  return absl::OkStatus();
}

absl::Status MidiStreams::ApplyCue(uint8_t port, const wsc::ControlCue& cue) {
  const absl::StatusOr<wsc::Segments> address = wsc::ParseAddress(cue.address);
  if (!address.ok()) return address.status();
  const std::optional<Found> found = Find(port, *address, cue.action, false);
  if (!found) return NoEntry();
  const absl::StatusOr<ChannelTarget> target =
      Resolve(std::get<ChannelTarget>(found->mapping->target), found->indices);
  if (!target.ok()) return target.status();
  cues_.push_back({.port = port,
                   .message = midi::ChannelMessage(
                       target->kind, target->channel.value_or(1),
                       target->number.value_or(0), target->value)});
  return absl::OkStatus();
}

absl::Status MidiStreams::ApplyParam(SourceId source, uint8_t port,
                                     const wsc::ControlParam& param) {
  const absl::StatusOr<wsc::Segments> address =
      wsc::ParseAddress(param.address);
  if (!address.ok()) return address.status();
  const std::optional<Found> found = Find(port, *address, std::nullopt, false);
  if (!found) return NoEntry();
  const MidiMapping& mapping = *found->mapping;
  if (IsMachine(*address) && !mapping.on_loss) {  // the settings refuse it
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      "a motion or env parameter needs an entry with on_loss "
                      "in /outputs/midi/map");
  }
  const absl::StatusOr<ChannelTarget> target =
      Resolve(std::get<ChannelTarget>(mapping.target), found->indices);
  if (!target.ok()) return target.status();
  const absl::StatusOr<uint8_t> value = ToMidiValue(param, target->kind);
  if (!value.ok()) return value.status();
  return params_.Update(source,
                        Key{.port = port,
                            .kind = target->kind,
                            .channel = target->channel.value_or(1),
                            .number = target->number.value_or(0)},
                        *value, mapping.on_loss ? &*mapping.on_loss : nullptr);
}

absl::Status MidiStreams::ApplyTimecode(SourceId source, uint8_t port,
                                        const wsc::StreamTimecode& time) {
  const absl::StatusOr<midi::Timecode> mtc = ToMtc(time);
  if (!mtc.ok()) return mtc.status();
  Clock& clock = clocks_[port];
  if (clock.owner && *clock.owner != source) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      "another source sends timecode to this port");
  }
  clock.owner = source;
  clock.received = *mtc;
  return absl::OkStatus();
}

void MidiStreams::Remove(SourceId source) {
  params_.Remove(source);
  absl::erase_if(clocks_, [source](const auto& entry) {
    return entry.second.owner == source;
  });
}

void MidiStreams::Advance(uint8_t port, Clock& clock,
                          const midi::Timecode& time, absl::Time now) {
  if (clock.last == time) return;  // a timecode that stands still
  for (const QuarterFrame& late : clock.waiting) {
    Send(port, midi::QuarterFrame(clock.sending, late.piece), now);
    timecode_sent_.Add();
  }
  clock.waiting.clear();

  const int fps = midi::FramesPerSecond(time.rate);
  const bool same_rate = clock.last && clock.last->rate == time.rate;
  const int step =
      same_rate ? midi::FrameNumber(time) - midi::FrameNumber(*clock.last) : 0;
  // Midnight counts as a jump.
  if (step != 1) clock.next_piece = 0;
  // A few lost frames leave a running receiver running; a jump locates it.
  if (step < 1 || step > fps) Send(port, midi::FullFrame(time), now);
  clock.last = time;
  if (clock.next_piece == 0) {
    // At 24 and 30 fps, MTC's times are those of even frames.
    if (time.rate != midi::MtcRate::k25 && time.frames % 2 != 0) return;
    clock.sending = time;
  }
  const absl::Duration quarter = absl::Seconds(1) / (fps * kPiecesPerFrame);
  for (int i = 0; i < kPiecesPerFrame; ++i) {
    clock.waiting.push_back(
        {.due = now + i * quarter, .piece = clock.next_piece + i});
  }
  clock.next_piece = (clock.next_piece + kPiecesPerFrame) % kPieces;
}

absl::Time MidiStreams::Tick(absl::Time now) {
  const auto send_param = [this, now](const Key& key, uint8_t value) {
    const bool program = key.kind == midi::Kind::kProgramChange;
    Send(key.port,
         midi::ChannelMessage(key.kind, key.channel,
                              program ? value : key.number, value),
         now);
  };
  absl::Time next = absl::InfiniteFuture();
  for (auto& [port, clock] : clocks_) {
    if (clock.received) {
      Advance(port, clock, *std::exchange(clock.received, std::nullopt), now);
    }
    auto due = clock.waiting.begin();
    for (; due != clock.waiting.end() && due->due <= now; ++due) {
      Send(port, midi::QuarterFrame(clock.sending, due->piece), now);
      timecode_sent_.Add();
    }
    clock.waiting.erase(clock.waiting.begin(), due);
    if (!clock.waiting.empty()) next = std::min(next, clock.waiting[0].due);
  }
  for (const Cue& cue : cues_) {
    // What the console set before the cue arrives before it.
    params_.Flush(
        now, Key{.port = cue.port},
        [&cue](const Key& key) { return key.port == cue.port; }, send_param);
    Send(cue.port, cue.message, now);
    cues_sent_.Add();
  }
  cues_.clear();
  return std::min(next, params_.Poll(
                            now,
                            [this](const Key& key) {
                              const auto busy = busy_until_.find(key.port);
                              return busy == busy_until_.end()
                                         ? absl::InfinitePast()
                                         : busy->second - kMaxBacklog;
                            },
                            send_param));
}

void MidiStreams::Send(uint8_t port, const midi::Bytes& message,
                       absl::Time now) {
  absl::Time& busy = busy_until_.try_emplace(port, now).first->second;
  busy = std::max(busy, now) + static_cast<int64_t>(message.size()) * kByteTime;
  if (const absl::Status status = sender_.Send(port, message); !status.ok()) {
    send_errors_.Add();
    LOG_EVERY_N_SEC(WARNING, 5)
        << "MIDI port " << static_cast<int>(port) << ": " << status;
  }
}

}  // namespace wsc_server
