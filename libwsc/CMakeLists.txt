# WSC codec: encode/decode/validate, no I/O (docs/CODEC.org).
add_library(wsc_codec
  address.cc address.h error.cc error.h packet.cc packet.h status_macros.h transport.cc
  transport.h types.h validate.cc validate.h wire.h wsc_constants.h)
wsc_target_defaults(wsc_codec)
target_link_libraries(wsc_codec PUBLIC
  absl::inlined_vector absl::status absl::statusor
  PRIVATE absl::algorithm_container absl::cord absl::strings)

# Encoded WSC packets for tests.
add_library(wsc_codec_testing INTERFACE testing/packets.h)
target_link_libraries(wsc_codec_testing INTERFACE wsc_codec absl::statusor
  GTest::gtest)

wsc_add_test(address_test wsc_codec)
wsc_add_test(packet_test wsc_codec wsc_codec_testing)
wsc_add_test(transport_test wsc_codec)
wsc_add_test(validate_test wsc_codec)
