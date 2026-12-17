// libFuzzer target for rdm::DecodeResponse and DecodeBranchAnswer, which parse
// what RDM devices send. The checksum is put right first: it would stop nearly
// every input. Property: no crash, and the data lies inside the message.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "absl/status/statusor.h"
#include "src/rdm/rdm.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  std::vector<uint8_t> message(data, data + size);
  (void)wsc_server::rdm::DecodeBranchAnswer(message);
  if (size >= 2) {
    unsigned sum = 0xCC;
    for (size_t i = 0; i + 2 < size; ++i) sum += message[i];
    message[size - 2] = static_cast<uint8_t>(sum >> 8);
    message[size - 1] = static_cast<uint8_t>(sum & 0xFF);
  }
  const absl::StatusOr<wsc_server::rdm::Response> response =
      wsc_server::rdm::DecodeResponse(message);
  if (response.ok() && !response->data.empty() &&
      (response->data.data() < message.data() ||
       response->data.data() + response->data.size() >
           message.data() + message.size())) {
    std::abort();
  }
  return 0;
}
