# Input translators (docs/ADAPTERS.org): the E1.31 input, and the MIDI and
# OSC feedback.
add_library(wsc_translators
  midi/midi_to_wsc.cc midi/midi_to_wsc.h
  osc/osc_input.cc osc/osc_input.h osc/osc_to_wsc.cc osc/osc_to_wsc.h
  sacn/sacn_input.cc sacn/sacn_input.h sacn/sacn_receiver.cc
  sacn/sacn_receiver.h sacn/sacn_to_wsc.cc sacn/sacn_to_wsc.h)
wsc_target_defaults(wsc_translators)
target_link_libraries(wsc_translators PUBLIC
  wsc_asio wsc_codec wsc_core wsc_e131 wsc_feedback wsc_memory wsc_midi
  wsc_osc wsc_output_midi wsc_output_osc wsc_outputs wsc_platform wsc_routing
  wsc_session_api wsc_shaping wsc_value
  absl::any_invocable absl::flat_hash_map absl::flat_hash_set absl::status absl::statusor
  absl::time
  PRIVATE wsc_artnet absl::log absl::strings)

foreach(path midi/midi_to_wsc_test osc/osc_input_test osc/osc_to_wsc_test
    sacn/sacn_receiver_test sacn/sacn_to_wsc_test)
  cmake_path(GET path FILENAME test)
  add_executable(${test} ${path}.cc)
  wsc_target_defaults(${test})
  target_link_libraries(${test} PRIVATE wsc_translators wsc_testing
    GTest::gmock_main)
  gtest_discover_tests(${test})
endforeach()
