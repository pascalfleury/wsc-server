# wsc-load: many universes at 44 Hz through a running server (N-03).
add_executable(wsc-load main.cc)
wsc_target_defaults(wsc-load)
target_link_libraries(wsc-load PRIVATE
  wsc_asio wsc_codec wsc_e131 wsc_platform wsc_sessions LibDataChannel::LibDataChannel
  absl::algorithm_container absl::flags absl::flags_parse absl::flags_usage
  absl::status absl::statusor absl::str_format absl::strings
  absl::synchronization absl::time)
