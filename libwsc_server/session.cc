#include "libwsc_server/session.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc/wsc_constants.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/packet_handler.h"
#include "libwsc_server/utf8.h"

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

// Whether the query is for a device or its adapter, not for the session.
bool GoesToHandler(const wsc::Header& header, wsc::QueryType type) {
  return (header.flags & wsc::flags::kGateway) != 0 &&
         (type == wsc::QueryType::kDiscover ||
          type == wsc::QueryType::kRdmGet || type == wsc::QueryType::kRdmSet);
}

}  // namespace

Session::Session(SessionTransport& transport,
                 std::unique_ptr<PacketHandler> handler, const Clock& clock)
    : transport_(transport),
      handler_(std::move(handler)),
      clock_(clock),
      last_received_(clock.Now()) {}

void Session::Start(const std::weak_ptr<FeedbackSink>& feedback) {
  if (handler_) handler_->OnStart(feedback);
}

void Session::SendFeedback(std::string_view json) {
  if (handler_) SendJson(0, json);
}

void Session::OnFrame(std::shared_ptr<const Frame> frame,
                      std::weak_ptr<ReplySink> reply) {
  if (!handler_) return;
  last_received_ = clock_.Now();
  ReceivedPacket received{
      .frame = std::move(frame), .packet = {}, .reply = std::move(reply)};
  const std::span<const uint8_t> bytes = received.frame->bytes();

  absl::StatusOr<wsc::Packet> packet = wsc::Decode(bytes);
  if (!packet.ok()) {
    if (!wsc::IsDrop(packet.status())) {
      SendError(RawId(bytes), packet.status());
    }
    return;
  }
  received.packet = *std::move(packet);
  Handle(std::move(received));
}

std::optional<uint32_t> Session::RefusedId(std::span<const uint8_t> bytes) {
  const absl::StatusOr<wsc::Packet> packet = wsc::Decode(bytes);
  if (!packet.ok()) {
    if (wsc::IsDrop(packet.status())) return std::nullopt;
    return RawId(bytes);
  }
  if (std::holds_alternative<wsc::StateAnswer>(packet->body) ||
      std::holds_alternative<wsc::StateError>(packet->body)) {
    return std::nullopt;  // answering would answer an answer
  }
  // The latest value of a state counts; the next update supersedes this one
  // (DATAPATH.org, Exhaustion policy), unless the sender waits for an ACK.
  const bool state =
      std::holds_alternative<wsc::StreamChannels>(packet->body) ||
      std::holds_alternative<wsc::StreamTimecode>(packet->body) ||
      std::holds_alternative<wsc::ControlParam>(packet->body);
  if (state && (packet->header.flags & wsc::flags::kAck) == 0) {
    return std::nullopt;
  }
  return packet->header.id;
}

void Session::OnRefused(uint32_t id, const absl::Status& status) {
  if (!handler_) return;
  last_received_ = clock_.Now();
  SendError(id, status);
}

void Session::Handle(ReceivedPacket received) {
  const wsc::Packet& packet = received.packet;
  const uint32_t id = packet.header.id;
  if (const auto* query = std::get_if<wsc::StateQuery>(&packet.body);
      query != nullptr && !GoesToHandler(packet.header, query->type)) {
    if (query->type != wsc::QueryType::kKeepalive) {
      SendAnswer(id, wsc::AnswerStatus::kNotSupported);
    } else if (const std::string info = handler_->KeepaliveInfo();
               info.empty()) {
      SendAnswer(id, wsc::AnswerStatus::kSuccess);
    } else {
      SendJson(id, info);
    }
    return;
  }
  if (std::holds_alternative<wsc::StateAnswer>(packet.body) ||
      std::holds_alternative<wsc::StateError>(packet.body)) {
    return;  // nothing of ours is waiting for answers yet
  }
  // On success the handler reports later, through OnResult() or OnAnswer().
  if (absl::Status status = handler_->OnPacket(std::move(received));
      !status.ok()) {
    SendError(id, status);
  }
}

void Session::OnResult(const wsc::Header& header, const absl::Status& status) {
  if (!handler_) return;
  if (!status.ok()) {
    SendError(header.id, status);
  } else if ((header.flags & wsc::flags::kAck) != 0) {
    SendAnswer(header.id, wsc::AnswerStatus::kSuccess);
  }
}

void Session::OnAnswer(const wsc::Header& header, const QueryAnswer& answer) {
  if (!handler_) return;
  SendData({.query_id = header.id,
            .status = answer.status,
            .format = answer.format,
            .data = answer.data});
}

bool Session::CloseIfTimedOut() {
  if (!handler_ || clock_.Now() - last_received_ <= kTimeout) return false;
  End();
  transport_.Close();
  return true;
}

void Session::End() { handler_.reset(); }

void Session::SendAnswer(uint32_t query_id, wsc::AnswerStatus status) {
  SendPacket({.flags = 0, .id = NextId()},
             wsc::StateAnswer{.query_id = query_id,
                              .status = status,
                              .format = wsc::AnswerFormat::kRaw,
                              .data = {}},
             out_);
}

void Session::SendJson(uint32_t query_id, std::string_view json) {
  SendData({.query_id = query_id,
            .status = wsc::AnswerStatus::kSuccess,
            .format = wsc::AnswerFormat::kJson,
            .data = std::span(reinterpret_cast<const uint8_t*>(json.data()),
                              json.size())});
}

void Session::SendData(const wsc::StateAnswer& answer) {
  // The header, and the answer's fields before its data.
  constexpr size_t kOverhead = wsc::kHeaderSize + 16;
  std::vector<uint8_t> buffer(answer.data.size() + kOverhead);
  SendPacket({.flags = 0, .id = NextId()}, answer, buffer);
}

void Session::SendError(uint32_t offending_id, const absl::Status& status) {
  const wsc::ErrorCode code =
      wsc::GetErrorCode(status).value_or(wsc::ErrorCode::kValidationFailed);
  const std::string_view message = CutUtf8(status.message(), kMaxErrorMessage);
  // Spec 07: the STATE_ERROR id is the offending packet's id when known.
  SendPacket({.flags = 0, .id = offending_id != 0 ? offending_id : NextId()},
             wsc::StateError{.code = code, .message = message, .context = "{}"},
             out_);
}

void Session::SendPacket(wsc::Header header, const wsc::Body& body,
                         std::span<uint8_t> buffer) {
  const absl::StatusOr<size_t> size = wsc::Encode(
      {.header = header, .transport = std::nullopt, .body = body}, buffer);
  if (!size.ok()) {
    LOG(ERROR) << "session: cannot encode a packet: " << size.status();
    return;
  }
  transport_.Send(buffer.first(*size));
}

uint32_t Session::NextId() {
  last_id_ = last_id_ == 0xFFFFFFFF ? 1 : last_id_ + 1;
  return last_id_;
}

}  // namespace wsc_server
