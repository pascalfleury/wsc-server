#ifndef WSC_SERVER_LIBWSC_SERVER_WS_SERVER_H_
#define WSC_SERVER_LIBWSC_SERVER_WS_SERVER_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/container/flat_hash_map.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/packet_handler.h"
#include "libwsc_server/rtc_transports.h"
#include "libwsc_server/session_host.h"
#include "libwsc_server/value.h"
#include "rtc/rtc.h"

namespace wsc_server {

// The endpoint ws://host:port/ws (F-13), on libdatachannel's C API; a server
// that passes packets on adds ?via=<id>,<id>, and &peer=1 when the packets
// are not to be passed on again (DECISIONS.org D-46). A
// WebSocket that sends binary messages is a plain WebSocket session (one WSC
// packet per message). One that sends text is WebRTC signalling (spec 06):
// the client's offer creates a peer connection, whose WSC data channels
// together form one session. Each session gets its own PacketHandler from
// the factory. libdatachannel calls in from its own threads; each session
// runs on its own strand (SessionHost).
class WsServer {
 public:
  struct SessionInfo {
    enum class Transport : uint8_t { kWebSocket, kWebRtc };
    Transport transport = Transport::kWebSocket;
    std::string peer;  // the client's address and port, as libdatachannel
                       // gives it; empty when unknown
    absl::Time since;  // when the session started
  };

  struct Options {
    uint16_t port = 4515;      // the upstream gateway's port; 0 = any free one
    std::string bind_address;  // empty = all interfaces
    // WebSockets and peer connections at once; one more is closed.
    Live<int> max_connections = 256;
    // A WebSocket without a session or a peer, or a peer connection without
    // a WSC data channel, is closed after this long; a session has its own
    // 5 s timeout.
    Live<absl::Duration> idle_timeout = absl::Seconds(10);
  };

  static absl::StatusOr<std::unique_ptr<WsServer>> Create(
      const Options& options, const asio::any_io_executor& executor,
      PacketHandlerFactory handlers, FrameSource& frames, const Clock& clock);

  // Stops accepting, deletes every socket, peer connection and channel, and
  // waits for scheduled reaps. The executor must still be running. Posted
  // session work may still run afterwards; the frame source and clock must
  // outlive it, and so must what the handlers use.
  ~WsServer();

  WsServer(const WsServer&) = delete;
  WsServer& operator=(const WsServer&) = delete;

  // Stops libdatachannel's background threads and frees its global state.
  // Call after the last WsServer is destroyed, before the process exits:
  // otherwise those threads can outlive main() and race with static
  // destructors. A later Create() loads the library again.
  static void ShutdownLibrary();

  [[nodiscard]] uint16_t port() const;
  // Live sessions: WebSockets with a binary session, and peer connections,
  // oldest first. Thread-safe.
  [[nodiscard]] std::vector<SessionInfo> Sessions() const;

 private:
  // The libdatachannel objects.
  struct WebSocket {
    SessionOrigin origin;               // its address and what its URL says
    std::shared_ptr<SessionHost> host;  // from the first binary message on
    std::optional<int> peer;            // the connection it is signalling for
    absl::Time since;                   // when the session started
    absl::Time idle_since;              // without a session or a peer
  };
  struct PeerConnection {
    std::string client;  // its WebSocket's address
    std::shared_ptr<SessionHost> host;
    PeerTransport* transport;  // of the host
    int web_socket;            // for the signalling
    bool started;              // it has a WSC channel
    absl::Time since;
  };
  struct DataChannel {
    // Of its peer; null when it is not a WSC channel.
    std::shared_ptr<SessionHost> host;
    PeerTransport* transport;
  };
  struct Entry {
    std::variant<WebSocket, PeerConnection, DataChannel> object;
    bool closing;  // a reap is scheduled
  };

  WsServer(Options options, asio::any_io_executor executor,
           PacketHandlerFactory handlers, FrameSource& frames,
           const Clock& clock)
      : options_(std::move(options)),
        executor_(std::move(executor)),
        idle_timer_(executor_),
        handlers_(std::move(handlers)),
        frames_(frames),
        clock_(clock) {}

  // Admits a libdatachannel callback to the WsServer `ptr` only while that
  // server is alive. libdatachannel may call in after an object's delete
  // has returned: it calls a peer connection's Closed callback outside the
  // lock that clearing callbacks waits on. The destructor closes the gate
  // first and waits for the callbacks inside.
  class CallbackScope {
   public:
    explicit CallbackScope(void* ptr);
    ~CallbackScope();
    CallbackScope(const CallbackScope&) = delete;
    CallbackScope& operator=(const CallbackScope&) = delete;

    // The server; null once its destructor has started.
    [[nodiscard]] WsServer* server() const { return server_; }

   private:
    WsServer* server_ = nullptr;
  };

  // libdatachannel callbacks; `ptr` is the WsServer, used through a
  // CallbackScope.
  static void OnClient(int server, int ws, void* ptr);
  static void OnOpen(int ws, void* ptr);
  static void OnClosed(int id, void* ptr);
  static void OnWebSocketMessage(int ws, const char* data, int size, void* ptr);
  static void OnLocalDescription(int pc, const char* sdp, const char* type,
                                 void* ptr);
  static void OnLocalCandidate(int pc, const char* candidate, const char* mid,
                               void* ptr);
  static void OnStateChange(int pc, rtcState state, void* ptr);
  static void OnDataChannel(int pc, int dc, void* ptr);
  static void OnChannelMessage(int dc, const char* data, int size, void* ptr);

  void HandleBinary(int ws, const char* data, int size);
  void HandleSignalling(int ws, std::string_view text);
  void StartPeer(int ws, const std::string& sdp);
  // Copies a received message into a Frame from the frame source and hands it
  // to `host`.
  void Deliver(SessionHost& host, const char* data, int size);
  int SignallingSocketOf(int pc);
  // The object `id`; null when it is gone or of another kind.
  template <typename Object>
  [[nodiscard]] Object* Find(int id) ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_) {
    const auto it = entries_.find(id);
    return it == entries_.end() ? nullptr
                                : std::get_if<Object>(&it->second.object);
  }

  // Marks the entry closing and posts Reap(id). Callbacks never delete their
  // own object: libdatachannel's delete does not wait for other callbacks of
  // that object when called from one of them.
  void ScheduleReap(int id, Entry& entry) ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);
  // On the executor: removes the entry and deletes its object.
  void Reap(int id);
  // Every second on the executor: reaps the connections idle for longer
  // than options_.idle_timeout, then arms itself again.
  void ArmIdleCheck() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);
  void CheckIdle();
  [[nodiscard]] int Connections() const ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);
  // Deletes an object whose entry was removed, and stops its session. Never
  // from one of the object's own callbacks.
  void DeleteObject(int id, const Entry& entry);

  const Options options_;
  asio::any_io_executor executor_;
  asio::steady_timer idle_timer_ ABSL_GUARDED_BY(mutex_);
  bool stopping_ ABSL_GUARDED_BY(mutex_) = false;
  const PacketHandlerFactory handlers_;
  FrameSource& frames_;
  const Clock& clock_;
  int server_ = -1;

  mutable absl::Mutex mutex_;
  // Every object not deleted yet, by its ID, unique across the kinds. Whoever
  // removes an entry deletes its object: Reap() or the destructor, both outside
  // libdatachannel callbacks. A callback that runs after its object's delete
  // finds no entry.
  absl::flat_hash_map<int, Entry> entries_ ABSL_GUARDED_BY(mutex_);
  int starting_peers_ ABSL_GUARDED_BY(mutex_) = 0;  // no entry yet
  int pending_reaps_ ABSL_GUARDED_BY(mutex_) = 0;   // and the armed idle check
  int active_callbacks_ ABSL_GUARDED_BY(mutex_) = 0;  // inside a CallbackScope
};

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_WS_SERVER_H_
