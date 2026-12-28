#ifndef WSC_SERVER_SRC_OUTPUTS_WSC_WSC_LINK_H_
#define WSC_SERVER_SRC_OUTPUTS_WSC_WSC_LINK_H_

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/packet_handler.h"
#include "libwsc_server/value.h"
#include "libwsc_server/ws_client.h"
#include "src/metrics/metrics.h"
#include "src/platform/deadline_timer.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// The link to the next hop or to a peer (DECISIONS.org D-46): passes
// packets on to another server, over one plain WSC session per source,
// ws://<server>/ws?via=<ids>, with &peer=1 to a peer. The other server's
// replies go back to the client that sent the packet. Must
// outlive the io_context's run, as the other adapters.
class WscLink final : public OutputAdapter {
 public:
  static constexpr absl::Duration kReplyWait = absl::Seconds(5);
  static constexpr absl::Duration kKeepalive = absl::Seconds(1);
  static constexpr absl::Duration kFirstRetry = absl::Seconds(1);
  static constexpr absl::Duration kLastRetry = absl::Seconds(30);
  static constexpr size_t kMaxWaiting = 256;  // packets sent before open

  struct Options {
    std::string url;    // ws://host:port of the next hop; see SetUrl()
    std::string self;   // this server's ID, added to via=
    bool peer = false;  // the server passes nothing on (&peer=1)
    // A link that hears nothing for this long, not even the answer to its
    // keepalive, is closed as if the next hop had closed it.
    Live<absl::Duration> silence = absl::Seconds(5);
  };

  // Counts into `metrics` under /outputs/wsc.
  WscLink(const asio::any_io_executor& executor, const Clock& clock,
          Options options, Metrics& metrics);

  [[nodiscard]] std::span<const wsc::Protocol> protocols() const override {
    return {};
  }
  [[nodiscard]] std::span<const wsc::Iface> ifaces() const override {
    return {};
  }
  [[nodiscard]] Placement Place(const wsc::Packet& /*packet*/) const override {
    return Placement::kHere;
  }
  [[nodiscard]] bool TakesQueries() const override { return true; }

  // For the sessions that connect from now on; open ones stay.
  void SetUrl(std::string url);

  void Submit(Message message) override;
  void RemoveSource(SourceId source) override;

 private:
  // A packet passed on, until its reply comes or kReplyWait has passed.
  struct Pending {
    Reply reply;
    wsc::Header header;  // as the client sent it
    bool query = false;
    bool wants_reply = false;  // a query or ACK = 1
    absl::Time deadline;
  };

  // The session of one source to the next hop.
  struct Session {
    std::unique_ptr<WsClient> socket;  // null: not connected
    uint64_t generation = 0;           // of `socket`, to ignore late callbacks
    bool open = false;
    uint32_t last_id = 0;
    std::vector<std::vector<uint8_t>> waiting;       // sent before open
    absl::flat_hash_map<uint32_t, Pending> pending;  // by id on the link
    absl::Time retry_after = absl::InfinitePast();
    absl::Duration retry = kFirstRetry;
    absl::Time last_sent = absl::InfinitePast();
    absl::Time last_heard = absl::InfinitePast();  // or since connecting
  };

  void Send(const Message& message);
  // Starts the session's socket; false when it cannot.
  bool Connect(SourceId source, Session& session, const Message& message);
  // The socket's callbacks, posted to the strand; `generation` tells
  // the session's current socket from one it closed.
  void OnOpen(SourceId source, uint64_t generation);
  void OnMessage(SourceId source, uint64_t generation,
                 const std::vector<uint8_t>& bytes);
  void OnClosed(SourceId source, uint64_t generation);
  // Ends the session's socket, gives up its packets and waits to retry.
  void Close(Session& session, std::string_view why);
  // Sends a keepalive on each idle session, gives up on replies that are
  // late, and arms the timer again.
  void Tick();
  void Transmit(Session& session, std::span<const uint8_t> bytes);
  // Reports a pending packet that will get no reply from the next hop.
  void GiveUp(const Pending& pending, std::string_view why);

  asio::strand<asio::any_io_executor> strand_;
  DeadlineTimer timer_;
  const Clock& clock_;
  const Options options_;
  const std::string_view what_;  // "next hop" or "peer", for messages
  // On the strand:
  std::string url_;
  absl::flat_hash_map<SourceId, Session> sessions_;
  uint64_t generations_ = 0;
  absl::Time next_tick_ = absl::InfiniteFuture();  // armed for
  Counter& sent_;
  Counter& replies_;
  Counter& dropped_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_WSC_WSC_LINK_H_
