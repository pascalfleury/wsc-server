// libFuzzer target for artnet::Decode, which parses untrusted network
// input (the Art-Net listener). Property: no crash.

#include <cstddef>
#include <cstdint>
#include <span>

#include "src/artnet/artnet.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  (void)wsc_server::artnet::Decode(std::span<const uint8_t>(data, size));
  return 0;
}
