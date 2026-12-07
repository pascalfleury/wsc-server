#include "src/sessions/session.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc/wsc_constants.h"
#include "src/memory/frame.h"
#include "src/routing/message.h"

namespace wsc_server {
namespace {

constexpr size_t kMaxErrorMessage = 200;

// The id field of a packet that failed to decode, 0 when unreadable.
uint32_t RawId(std::span<const uint8_t> bytes) {
  if (bytes.size() < wsc::kHeaderSize) return 0;
  uint32_t id = 0;
  for (const uint8_t b : bytes.subspan(wsc::kIdOffset, 4)) id = (id << 8) | b;
  return id;
}

}  // namespace

Session::Session(SessionTransport& transport, const Router& router,
                 const Clock& clock)
    : transport_(transport),
      router_(router),
      clock_(clock),
      source_(router.AddSource()),
      last_received_(clock.Now()) {}

void Session::OnFrame(std::shared_ptr<const Frame> frame,
                      std::weak_ptr<ReplySink> reply) {
  if (closed_) return;
  last_received_ = clock_.Now();
  Message message{.frame = std::move(frame),
                  .packet = {},
                  .reply = std::move(reply),
                  .source = source_};
  const std::span<const uint8_t> bytes = message.frame->bytes();

  absl::StatusOr<wsc::Packet> packet = wsc::Decode(bytes);
  if (!packet.ok()) {
    if (!wsc::IsDrop(packet.status())) {
      SendError(RawId(bytes), packet.status());
    }
    return;
  }
  message.packet = *std::move(packet);
  Handle(std::move(message));
}

void Session::Handle(Message message) {
  const wsc::Packet& packet = message.packet;
  const uint32_t id = packet.header.id;
  if (const auto* query = std::get_if<wsc::StateQuery>(&packet.body)) {
    SendAnswer(id, query->type == wsc::QueryType::kKeepalive
                       ? wsc::AnswerStatus::kSuccess
                       : wsc::AnswerStatus::kNotSupported);
    return;
  }
  if (std::holds_alternative<wsc::StateAnswer>(packet.body) ||
      std::holds_alternative<wsc::StateError>(packet.body)) {
    return;  // nothing of ours is waiting for answers yet
  }
  // On success the adapter reports later, through OnResult().
  if (absl::Status status = router_.Route(std::move(message)); !status.ok()) {
    SendError(id, status);
  }
}

void Session::OnResult(const wsc::Header& header, const absl::Status& status) {
  if (closed_) return;
  if (!status.ok()) {
    SendError(header.id, status);
  } else if ((header.flags & wsc::flags::kAck) != 0) {
    SendAnswer(header.id, wsc::AnswerStatus::kSuccess);
  }
}

bool Session::CloseIfTimedOut() {
  if (closed_ || clock_.Now() - last_received_ <= kTimeout) return false;
  End();
  transport_.Close();
  return true;
}

void Session::End() {
  if (closed_) return;
  closed_ = true;
  router_.RemoveSource(source_);
}

void Session::SendAnswer(uint32_t query_id, wsc::AnswerStatus status) {
  SendPacket({.flags = 0, .id = NextId()},
             wsc::StateAnswer{.query_id = query_id,
                              .status = status,
                              .format = wsc::AnswerFormat::kRaw,
                              .data = {}});
}

void Session::SendError(uint32_t offending_id, const absl::Status& status) {
  const wsc::ErrorCode code =
      wsc::GetErrorCode(status).value_or(wsc::ErrorCode::kValidationFailed);
  const std::string_view message = status.message().substr(0, kMaxErrorMessage);
  // Spec 07: the STATE_ERROR id is the offending packet's id when known.
  SendPacket(
      {.flags = 0, .id = offending_id != 0 ? offending_id : NextId()},
      wsc::StateError{.code = code, .message = message, .context = "{}"});
}

void Session::SendPacket(wsc::Header header, const wsc::Body& body) {
  const absl::StatusOr<size_t> size = wsc::Encode(
      {.header = header, .transport = std::nullopt, .body = body}, out_);
  if (!size.ok()) {
    LOG(ERROR) << "session: cannot encode a reply: " << size.status();
    return;
  }
  transport_.Send(std::span(out_).first(*size));
}

uint32_t Session::NextId() {
  last_id_ = last_id_ == 0xFFFFFFFF ? 1 : last_id_ + 1;
  return last_id_;
}

}  // namespace wsc_server
