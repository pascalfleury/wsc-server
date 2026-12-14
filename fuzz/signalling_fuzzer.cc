// libFuzzer target for the WebRTC signalling text any client can send on
// /ws (spec 06), and the answers built from what it carries. Property: no
// crash; the JSON library aborts on misuse (JSON_NOEXCEPTION).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>

#include "absl/status/statusor.h"
#include "libwsc_server/signalling.h"

namespace signalling = wsc_server::signalling;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const absl::StatusOr<std::optional<signalling::Message>> message =
      signalling::Parse({reinterpret_cast<const char*>(data), size});
  if (!message.ok()) return 0;
  const std::optional<signalling::Message>& signal = *message;
  if (!signal.has_value()) return 0;
  if (const auto* offer = std::get_if<signalling::Offer>(&*signal)) {
    (void)signalling::AnswerJson("answer", offer->sdp);
  } else {
    const auto& candidate = std::get<signalling::Candidate>(*signal);
    (void)signalling::CandidateJson(candidate.candidate, candidate.mid);
  }
  return 0;
}
