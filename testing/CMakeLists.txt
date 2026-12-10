# Fakes shared by unit tests (docs/CODING.org, Testing).
add_library(wsc_testing INTERFACE)
target_include_directories(wsc_testing INTERFACE ${PROJECT_SOURCE_DIR})
target_link_libraries(wsc_testing INTERFACE wsc_codec wsc_codec_testing
  wsc_session_api wsc_usb_dmx_hal
  absl::flat_hash_map absl::statusor absl::synchronization absl::time
  GTest::gtest)

wsc_add_test(fake_clock_test wsc_testing)
