// libFuzzer target for osc::Decode, which parses untrusted network input (the
// OSC input). Property: no crash, and every address begins with "/".

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

#include "src/osc/osc.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  wsc_server::osc::Decode(std::span(data, size),
                          [](const wsc_server::osc::Message& message) {
                            if (!message.address.starts_with('/')) std::abort();
                          });
  return 0;
}
