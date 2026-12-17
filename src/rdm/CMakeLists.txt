# RDM messages (ANSI E1.20) through ETC's library, for the RDM module.
add_library(wsc_rdm discovery.cc discovery.h rdm.cc rdm.h)
wsc_target_defaults(wsc_rdm)
target_link_libraries(wsc_rdm PUBLIC absl::status absl::statusor
  PRIVATE absl::strings etc-rdm::rdm)

wsc_add_test(discovery_test wsc_rdm etc-rdm::rdm)
wsc_add_test(rdm_test wsc_rdm etc-rdm::rdm)
