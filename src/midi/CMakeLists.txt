# MIDI 1.0 messages, with MIDI Show Control and MIDI Time Code.
add_library(wsc_midi midi.cc midi.h midi_sender.h)
wsc_target_defaults(wsc_midi)
target_link_libraries(wsc_midi PUBLIC absl::status)

wsc_add_test(midi_test wsc_midi)
