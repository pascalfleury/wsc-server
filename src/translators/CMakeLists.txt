# Input translators (docs/ADAPTERS.org): the E1.31 input so far.
add_library(wsc_translators
  sacn/sacn_input.cc sacn/sacn_input.h sacn/sacn_receiver.cc
  sacn/sacn_receiver.h sacn/sacn_to_wsc.cc sacn/sacn_to_wsc.h)
wsc_target_defaults(wsc_translators)
target_link_libraries(wsc_translators PUBLIC
  wsc_asio wsc_codec wsc_core wsc_e131 wsc_memory wsc_routing
  wsc_session_api wsc_shaping
  absl::flat_hash_map absl::flat_hash_set absl::status absl::statusor
  absl::time
  PRIVATE absl::log absl::strings)

foreach(test sacn_receiver_test sacn_to_wsc_test)
  add_executable(${test} sacn/${test}.cc)
  wsc_target_defaults(${test})
  target_link_libraries(${test} PRIVATE wsc_translators wsc_testing
    GTest::gmock_main)
  gtest_discover_tests(${test})
endforeach()
