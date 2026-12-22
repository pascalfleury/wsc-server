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
    LOG(ERROR) << "libdatachannel: " << message;
  } else {
    LOG(WARNING) << "libdatachannel: " << message;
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
  for (const Entry::Kind kind :
       {Entry::Kind::kDataChannel, Entry::Kind::kPeerConnection,
        Entry::Kind::kWebSocket}) {
    for (const auto& [id, entry] : entries) {
      if (entry.kind == kind) DeleteObject(id, entry);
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
      if (entry.kind == Entry::Kind::kDataChannel || !entry.host) continue;
      sessions.push_back({.transport = entry.kind == Entry::Kind::kWebSocket
                                           ? SessionInfo::Transport::kWebSocket
                                           : SessionInfo::Transport::kWebRtc,
                          .peer = entry.client,
                          .since = entry.since});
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
    const auto [it, added] =
        self->entries_.emplace(ws, Entry{.kind = Entry::Kind::kWebSocket,
                                         .client = known ? address.data() : "",
                                         .idle_since = self->clock_.Now()});
    if (full) {
      LOG_EVERY_N_SEC(WARNING, 5)
          << "WebSocket " << ws << " from " << it->second.client
          << " closed: already " << self->options_.max_connections.Get()
          << " connections";
      self->ScheduleReap(ws, it->second);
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
    LOG(WARNING) << "WebSocket " << ws << ": path is not " << kPath << " or "
                 << kPath << "?via=<ids>[&peer=1]";
    rtcClose(ws);
    return;
  }
  const CallbackScope scope(ptr);
  WsServer* const self = scope.server();
  if (self == nullptr) return;
  absl::MutexLock lock(self->mutex_);
  if (const auto it = self->entries_.find(ws); it != self->entries_.end()) {
    it->second.via = std::move(query->via);
    it->second.from_peer = query->from_peer;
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
           return entry.kind != Entry::Kind::kDataChannel && !entry.closing;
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
    const bool idle =
        (entry.kind == Entry::Kind::kWebSocket && !entry.host &&
         entry.link < 0) ||
        (entry.kind == Entry::Kind::kPeerConnection && !entry.started);
    if (idle && !entry.closing &&
        now - entry.idle_since > options_.idle_timeout.Get()) {
      LOG(INFO) << (entry.kind == Entry::Kind::kWebSocket ? "WebSocket "
                                                          : "peer ")
                << id << " from " << entry.client << " closed: no session for "
                << options_.idle_timeout.Get();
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
  Entry entry;
  bool found = false;
  {
    absl::MutexLock lock(mutex_);
    if (const auto it = entries_.find(id); it != entries_.end()) {
      entry = std::move(it->second);
      entries_.erase(it);
      found = true;
      if (entry.kind == Entry::Kind::kPeerConnection) {
        if (const auto ws = entries_.find(entry.link);
            ws != entries_.end() && ws->second.link == id) {
          ws->second.link = -1;
          ws->second.idle_since = clock_.Now();
        }
      }
    }
  }
  if (found) DeleteObject(id, entry);
  absl::MutexLock lock(mutex_);
  --pending_reaps_;
}

void WsServer::DeleteObject(int id, const Entry& entry) {
  switch (entry.kind) {
    case Entry::Kind::kDataChannel:
      if (entry.peer != nullptr) entry.peer->RemoveChannel(id);
      rtcDeleteDataChannel(id);
      return;  // its session belongs to its peer connection
    case Entry::Kind::kPeerConnection:
      rtcDeletePeerConnection(id);  // its channels are deleted on their own
      break;
    case Entry::Kind::kWebSocket:
      rtcDeleteWebSocket(id);  // its peer connection lives on
      break;
  }
  if (entry.host) entry.host->Stop();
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
    const auto it = entries_.find(ws);
    if (it == entries_.end()) return;
    if (!it->second.host) {
      it->second.host = std::make_shared<SessionHost>(
          std::make_unique<WebSocketTransport>(ws),
          handlers_({.peer = it->second.client,
                     .via = it->second.via,
                     .from_peer = it->second.from_peer}),
          executor_, clock_);
      it->second.since = clock_.Now();
      it->second.started = true;
      created = true;
    }
    host = it->second.host;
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
    const auto it = entries_.find(ws);
    if (it != entries_.end()) pc = it->second.link;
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
    const auto it = entries_.find(ws);
    if (it == entries_.end() || it->second.link >= 0) {
      LOG(WARNING) << "WebSocket " << ws << ": offer ignored";
      return;
    }
    origin = {.peer = it->second.client,
              .via = it->second.via,
              .from_peer = it->second.from_peer};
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
    Entry& entry = entries_[pc];
    entry = Entry{.kind = Entry::Kind::kPeerConnection,
                  .host = host,
                  .peer = peer,
                  .link = ws,
                  .client = origin.peer,
                  .via = origin.via,
                  .from_peer = origin.from_peer,
                  .since = clock_.Now(),
                  .idle_since = clock_.Now()};
    if (const auto it = entries_.find(ws); it != entries_.end()) {
      it->second.link = pc;
    }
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
    LOG(WARNING) << "WebSocket " << ws << ": offer rejected";
    rtcClosePeerConnection(pc);
  }
}

int WsServer::SignallingSocketOf(int pc) const {
  absl::MutexLock lock(mutex_);
  const auto it = entries_.find(pc);
  return it != entries_.end() ? it->second.link : -1;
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
  Entry entry{.kind = Entry::Kind::kDataChannel};
  {
    absl::MutexLock lock(self->mutex_);
    if (const auto it = self->entries_.find(pc);
        it != self->entries_.end() && wsc) {
      entry.host = it->second.host;
      entry.peer = it->second.peer;
      it->second.started = true;
    }
    self->entries_.emplace(dc, entry);
  }
  rtcSetUserPointer(dc, self);
  rtcSetClosedCallback(dc, &WsServer::OnClosed);
  if (entry.peer == nullptr) {
    LOG(WARNING) << "peer " << pc << ": data channel '" << label.data()
                 << "' is not a WSC channel";
    rtcClose(dc);
    return;
  }
  entry.peer->AddChannel(label.data(), dc);
  rtcSetMessageCallback(dc, &WsServer::OnChannelMessage);
  entry.host->Start();  // the first channel starts the 5 s timeout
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
    const auto it = self->entries_.find(dc);
    if (it == self->entries_.end() || !it->second.host) return;
    host = it->second.host;
    peer = it->second.peer;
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
