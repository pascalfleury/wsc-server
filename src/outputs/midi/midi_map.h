#ifndef WSC_SERVER_SRC_OUTPUTS_MIDI_MIDI_MAP_H_
#define WSC_SERVER_SRC_OUTPUTS_MIDI_MIDI_MAP_H_

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>

#include "absl/status/statusor.h"
#include "libwsc/address.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/midi/midi.h"
#include "src/outputs/address_pattern.h"
#include "src/shaping/param_streams.h"

namespace wsc_server {

using MidiLoss = ParamLoss<uint8_t>;

// A note, control change or program change.
struct ChannelTarget {
  midi::Kind kind = midi::Kind::kNote;
  // nullopt: the next INDEX of the WSC address, the channel's first.
  std::optional<uint8_t> channel;  // 1-16
  std::optional<uint8_t> number;   // note, controller or program, 0-127
  // Cues: the velocity or controller value. A parameter has its own.
  uint8_t value = 127;
};

// A MIDI Show Control cue. `list` and `cue` are cue numbers in which each
// {index} takes the next INDEX of the WSC address, the list's first.
struct MscTarget {
  uint8_t device_id = midi::kMscAllCall;
  midi::MscFormat format;
  std::string list;  // empty: the device's own
  std::string cue;
};

// One entry of the MIDI output's target map (D-24): which MIDI message a
// WSC cue or parameter becomes.
struct MidiMapping {
  AddressPattern address;
  // Only for messages to this port number; nullopt: to any.
  std::optional<uint8_t> port;
  // CONTROL_CUE, else CONTROL_PARAM.
  bool cue = false;
  // Cues: only this action; nullopt: every action (MSC only).
  std::optional<wsc::CueAction> action;
  std::variant<ChannelTarget, MscTarget> target;
  // Parameters: set when one source at a time may own the parameter.
  std::optional<MidiLoss> on_loss;
};

// The command format of the device family a WSC domain stands for.
midi::MscFormat MscFormatOf(uint8_t domain);

// The target with the indices of the WSC address filled in. VALIDATION_FAILED
// when one is no MIDI channel, number or cue number.
absl::StatusOr<ChannelTarget> Resolve(const ChannelTarget& target,
                                      std::span<const uint16_t> indices);
absl::StatusOr<MscTarget> Resolve(const MscTarget& target,
                                  std::span<const uint16_t> indices);

// The MSC command of a cue action; nullopt for an unknown one. MSC has no
// pause: its STOP halts a cue, which RESUME continues.
std::optional<midi::MscCommand> ToMscCommand(wsc::CueAction action);

// The parameter's value as a MIDI data byte: integers as they are, floats
// from 0 to 1 as 0-127, booleans as 0 or 127. A program takes only integers.
// VALIDATION_FAILED when it does not fit.
absl::StatusOr<uint8_t> ToMidiValue(const wsc::ControlParam& param,
                                    midi::Kind kind);

// The timecode as MTC has it: 60 fps as every second frame at 30.
// VALIDATION_FAILED for another rate or an impossible time.
absl::StatusOr<midi::Timecode> ToMtc(const wsc::StreamTimecode& time);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_MIDI_MIDI_MAP_H_
