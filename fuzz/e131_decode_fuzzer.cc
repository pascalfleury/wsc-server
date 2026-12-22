// libFuzzer target for e131::Decode, which parses untrusted network input
// (the E1.31 input). Property: no crash, and a data packet's slots lie
// inside the datagram.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <variant>

#include "src/e131/e131.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const std::span<const uint8_t> bytes(data, size);
  const auto packet = wsc_server::e131::Decode(bytes);
  if (!packet.ok()) return 0;
  if (const auto* p = std::get_if<wsc_server::e131::DataPacket>(&*packet)) {
    if (p->slots.data() + p->slots.size() != data + size) std::abort();
  }
  if (const auto* p =
          std::get_if<wsc_server::e131::DiscoveryPacket>(&*packet)) {
    if (p->universes.size() > wsc_server::e131::kMaxUniversesPerPage) {
      std::abort();
    }
  }
  return 0;
}
