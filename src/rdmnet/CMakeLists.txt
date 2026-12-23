# The controller of RDMnet (ANSI E1.33) through ETC's library, and the search
# for its Broker.
add_library(wsc_rdmnet broker_finder.cc broker_finder.h controller.cc
  controller.h link.cc link.h)
wsc_target_defaults(wsc_rdmnet)
target_link_libraries(wsc_rdmnet PUBLIC wsc_asio wsc_core wsc_discovery wsc_platform wsc_rdm wsc_value
  absl::any_invocable absl::status absl::statusor
  PRIVATE absl::log absl::strings etc-rdm::rdmnet)

wsc_add_test(broker_finder_test wsc_rdmnet)
