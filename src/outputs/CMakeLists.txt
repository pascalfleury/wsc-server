# Output adapters (docs/ADAPTERS.org).
add_library(wsc_outputs
  datagram_sender.h streams_adapter.h udp_sender.cc udp_sender.h
  dmx512/dmx512_adapter.cc dmx512/dmx512_adapter.h
  sacn/sacn_adapter.h
  sacn/sacn_streams.cc sacn/sacn_streams.h)
wsc_target_defaults(wsc_outputs)
target_link_libraries(wsc_outputs PUBLIC
  wsc_asio wsc_codec wsc_core wsc_e131 wsc_routing wsc_session_api wsc_shaping
  wsc_usb_dmx_api
  absl::any_invocable absl::flat_hash_map
  absl::status absl::statusor absl::time
  PRIVATE absl::log absl::strings)

foreach(test dmx512/dmx512_adapter_test sacn/sacn_streams_test
    sacn/sacn_adapter_test)
  cmake_path(GET test FILENAME name)
  add_executable(${name} ${test}.cc)
  set(test ${name})
  wsc_target_defaults(${test})
  target_link_libraries(${test} PRIVATE wsc_outputs wsc_testing
    GTest::gmock_main)
  gtest_discover_tests(${test})
endforeach()
