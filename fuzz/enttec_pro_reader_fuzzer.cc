// libFuzzer target: ProReader parses bytes from a USB widget, which may send
// anything (D-30). Run: enttec_pro_reader_fuzzer <corpus> fuzz/enttec_pro_seeds
#include <cstddef>
#include <cstdint>
#include <span>

#include "src/usb_dmx/codec/enttec_pro.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  wsc_server::usb_dmx::pro::ProReader reader;
  // Feed in two chunks, so that split messages are covered too.
  const std::span<const uint8_t> bytes(data, size);
  reader.Append(bytes.first(size / 2));
  while (reader.Next()) {
  }
  reader.Append(bytes.subspan(size / 2));
  while (reader.Next()) {
  }
  return 0;
}
