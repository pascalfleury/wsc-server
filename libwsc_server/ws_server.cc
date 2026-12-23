#include "libwsc_server/ws_server.h"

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

#include "absl/algorithm/container.h"
#include "absl/base/call_once.h"
#include "absl/base/const_init.h"
#include "absl/base/no_destructor.h"
#include "absl/container/flat_hash_set.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "absl/strings/strip.h"
#include "absl/synchronization/mutex.h"
#include "libwsc/error.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/packet_handler.h"
#include "libwsc_server/rtc_transports.h"
#include "libwsc_server/session_host.h"
#include "libwsc_server/signalling.h"
#include "rtc/rtc.h"

namespace wsc_server {
namespace {

// The servers whose destructor has not started (CallbackScope).
ABSL_CONST_INIT absl::Mutex live_mutex(absl::kConstInit);

absl::flat_hash_set<const void*>& LiveServers()
    ABSL_EXCLUSIVE_LOCKS_REQUIRED(live_mutex) {
  static absl::NoDestructor<absl::flat_hash_set<const void*>> servers;
  return *servers;
}

constexpr std::string_view kPath = "/ws";

// The via= list and peer flag of "/ws", "/ws?via=a,b" or
// "/ws?via=a,b&peer=1"; nullopt for another path or query, or an empty ID.
std::optional<SessionOrigin> ParseQuery(std::string_view path) {
  if (path == kPath) return SessionOrigin{};
  if (!absl::ConsumePrefix(&path, kPath) ||
      !absl::ConsumePrefix(&path, "?via=")) {
    return std::nullopt;
  }
  SessionOrigin origin;
  origin.from_peer = absl::ConsumeSuffix(&path, "&peer=1");
  origin.via = absl::StrSplit(path, ',');
  if (absl::c_any_of(origin.via,
                     [](const std::string& id) { return id.empty(); })) {
    return std::nullopt;
  }
  return origin;
}

void LogFromRtc(rtcLogLevel level, const char* message) {
  if (level <= RTC_LOG_ERROR) {
    LOG_EVERY_N_SEC(ERROR, 5) << "libdatachannel: " << message;
  } else {
    LOG_EVERY_N_SEC(WARNING, 5) << "libdatachannel: " << message;
  }
}

void SendText(int ws, const std::string& text) {
  rtcSendMessage(ws, text.c_str(), -1);  // size < 0: null-terminated text
}

}  // namespace

absl::StatusOr<std::unique_ptr<WsServer>> WsServer::Create(
    const Options& options, const asio::any_io_executor& executor,
    PacketHandlerFactory handlers, FrameSource& frames, const Clock& clock) {
  static absl::once_flag logger_once;
  absl::call_once(logger_once, [] {
    rtcInitLogger(RTC_LOG_WARNING, LogFromRtc);
    // Loads the global resources (e.g. the DTLS certificate) now, so the
    // first client's handshake does not wait for them.
    rtcPreload();
  });

  std::unique_ptr<WsServer> server(
      new WsServer(options, executor, std::move(handlers), frames, clock));
  {
    absl::MutexLock live(live_mutex);
    LiveServers().insert(server.get());
  }
  rtcWsServerConfiguration config{};
  config.port = options.port;
  config.bindAddress =
      options.bind_address.empty() ? nullptr : options.bind_address.c_str();
  server->server_ = rtcCreateWebSocketServer(&config, &WsServer::OnClient);
  if (server->server_ < 0) {
    return absl::UnavailableError(
        absl::StrCat("cannot listen for WebSockets on ",
                     options.bind_address.empty() ? "*" : options.bind_address,
                     ":", options.port));
  }
  rtcSetUserPointer(server->server_, server.get());
  {
    absl::MutexLock lock(server->mutex_);
    server->ArmIdleCheck();
  }
  return server;
}

WsServer::CallbackScope::CallbackScope(void* ptr) {
  absl::MutexLock live(live_mutex);
  if (!LiveServers().contains(ptr)) return;
  server_ = static_cast<WsServer*>(ptr);
  absl::MutexLock lock(server_->mutex_);
  ++server_->active_callbacks_;
}

WsServer::CallbackScope::~CallbackScope() {
  if (server_ == nullptr) return;
  absl::MutexLock lock(server_->mutex_);
  --server_->active_callbacks_;
}

WsServer::~WsServer() {
  {
    absl::MutexLock live(live_mutex);
    LiveServers().erase(this);  // no callback gets in from here on
  }
  {
    absl::MutexLock lock(mutex_);
    mutex_.Await(absl::Condition(
        +[](int* active) { return *active == 0; }, &active_callbacks_));
    stopping_ = true;
    idle_timer_.cancel();  // its handler counts as a pending reap
  }
  rtcDeleteWebSocketServer(server_);  // no new clients
  absl::flat_hash_map<int, Entry> entries;
  {
    absl::MutexLock lock(mutex_);
    entries.swap(entries_);
  }
  // Channels before their peer connections.
  for (const bool channels : {true, false}) {
    for (const auto& [id, entry] : entries) {
      if (std::holds_alternative<DataChannel>(entry.object) == channels) {
        DeleteObject(id, entry);
      }
    }
  }
  // Reaps already posted find nothing left, or finish what they took.
  absl::MutexLock lock(mutex_);
  mutex_.Await(absl::Condition(
      +[](int* pending) { return *pending == 0; }, &pending_reaps_));
}

void WsServer::ShutdownLibrary() { rtcCleanup(); }

uint16_t WsServer::port() const {
  return static_cast<uint16_t>(rtcGetWebSocketServerPort(server_));
}

std::vector<WsServer::SessionInfo> WsServer::Sessions() const {
  std::vector<SessionInfo> sessions;
  {
    absl::MutexLock lock(mutex_);
    for (const auto& [id, entry] : entries_) {
      if (const auto* ws = std::get_if<WebSocket>(&entry.object);
          ws != nullptr && ws->host) {
        sessions.push_back({.transport = SessionInfo::Transport::kWebSocket,
                            .peer = ws->origin.peer,
                            .since = ws->since});
      } else if (const auto* pc = std::get_if<PeerConnection>(&entry.object)) {
        sessions.push_back({.transport = SessionInfo::Transport::kWebRtc,
                            .peer = pc->client,
                            .since = pc->since});
      }
    }
  }
  absl::c_sort(sessions, [](const SessionInfo& a, const SessionInfo& b) {
    return a.since < b.since;
  });
  return sessions;
}

void WsServer::OnClient(int /*server*/, int ws, void* ptr) {
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  std::array<char, 64> address{};  // "[v6]:port" fits
  const bool known =
      rtcGetWebSocketRemoteAddress(ws, address.data(),
                                   static_cast<int>(address.size())) > 0;
  {
    absl::MutexLock lock(self->mutex_);
    const bool full =
        self->Connections() >= self->options_.max_connections.Get();
    const std::string client = known ? address.data() : "";
    Entry& entry = self->entries_[ws];
    entry = {
        .object =
            WebSocket{.origin = {.peer = client, .via = {}, .from_peer = false},
                      .host = nullptr,
                      .peer = std::nullopt,
                      .since = {},
                      .idle_since = self->clock_.Now()},
        .closing = false};
    if (full) {
      LOG_EVERY_N_SEC(WARNING, 5)
          << "WebSocket " << ws << " from " << client << " closed: already "
          << self->options_.max_connections.Get() << " connections";
      self->ScheduleReap(ws, entry);
      return;
    }
  }
  rtcSetUserPointer(ws, self);
  rtcSetOpenCallback(ws, &WsServer::OnOpen);
  rtcSetClosedCallback(ws, &WsServer::OnClosed);
  rtcSetMessageCallback(ws, &WsServer::OnWebSocketMessage);
}

void WsServer::OnOpen(int ws, void* ptr) {
  std::array<char, 1024> path{};  // fits 16 IDs in via=
  std::optional<SessionOrigin> query;
  if (rtcGetWebSocketPath(ws, path.data(), static_cast<int>(path.size())) >=
      0) {
    query = ParseQuery(path.data());
  }
  if (!query) {
    LOG_EVERY_N_SEC(WARNING, 5)
        << "WebSocket " << ws << ": path is not " << kPath << " or " << kPath
        << "?via=<ids>[&peer=1]";
    rtcClose(ws);
    return;
  }
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  absl::MutexLock lock(self->mutex_);
  if (auto* socket = self->Find<WebSocket>(ws)) {
    socket->origin.via = std::move(query->via);
    socket->origin.from_peer = query->from_peer;
  }
}

void WsServer::OnClosed(int id, void* ptr) {
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  absl::MutexLock lock(self->mutex_);
  // Not found: the destructor took it and is deleting the object.
  if (const auto it = self->entries_.find(id); it != self->entries_.end()) {
    self->ScheduleReap(id, it->second);
  }
}

int WsServer::Connections() const {
  return starting_peers_ +
         static_cast<int>(absl::c_count_if(entries_, [](const auto& item) {
           const Entry& entry = item.second;
           return !std::holds_alternative<DataChannel>(entry.object) &&
                  !entry.closing;
         }));
}

void WsServer::ArmIdleCheck() {
  ++pending_reaps_;
  idle_timer_.expires_after(absl::ToChronoNanoseconds(
      std::min(absl::Seconds(1), options_.idle_timeout.Get())));
  idle_timer_.async_wait([this](const asio::error_code& ec) {
    if (!ec) CheckIdle();
    absl::MutexLock lock(mutex_);
    if (!ec && !stopping_) ArmIdleCheck();
    --pending_reaps_;
  });
}

void WsServer::CheckIdle() {
  absl::MutexLock lock(mutex_);
  const absl::Time now = clock_.Now();
  for (auto& [id, entry] : entries_) {
    const auto* ws = std::get_if<WebSocket>(&entry.object);
    const auto* pc = std::get_if<PeerConnection>(&entry.object);
    absl::Time since = absl::InfiniteFuture();  // not idle
    if (ws != nullptr && !ws->host && !ws->peer) since = ws->idle_since;
    if (pc != nullptr && !pc->started) since = pc->since;
    if (!entry.closing && now - since > options_.idle_timeout.Get()) {
      LOG(INFO) << (ws != nullptr ? "WebSocket " : "peer ") << id << " from "
                << (ws != nullptr ? ws->origin.peer : pc->client)
                << " closed: no session for " << options_.idle_timeout.Get();
      ScheduleReap(id, entry);
    }
  }
}

void WsServer::ScheduleReap(int id, Entry& entry) {
  if (entry.closing) return;
  entry.closing = true;
  ++pending_reaps_;
  asio::post(executor_, [this, id] { Reap(id); });
}

void WsServer::Reap(int id) {
  std::optional<Entry> entry;
  {
    absl::MutexLock lock(mutex_);
    if (const auto it = entries_.find(id); it != entries_.end()) {
      entry = std::move(it->second);
      entries_.erase(it);
      if (const auto* pc = std::get_if<PeerConnection>(&entry->object)) {
        if (auto* ws = Find<WebSocket>(pc->web_socket);
            ws != nullptr && ws->peer == id) {
          ws->peer = std::nullopt;
          ws->idle_since = clock_.Now();
        }
      }
    }
  }
  if (entry) DeleteObject(id, *entry);
  absl::MutexLock lock(mutex_);
  --pending_reaps_;
}

void WsServer::DeleteObject(int id, const Entry& entry) {
  if (const auto* channel = std::get_if<DataChannel>(&entry.object)) {
    if (channel->transport != nullptr) channel->transport->RemoveChannel(id);
    rtcDeleteDataChannel(id);  // its session belongs to its peer connection
  } else if (const auto* pc = std::get_if<PeerConnection>(&entry.object)) {
    rtcDeletePeerConnection(id);  // its channels are deleted on their own
    pc->host->Stop();
  } else if (const auto* ws = std::get_if<WebSocket>(&entry.object)) {
    rtcDeleteWebSocket(id);  // its peer connection lives on
    if (ws->host) ws->host->Stop();
  }
}

void WsServer::OnWebSocketMessage(int ws, const char* data, int size,
                                  void* ptr) {
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  if (size < 0) {
    self->HandleSignalling(ws, data);
  } else {
    self->HandleBinary(ws, data, size);
  }
}

void WsServer::HandleBinary(int ws, const char* data, int size) {
  std::shared_ptr<SessionHost> host;
  bool created = false;
  {
    absl::MutexLock lock(mutex_);
    auto* socket = Find<WebSocket>(ws);
    if (socket == nullptr) return;
    if (!socket->host) {
      socket->host = std::make_shared<SessionHost>(
          std::make_unique<WebSocketTransport>(ws), handlers_(socket->origin),
          executor_, clock_);
      socket->since = clock_.Now();
      created = true;
    }
    host = socket->host;
  }
  if (created) host->Start();
  Deliver(*host, data, size);
}

void WsServer::HandleSignalling(int ws, std::string_view text) {
  const absl::StatusOr<std::optional<signalling::Message>> message =
      signalling::Parse(text);
  if (!message.ok()) {
    LOG_EVERY_N_SEC(WARNING, 5)
        << "WebSocket " << ws << ": " << message.status();
    return;
  }
  const std::optional<signalling::Message>& signal = *message;
  if (!signal) return;  // nothing for the server to do
  if (const auto* offer = std::get_if<signalling::Offer>(&*signal)) {
    StartPeer(ws, offer->sdp);
    return;
  }
  const auto& candidate = std::get<signalling::Candidate>(*signal);
  int pc = -1;
  {
    absl::MutexLock lock(mutex_);
    if (const auto* socket = Find<WebSocket>(ws)) {
      pc = socket->peer.value_or(-1);
    }
  }
  if (pc >= 0) {
    rtcAddRemoteCandidate(pc, candidate.candidate.c_str(),
                          candidate.mid.c_str());
  }
}

void WsServer::StartPeer(int ws, const std::string& sdp) {
  SessionOrigin origin;
  {
    absl::MutexLock lock(mutex_);
    const auto* socket = Find<WebSocket>(ws);
    if (socket == nullptr || socket->peer) {
      LOG_EVERY_N_SEC(WARNING, 5) << "WebSocket " << ws << ": offer ignored";
      return;
    }
    origin = socket->origin;
    if (Connections() >= options_.max_connections.Get()) {
      LOG_EVERY_N_SEC(WARNING, 5)
          << "WebSocket " << ws << ": offer ignored: already "
          << options_.max_connections.Get() << " connections";
      return;
    }
    ++starting_peers_;
  }
  rtcConfiguration config{};  // no ICE servers: host candidates only (spec 06)
  const int pc = rtcCreatePeerConnection(&config);
  if (pc < 0) {
    LOG(ERROR) << "WebSocket " << ws << ": cannot create a peer connection";
    const absl::MutexLock lock(mutex_);
    --starting_peers_;
    return;
  }
  auto transport = std::make_unique<PeerTransport>(pc);
  PeerTransport* peer = transport.get();
  auto host = std::make_shared<SessionHost>(
      std::move(transport), handlers_(origin), executor_, clock_);
  {
    absl::MutexLock lock(mutex_);
    --starting_peers_;
    entries_[pc] = {.object = PeerConnection{.client = origin.peer,
                                             .host = host,
                                             .transport = peer,
                                             .web_socket = ws,
                                             .started = false,
                                             .since = clock_.Now()},
                    .closing = false};
    if (auto* socket = Find<WebSocket>(ws)) socket->peer = pc;
  }
  rtcSetUserPointer(pc, this);
  rtcSetLocalDescriptionCallback(pc, &WsServer::OnLocalDescription);
  rtcSetLocalCandidateCallback(pc, &WsServer::OnLocalCandidate);
  rtcSetStateChangeCallback(pc, &WsServer::OnStateChange);
  rtcSetDataChannelCallback(pc, &WsServer::OnDataChannel);
  // The session's timeout starts with its first WSC data channel
  // (OnDataChannel); a peer without one is closed by CheckIdle().
  // libdatachannel answers by itself and reports it to OnLocalDescription.
  if (rtcSetRemoteDescription(pc, sdp.c_str(), "offer") < 0) {
    LOG_EVERY_N_SEC(WARNING, 5) << "WebSocket " << ws << ": offer rejected";
    rtcClosePeerConnection(pc);
  }
}

int WsServer::SignallingSocketOf(int pc) {
  absl::MutexLock lock(mutex_);
  const auto* peer = Find<PeerConnection>(pc);
  return peer != nullptr ? peer->web_socket : -1;
}

void WsServer::OnLocalDescription(int pc, const char* sdp, const char* type,
                                  void* ptr) {
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  const int ws = self->SignallingSocketOf(pc);
  if (ws >= 0) SendText(ws, signalling::AnswerJson(type, sdp));
}

void WsServer::OnLocalCandidate(int pc, const char* candidate, const char* mid,
                                void* ptr) {
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  const int ws = self->SignallingSocketOf(pc);
  if (ws >= 0) SendText(ws, signalling::CandidateJson(candidate, mid));
}

void WsServer::OnStateChange(int pc, rtcState state, void* ptr) {
  if (state != RTC_FAILED && state != RTC_CLOSED) return;
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  absl::MutexLock lock(self->mutex_);
  if (const auto it = self->entries_.find(pc); it != self->entries_.end()) {
    self->ScheduleReap(pc, it->second);
  }
}

void WsServer::OnDataChannel(int pc, int dc, void* ptr) {
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  std::array<char, 256> label{};
  const bool wsc = rtcGetDataChannelLabel(
                       dc, label.data(), static_cast<int>(label.size())) >= 0 &&
                   IsWscChannelLabel(label.data());
  DataChannel channel{};
  {
    absl::MutexLock lock(self->mutex_);
    if (auto* peer = self->Find<PeerConnection>(pc); peer != nullptr && wsc) {
      channel = {.host = peer->host, .transport = peer->transport};
      peer->started = true;
    }
    self->entries_[dc] = {.object = channel, .closing = false};
  }
  rtcSetUserPointer(dc, self);
  rtcSetClosedCallback(dc, &WsServer::OnClosed);
  if (channel.transport == nullptr) {
    LOG_EVERY_N_SEC(WARNING, 5) << "peer " << pc << ": data channel '"
                                << label.data() << "' is not a WSC channel";
    rtcClose(dc);
    return;
  }
  channel.transport->AddChannel(label.data(), dc);
  rtcSetMessageCallback(dc, &WsServer::OnChannelMessage);
  channel.host->Start();  // the first channel starts the 5 s timeout
}

void WsServer::OnChannelMessage(int dc, const char* data, int size, void* ptr) {
  if (size < 0) return;  // WSC is binary
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  std::shared_ptr<SessionHost> host;
  PeerTransport* peer = nullptr;
  {
    absl::MutexLock lock(self->mutex_);
    const auto* channel = self->Find<DataChannel>(dc);
    if (channel == nullptr || !channel->host) return;
    host = channel->host;
    peer = channel->transport;
  }
  peer->NoteReceived(dc);
  self->Deliver(*host, data, size);
}

void WsServer::Deliver(SessionHost& host, const char* data, int size) {
  absl::StatusOr<std::shared_ptr<const Frame>> frame = frames_.AcquireCopy(
      {reinterpret_cast<const uint8_t*>(data), static_cast<size_t>(size)});
  if (!frame.ok()) {
    // The pool counts these (frame_pool/exhausted); the sender is told.
    LOG_EVERY_N_SEC(WARNING, 5) << "session: " << frame.status();
    host.Refuse(
        {reinterpret_cast<const uint8_t*>(data), static_cast<size_t>(size)},
        wsc::Error(wsc::ErrorCode::kConfigError, frame.status().message()));
    return;
  }
  host.Receive(*std::move(frame));
}

}  // namespace wsc_server
