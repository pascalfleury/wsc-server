# Stateless forward routing and the OutputAdapter interface (docs/DATAPATH.org).
add_library(wsc_routing message.h output_adapter.h routed_session.h router.cc
  router.h)
wsc_target_defaults(wsc_routing)
target_link_libraries(wsc_routing PUBLIC wsc_codec wsc_session_api
  wsc_shaping
  absl::flat_hash_map absl::status PRIVATE absl::algorithm_container absl::strings)

wsc_add_test(routed_session_test wsc_routing wsc_testing)
wsc_add_test(router_test wsc_routing)
