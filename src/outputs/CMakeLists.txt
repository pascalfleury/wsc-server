# Output adapters (docs/ADAPTERS.org): what the outputs share in wsc_outputs,
# and one package per protocol.
add_library(wsc_outputs
  datagram_sender.h device_table.cc device_table.h local_networks.cc local_networks.h
  multicast_receiver.cc multicast_receiver.h
  network_interfaces.cc network_interfaces.h packet_ports.cc packet_ports.h
  streams_adapter.h
  target_map.cc target_map.h timecode.cc timecode.h udp_sender.cc udp_sender.h)
wsc_target_defaults(wsc_outputs)
target_link_libraries(wsc_outputs PUBLIC
  wsc_asio wsc_codec wsc_common wsc_metrics wsc_midi wsc_platform wsc_routing
  wsc_session_api wsc_shaping wsc_usb_dmx_api wsc_value
  absl::any_invocable absl::btree absl::flat_hash_map absl::inlined_vector
  absl::random_random absl::strings absl::status absl::statusor
  absl::synchronization absl::time
  PRIVATE absl::algorithm_container absl::log absl::random_distributions)

# wsc_output_<name>(<sources> LINKS <libraries>)
function(wsc_output name)
  cmake_parse_arguments(arg "" "" "LINKS" ${ARGN})
  add_library(wsc_output_${name} ${arg_UNPARSED_ARGUMENTS})
  wsc_target_defaults(wsc_output_${name})
  target_link_libraries(wsc_output_${name} PUBLIC wsc_outputs ${arg_LINKS}
    PRIVATE absl::algorithm_container absl::log absl::random_distributions)
endfunction()

wsc_output(artnet artnet/artnet_adapter.h artnet/artnet_streams.cc
  artnet/artnet_streams.h artnet/artnet_listener.cc artnet/artnet_listener.h
  LINKS wsc_artnet)
wsc_output(sacn sacn/sacn_adapter.h sacn/sacn_discovery.cc
  sacn/sacn_discovery.h sacn/sacn_sources.cc sacn/sacn_sources.h
  sacn/sacn_streams.cc sacn/sacn_streams.h
  LINKS wsc_core wsc_e131)
wsc_output(dmx512 dmx512/dmx512_adapter.h dmx512/dmx512_streams.cc
  dmx512/dmx512_streams.h
  LINKS wsc_usb_dmx_api)
wsc_output(midi midi/midi_adapter.h midi/midi_map.cc midi/midi_map.h
  midi/midi_streams.cc midi/midi_streams.h
  LINKS wsc_midi)
find_package(httplib CONFIG REQUIRED)
wsc_output(osc osc/osc_adapter.h osc/osc_devices.cc osc/osc_devices.h
  osc/osc_map.cc osc/osc_map.h osc/osc_query.cc osc/osc_query.h
  osc/osc_streams.cc osc/osc_streams.h
  LINKS wsc_discovery wsc_osc)
target_compile_definitions(wsc_output_osc PRIVATE CPPHTTPLIB_NO_EXCEPTIONS)
target_link_libraries(wsc_output_osc PRIVATE httplib::httplib)
wsc_output(rdm rdm/artnet_rdm.cc rdm/artnet_rdm.h
  rdm/rdm_adapter.cc rdm/rdm_adapter.h rdm/rdm_devices.cc
  rdm/rdm_devices.h rdm/rdm_port.h rdm/rdm_query.cc rdm/rdm_query.h
  rdm/rdm_transactions.cc rdm/rdm_transactions.h rdm/rdm_transport.h
  rdm/rdmnet_devices.cc rdm/rdmnet_devices.h
  rdm/rdmnet_rdm.cc rdm/rdmnet_rdm.h
  rdm/rdmnet_requests.cc rdm/rdmnet_requests.h
  rdm/usb_rdm.cc rdm/usb_rdm.h
  LINKS wsc_artnet wsc_core wsc_rdm wsc_rdmnet wsc_usb_dmx_api)
wsc_output(wsc wsc/wsc_link.cc wsc/wsc_link.h LINKS wsc_sessions)

# <test> <library>: each test of a package, next to its code.
foreach(pair device_table_test:wsc_outputs local_networks_test:wsc_outputs
    multicast_receiver_test:wsc_outputs
    network_interfaces_test:wsc_outputs target_map_test:wsc_outputs
    streams_adapter_test:wsc_outputs timecode_test:wsc_outputs
    artnet/artnet_streams_test:wsc_output_artnet
    dmx512/dmx512_adapter_test:wsc_output_dmx512
    midi/midi_map_test:wsc_output_midi midi/midi_streams_test:wsc_output_midi
    osc/osc_map_test:wsc_output_osc osc/osc_query_test:wsc_output_osc
    osc/osc_streams_test:wsc_output_osc
    rdm/rdm_adapter_test:wsc_output_rdm rdm/rdm_devices_test:wsc_output_rdm
    rdm/rdm_query_test:wsc_output_rdm rdm/rdm_transactions_test:wsc_output_rdm
    rdm/rdmnet_devices_test:wsc_output_rdm
    rdm/rdmnet_requests_test:wsc_output_rdm
    sacn/sacn_sources_test:wsc_output_sacn
    sacn/sacn_streams_test:wsc_output_sacn
    sacn/sacn_adapter_test:wsc_output_sacn)
  string(REPLACE ":" ";" pair "${pair}")
  list(GET pair 0 path)
  list(GET pair 1 library)
  cmake_path(GET path FILENAME test)
  add_executable(${test} ${path}.cc)
  wsc_target_defaults(${test})
  target_link_libraries(${test} PRIVATE ${library} wsc_testing
    GTest::gmock_main)
  gtest_discover_tests(${test})
endforeach()
