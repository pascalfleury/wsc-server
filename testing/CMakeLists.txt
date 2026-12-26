# Fakes shared by unit tests (docs/CODING.org, Testing).
add_library(wsc_testing INTERFACE)
target_include_directories(wsc_testing INTERFACE ${PROJECT_SOURCE_DIR})
target_link_libraries(wsc_testing INTERFACE wsc_codec wsc_server_testing
  wsc_session_api wsc_usb_dmx_hal wsc_midi
  absl::core_headers absl::flat_hash_map absl::log_entry absl::log_sink
  absl::log_sink_registry absl::statusor absl::synchronization absl::time
  GTest::gtest)
