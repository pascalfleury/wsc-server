# OSC 1.0 message codec, for the OSC output and input.
add_library(wsc_osc osc.cc osc.h)
wsc_target_defaults(wsc_osc)
target_link_libraries(wsc_osc PUBLIC absl::function_ref PRIVATE wsc_codec)

wsc_add_test(osc_test wsc_osc)
