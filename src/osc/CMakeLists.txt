# OSC 1.0 message codec, for the OSC output.
add_library(wsc_osc osc.cc osc.h)
wsc_target_defaults(wsc_osc)

wsc_add_test(osc_test wsc_osc)
