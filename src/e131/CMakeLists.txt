# E1.31 (sACN) packet codec, shared by the sACN output and input.
add_library(wsc_e131 e131.cc e131.h)
wsc_target_defaults(wsc_e131)
target_link_libraries(wsc_e131 PUBLIC wsc_core wsc_platform absl::status absl::statusor
  PRIVATE wsc_codec absl::strings)

wsc_add_test(e131_test wsc_e131)
