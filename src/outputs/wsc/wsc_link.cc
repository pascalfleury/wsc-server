#include "src/outputs/wsc/wsc_link.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/packet_handler.h"
#include "libwsc_server/ws_client.h"
#include "src/routing/message.h"
#include "src/shaping/source_id.h"

namespace wsc_server {
namespace {

absl::Status NoRoute(std::string_view why) {
  return wsc::Error(wsc::ErrorCode::kNoRoute, why);
}

// A packet id on the link: 1, 2, ... (spec 02: never 0).
uint32_t NextId(uint32_t& last) {
  last = last == UINT32_MAX ? 1 : last + 1;
  return last;
}

}  // namespace

WscLink::WscLink(const asio::any_io_executor& executor, const Clock& clock,
                 Options options, Metrics& metrics)
    : strand_(asio::make_strand(executor)),
      timer_(strand_, [this] { Tick(); }),
      clock_(clock),
      options_(std::move(options)),
      what_(options_.peer ? "peer" : "next hop"),
      url_(options_.url),
      sent_(metrics.At({"outputs", "wsc", "sent"})),
      replies_(metrics.At({"outputs", "wsc", "replies"})),
      dropped_(metrics.At({"outputs", "wsc", "dropped"})) {}

void WscLink::SetUrl(std::string url) {
  asio::post(strand_, [this, url = std::move(url)] { url_ = url; });
}

void WscLink::Submit(Message message) {
  asio::post(strand_, [this, message = std::move(message)] { Send(message); });
}

void WscLink::RemoveSource(SourceId source) {
  asio::post(strand_, [this, source] { sessions_.erase(source); });
}

void WscLink::Send(const Message& message) {
  const absl::Time now = clock_.Now();
  const wsc::Packet& packet = message.packet;
  Pending pending{.reply = message.reply,
                  .header = packet.header,
                  .query = std::holds_alternative<wsc::StateQuery>(packet.body),
                  .wants_reply = false,
                  .deadline = now + kReplyWait};
  pending.wants_reply =
      pending.query || (packet.header.flags & wsc::flags::kAck) != 0;

  Session& session = sessions_[message.source];
  if (session.socket == nullptr &&
      (now < session.retry_after ||
       !Connect(message.source, session, message))) {
    dropped_.Add();
    GiveUp(pending, absl::StrCat(what_, " not connected"));
    return;
  }
  if (message.frame == nullptr) {
    Report(message, NoRoute("nothing to pass on"));
    return;
  }
  if (session.open && !session.socket->Ready()) {
    dropped_.Add();
    GiveUp(pending, absl::StrCat(what_, " too slow"));
    return;
  }
  std::vector<uint8_t> bytes(message.frame->bytes().size());
  wsc::Packet copy = packet;
  copy.header.id = NextId(session.last_id);
  const absl::StatusOr<size_t> size = wsc::Encode(copy, bytes);
  if (!size.ok()) {
    Report(message, size.status());
    return;
  }
  bytes.resize(*size);
  if (!session.open) {
    if (session.waiting.size() >= kMaxWaiting) {
      dropped_.Add();
      GiveUp(pending, absl::StrCat(what_, " not connected"));
      return;
    }
    session.waiting.push_back(std::move(bytes));
  } else {
    Transmit(session, bytes);
  }
  session.pending.insert_or_assign(copy.header.id, std::move(pending));
  if (next_tick_ == absl::InfiniteFuture()) {
    next_tick_ = now + kKeepalive;
    timer_.ArmFor(next_tick_, now);
  }
}

bool WscLink::Connect(SourceId source, Session& session,
                      const Message& message) {
  std::vector<std::string> via;
  if (message.via != nullptr) via = *message.via;
  via.push_back(options_.self);
  const uint64_t generation = ++generations_;
  absl::StatusOr<std::unique_ptr<WsClient>> socket = WsClient::Open(
      absl::StrCat(url_, "/ws?via=", absl::StrJoin(via, ","),
                   options_.peer ? "&peer=1" : ""),
      {.on_open =
           [this, source, generation] {
             asio::post(strand_, [this, source, generation] {
               OnOpen(source, generation);
             });
           },
       .on_message =
           [this, source, generation](std::vector<uint8_t> bytes) {
             asio::post(strand_,
                        [this, source, generation, bytes = std::move(bytes)] {
                          OnMessage(source, generation, bytes);
                        });
           },
       .on_closed =
           [this, source, generation](std::string_view /*error*/) {
             asio::post(strand_, [this, source, generation] {
               OnClosed(source, generation);
             });
           }});
  if (!socket.ok()) {
    LOG_EVERY_N_SEC(WARNING, 5) << what_ << ": " << socket.status();
    return false;
  }
  session.socket = *std::move(socket);
  session.generation = generation;
  session.open = false;
  session.last_heard = clock_.Now();
  return true;
}

void WscLink::OnOpen(SourceId source, uint64_t generation) {
  const auto it = sessions_.find(source);
  if (it == sessions_.end() || it->second.generation != generation) return;
  Session& session = it->second;
  session.open = true;
  session.last_heard = clock_.Now();
  session.retry = kFirstRetry;
  for (const std::vector<uint8_t>& bytes : session.waiting) {
    Transmit(session, bytes);
  }
  session.waiting.clear();
}

void WscLink::OnMessage(SourceId source, uint64_t generation,
                        const std::vector<uint8_t>& bytes) {
  const auto it = sessions_.find(source);
  if (it == sessions_.end() || it->second.generation != generation) return;
  Session& session = it->second;
  session.last_heard = clock_.Now();
  const absl::StatusOr<wsc::Packet> reply = wsc::Decode(bytes);
  if (!reply.ok()) return;
  uint32_t id = 0;
  if (const auto* answer = std::get_if<wsc::StateAnswer>(&reply->body)) {
    id = answer->query_id;  // 0: feedback, not passed back
  } else if (std::holds_alternative<wsc::StateError>(reply->body)) {
    id = reply->header.id;
  }
  const auto found = session.pending.find(id);
  if (id == 0 || found == session.pending.end()) return;
  const Pending pending = std::move(found->second);
  session.pending.erase(found);
  replies_.Add();
  const std::shared_ptr<ReplySink> sink = pending.reply.lock();
  if (sink == nullptr) return;
  if (const auto* error = std::get_if<wsc::StateError>(&reply->body)) {
    sink->OnResult(pending.header, wsc::Error(error->code, error->message));
    return;
  }
  const auto& answer = std::get<wsc::StateAnswer>(reply->body);
  if (pending.query) {
    sink->OnAnswer(pending.header,
                   {.status = answer.status,
                    .format = answer.format,
                    .data = {answer.data.begin(), answer.data.end()}});
  } else {
    sink->OnResult(pending.header, absl::OkStatus());
  }
}

void WscLink::OnClosed(SourceId source, uint64_t generation) {
  const auto it = sessions_.find(source);
  if (it == sessions_.end() || it->second.generation != generation ||
      it->second.socket == nullptr) {
    return;
  }
  Close(it->second, absl::StrCat("the ", what_, " closed the link"));
}

void WscLink::Close(Session& session, std::string_view why) {
  session.socket.reset();  // on the strand, not in its own callback
  session.open = false;
  session.retry_after = clock_.Now() + session.retry;
  session.retry = std::min(session.retry * 2, kLastRetry);
  dropped_.Add(session.waiting.size());
  session.waiting.clear();
  for (const auto& [id, pending] : session.pending) {
    GiveUp(pending, why);
  }
  session.pending.clear();
}

void WscLink::Tick() {
  const absl::Time now = clock_.Now();
  bool busy = false;
  for (auto& [source, session] : sessions_) {
    if (session.socket != nullptr &&
        now - session.last_heard > options_.silence.Get()) {
      LOG_EVERY_N_SEC(WARNING, 5)
          << what_ << " " << url_ << ": silent for " << options_.silence.Get();
      Close(session, absl::StrCat("the ", what_, " went silent"));
    }
    if (session.open && now - session.last_sent >= kKeepalive) {
      std::array<uint8_t, 64> buffer{};
      const absl::StatusOr<size_t> size = wsc::Encode(
          {.header = {.flags = 0, .id = NextId(session.last_id)},
           .transport = std::nullopt,
           .body = wsc::StateQuery{.type = wsc::QueryType::kKeepalive,
                                   .target_id = {},
                                   .extra = {}}},
          buffer);
      if (size.ok()) Transmit(session, std::span(buffer).first(*size));
    }
    absl::erase_if(session.pending, [&](const auto& entry) {
      if (entry.second.deadline > now) return false;
      GiveUp(entry.second, absl::StrCat("no reply from the ", what_));
      return true;
    });
    busy = busy || session.socket != nullptr;
  }
  next_tick_ = busy ? now + kKeepalive : absl::InfiniteFuture();
  timer_.ArmFor(next_tick_, now);
}

void WscLink::Transmit(Session& session, std::span<const uint8_t> bytes) {
  session.socket->Send(bytes);
  session.last_sent = clock_.Now();
  sent_.Add();
}

void WscLink::GiveUp(const Pending& pending, std::string_view why) {
  const std::shared_ptr<ReplySink> sink = pending.reply.lock();
  if (sink == nullptr) return;
  sink->OnResult(pending.header,
                 pending.wants_reply ? NoRoute(why) : absl::OkStatus());
}
}  // namespace wsc_server
