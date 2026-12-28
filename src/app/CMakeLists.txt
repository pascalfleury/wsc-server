# The application object: the only target that may depend on every module.
add_library(wsc_app app.cc app.h feedback_settings.cc feedback_settings.h
  info.cc info.h info_schema.cc info_schema.h lock_file.cc lock_file.h midi_settings.cc midi_settings.h
  osc_settings.cc osc_settings.h
  settings.cc settings.h target_map_settings.cc target_map_settings.h
  universe_settings.cc universe_settings.h)
wsc_target_defaults(wsc_app)
target_link_libraries(wsc_app PUBLIC wsc_api wsc_config wsc_core wsc_discovery wsc_outputs
  wsc_feedback wsc_midi_ports wsc_peers
  wsc_output_artnet wsc_output_dmx512 wsc_output_midi wsc_output_osc
  wsc_output_rdm wsc_output_sacn wsc_output_wsc
  wsc_platform wsc_sessions wsc_shaping wsc_translators wsc_usb_dmx absl::status
  absl::statusor absl::synchronization
  PRIVATE wsc_artnet wsc_asio wsc_codec wsc_e131 wsc_memory wsc_midi wsc_osc
  wsc_routing wsc_usb_dmx_backend wsc_version
  absl::cleanup absl::log absl::memory absl::random_random absl::strings
  absl::synchronization absl::time)

wsc_add_test(app_test wsc_app wsc_asio wsc_codec wsc_testing absl::synchronization)
wsc_add_test(info_test wsc_app)
wsc_add_test(lock_file_test wsc_app)
wsc_add_test(universe_settings_test wsc_app)
