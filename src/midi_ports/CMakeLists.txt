# The MIDI ports of the computer (D-43). Only midi_system.cc sees libremidi;
# it needs exceptions and lets none out.
find_package(libremidi CONFIG REQUIRED)
add_library(wsc_midi_system midi_system.cc midi_system.h)
wsc_target_defaults(wsc_midi_system EXCEPTIONS)
target_link_libraries(wsc_midi_system PUBLIC absl::any_invocable absl::status absl::statusor
  PRIVATE absl::core_headers absl::log absl::strings absl::synchronization
  libremidi)

add_library(wsc_midi_ports midi_ports.cc midi_ports.h)
wsc_target_defaults(wsc_midi_ports)
target_link_libraries(wsc_midi_ports PUBLIC wsc_midi wsc_midi_system
  absl::any_invocable absl::status absl::statusor absl::synchronization
  PRIVATE wsc_codec absl::log absl::strings absl::time)

wsc_add_test(midi_ports_test wsc_midi_ports wsc_codec absl::time)
wsc_add_test(midi_system_test wsc_midi_system)
