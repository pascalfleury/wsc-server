# Wire formats of USB DMX widgets: pure encoders and parsers.
add_library(wsc_usb_dmx_codec
  enttec_pro.cc enttec_pro.h open_dmx.cc open_dmx.h)
wsc_target_defaults(wsc_usb_dmx_codec)
target_link_libraries(wsc_usb_dmx_codec PUBLIC absl::status absl::statusor
  absl::time PRIVATE absl::strings)

wsc_add_test(enttec_pro_test wsc_usb_dmx_codec)
wsc_add_test(open_dmx_test wsc_usb_dmx_codec)
