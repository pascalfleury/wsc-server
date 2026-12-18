# Output adapters (docs/ADAPTERS.org).
add_library(wsc_outputs
  address_pattern.cc address_pattern.h
  artnet/artnet_adapter.h artnet/artnet_streams.cc artnet/artnet_streams.h
  artnet/artnet_listener.cc artnet/artnet_listener.h
  datagram_sender.h local_networks.cc local_networks.h streams_adapter.h target_map.cc target_map.h udp_sender.cc udp_sender.h
  dmx512/dmx512_adapter.cc dmx512/dmx512_adapter.h
  midi/midi_adapter.h midi/midi_map.cc midi/midi_map.h
  midi/midi_streams.cc midi/midi_streams.h
  osc/osc_adapter.h osc/osc_map.cc osc/osc_map.h
  osc/osc_streams.cc osc/osc_streams.h
  rdm/rdm_adapter.cc rdm/rdm_adapter.h rdm/rdm_devices.cc rdm/rdm_devices.h
  rdm/rdm_port.h rdm/rdm_query.cc rdm/rdm_query.h
  rdm/rdm_transactions.cc rdm/rdm_transactions.h
  rdm/rdmnet_devices.cc rdm/rdmnet_devices.h
  rdm/rdmnet_requests.cc rdm/rdmnet_requests.h
  sacn/sacn_adapter.h
  sacn/sacn_streams.cc sacn/sacn_streams.h
  wsc/wsc_link.cc wsc/wsc_link.h)
wsc_target_defaults(wsc_outputs)
target_link_libraries(wsc_outputs PUBLIC
  wsc_artnet wsc_asio wsc_codec wsc_config wsc_core wsc_e131 wsc_osc wsc_rdm wsc_rdmnet wsc_routing wsc_session_api wsc_sessions wsc_shaping
  wsc_usb_dmx_api
  wsc_metrics wsc_midi absl::any_invocable absl::btree absl::flat_hash_map absl::inlined_vector absl::random_random
  absl::strings
  absl::status absl::statusor absl::time
  PRIVATE absl::algorithm_container absl::log absl::random_distributions)

foreach(test address_pattern_test artnet/artnet_streams_test local_networks_test
    dmx512/dmx512_adapter_test midi/midi_map_test midi/midi_streams_test
    osc/osc_map_test osc/osc_streams_test
    rdm/rdm_adapter_test rdm/rdm_devices_test rdm/rdm_query_test rdm/rdm_transactions_test
    rdm/rdmnet_devices_test rdm/rdmnet_requests_test sacn/sacn_streams_test
    sacn/sacn_adapter_test target_map_test)
  cmake_path(GET test FILENAME name)
  add_executable(${name} ${test}.cc)
  set(test ${name})
  wsc_target_defaults(${test})
  target_link_libraries(${test} PRIVATE wsc_outputs wsc_testing
    GTest::gmock_main)
  gtest_discover_tests(${test})
endforeach()
