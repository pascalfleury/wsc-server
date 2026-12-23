# Art-Net 4 packet codec, for the Art-Net output and its listener.
add_library(wsc_artnet artnet.cc artnet.h)
wsc_target_defaults(wsc_artnet)
target_link_libraries(wsc_artnet PUBLIC wsc_platform absl::status absl::statusor
  PRIVATE wsc_codec absl::strings)

wsc_add_test(artnet_test wsc_artnet)
