# Low-level value types and services with no I/O module dependencies.
add_library(wsc_core
  atomic_file.cc atomic_file.h identity.cc identity.h uuid.cc uuid.h)
wsc_target_defaults(wsc_core)
target_link_libraries(wsc_core PUBLIC
  absl::random_bit_gen_ref absl::random_random absl::status absl::statusor
  absl::strings absl::time
  PRIVATE absl::algorithm_container absl::check cppitertools::cppitertools
  OpenSSL::Crypto)

# The version, regenerated at each build so that it names the commit.
add_custom_target(wsc_version_source
  BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/version.cc
  COMMAND ${CMAKE_COMMAND} -DVERSION=${PROJECT_VERSION}
    -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
    -DOUT=${CMAKE_CURRENT_BINARY_DIR}/version.cc
    -P ${PROJECT_SOURCE_DIR}/cmake/WriteVersion.cmake
  VERBATIM)
add_library(wsc_version ${CMAKE_CURRENT_BINARY_DIR}/version.cc version.h)
wsc_target_defaults(wsc_version)
add_dependencies(wsc_version wsc_version_source)

# The application object: the only target that may depend on every module.
add_library(wsc_app app.cc app.h feedback_settings.cc feedback_settings.h
  info.cc info.h midi_settings.cc midi_settings.h
  osc_settings.cc osc_settings.h
  settings.cc settings.h target_map_settings.cc target_map_settings.h)
wsc_target_defaults(wsc_app)
target_link_libraries(wsc_app PUBLIC wsc_api wsc_config wsc_core wsc_discovery wsc_outputs
  wsc_feedback wsc_midi_ports wsc_peers
  wsc_sessions wsc_shaping wsc_translators wsc_usb_dmx absl::status
  absl::statusor absl::synchronization
  PRIVATE wsc_artnet wsc_asio wsc_codec wsc_e131 wsc_memory wsc_midi wsc_osc wsc_platform
  wsc_routing wsc_usb_dmx_backend wsc_version
  absl::log absl::memory absl::random_random absl::strings
  absl::synchronization absl::time)

wsc_add_test(atomic_file_test wsc_core)
wsc_add_test(uuid_test wsc_core)
wsc_add_test(identity_test wsc_core)
wsc_add_test(app_test wsc_app)
wsc_add_test(info_test wsc_app)
