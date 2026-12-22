#ifndef WSC_SERVER_SRC_PEERS_PEER_DIRECTORY_H_
#define WSC_SERVER_SRC_PEERS_PEER_DIRECTORY_H_

#include <memory>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/container/flat_hash_map.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/value.h"
#include "src/discovery/mdns_browser.h"
#include "src/metrics/metrics.h"
#include "src/outputs/wsc/wsc_link.h"
#include "src/peers/reach.h"
#include "src/routing/peers.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// The other servers on the network (DECISIONS.org D-46): those that mDNS
// announces and those listed in the cfg. Reads what each reaches from its
// /info/placement every kPoll, on a thread of its own; a server that does
// not answer is no peer until it does again. Passes packets on over one
// WscLink per peer. Must outlive the io_context's run, as the adapters.
class PeerDirectory final : public Peers {
 public:
  static constexpr absl::Duration kPoll = absl::Seconds(1);

  struct Options {
    std::string self;                 // this server's ID
    std::vector<std::string> listed;  // the JSON APIs of peers, "host:port"
    bool find = true;                 // also those that mDNS announces
    Live<size_t> max_found = 64;      // of those (MdnsServiceTable)
    size_t max_links = 1024;          // to addresses ever seen
    Live<absl::Duration> silence = absl::Seconds(5);  // WscLink::Options
  };

  PeerDirectory(asio::any_io_executor executor, const Clock& clock,
                Options options, Metrics& metrics);
  ~PeerDirectory() override;  // stops polling
  PeerDirectory(const PeerDirectory&) = delete;
  PeerDirectory& operator=(const PeerDirectory&) = delete;

  // Starts browsing and polling.
  void Start();

  [[nodiscard]] Chosen Choose(const wsc::Packet& packet,
                              bool here) const override;
  void RemoveSource(SourceId source) const override;

  // The peers that answered the last poll, ordered by ID.
  [[nodiscard]] std::vector<Reach> Known() const;

 private:
  struct Table {
    std::vector<Reach> reaches;   // ordered by ID
    std::vector<WscLink*> links;  // of each reach
  };

  void Poll(const std::stop_token& stop);
  // The JSON APIs to poll: those listed, then those found.
  std::vector<std::string> Addresses() const ABSL_LOCKS_EXCLUDED(mutex_);
  // Null when there are max_links to other addresses.
  WscLink* LinkTo(const std::string& url) ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);

  const asio::any_io_executor executor_;
  const Clock& clock_;
  const Options options_;
  Metrics& metrics_;
  mutable absl::Mutex mutex_;
  std::vector<MdnsService> found_ ABSL_GUARDED_BY(mutex_);
  std::shared_ptr<const Table> known_ ABSL_GUARDED_BY(mutex_) =
      std::make_shared<const Table>();
  // By URL; kept until the end, since a link must outlive the io_context's
  // run. shortcut: max_links addresses per generation, when peers move more
  // than that between restarts, delete a link once its strand is idle.
  absl::flat_hash_map<std::string, std::unique_ptr<WscLink>> links_
      ABSL_GUARDED_BY(mutex_);
  // The last members: their threads use the rest.
  std::unique_ptr<MdnsBrowser> browser_;
  std::jthread poller_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PEERS_PEER_DIRECTORY_H_
