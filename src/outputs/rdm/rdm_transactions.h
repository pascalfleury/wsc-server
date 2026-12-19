#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDM_TRANSACTIONS_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDM_TRANSACTIONS_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <set>
#include <span>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/time/time.h"
#include "src/metrics/metrics.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdm_query.h"
#include "src/rdm/rdm.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// The GETs and SETs on their way to devices (ADAPTERS.org, "RDM module"):
// one request in flight per port, repeated when no answer comes, polled
// again when the device needs time (ACK_TIMER), and put together when the
// answer comes in parts (ACK_OVERFLOW). Each ends with one result. Between
// requests, each port asks its devices in turn for what they queued (a change
// made at the device). Pure logic: the caller supplies the time and runs
// Tick(). Not thread-safe: lives on a strand.
class RdmTransactions {
 public:
  using Done = absl::AnyInvocable<void(RdmResult)>;
  // Sends an RDM message, without its start code, out of a port.
  using Sender = absl::AnyInvocable<absl::Status(
      const RdmPort&, std::span<const uint8_t> message)>;
  struct Background {
    // The devices to ask for what they queued; read once per
    // kBackgroundPoll. Null: none.
    absl::AnyInvocable<std::vector<RdmDevice>()> devices;
    // A message a device had queued that no request waits for: found by a
    // background poll, or while fetching the answer to a request.
    absl::AnyInvocable<void(const RdmPort&, const rdm::Response&)> on_queued;
  };

  // A gateway may have a few requests of others to do first.
  static constexpr absl::Duration kResponseTimeout = absl::Seconds(1);
  static constexpr int kTries = 3;
  // For a device that does not answer in one go: from its first ACK_TIMER or
  // ACK_OVERFLOW on.
  static constexpr absl::Duration kGiveUp = absl::Seconds(30);
  // How long a device with nothing to say about a SET is left alone.
  static constexpr absl::Duration kPollInterval = absl::Seconds(1);
  static constexpr size_t kMaxQueued = 64;  // per port
  // How often a port with nothing else to do asks one of its devices for
  // what it queued, from one interval after the first Tick(). On a USB DMX
  // widget each question pauses its DMX output for up to its answer timeout.
  static constexpr absl::Duration kBackgroundPoll = absl::Seconds(1);

  // Sends as `server`; counts into `metrics` under /outputs/rdm.
  RdmTransactions(const rdm::Uid& server, Sender send, Metrics& metrics,
                  Background background = {});

  // Queues a GET or SET to the device on `port` and sends it when it is its
  // turn, in Tick(). `done` gets the result, once, unless the source goes.
  void Add(const RdmPort& port, RdmQuery query, SourceId source, Done done);
  // Drops the source's transactions without a result (F-45).
  void Remove(SourceId source);
  // An RDM message that came from the port.
  void OnRdm(const RdmPort& port, std::span<const uint8_t> message,
             absl::Time now);
  // Sends what is due and ends what timed out; returns the next deadline.
  absl::Time Tick(absl::Time now);

 private:
  struct Transaction {
    RdmQuery query;
    SourceId source;
    Done done;
    // Ask for the queued answer instead of sending the request itself.
    bool poll = false;
    bool background = false;  // a poll nobody asked for: no `done`
    absl::Time ready = absl::InfinitePast();      // not to be sent before
    absl::Time give_up = absl::InfiniteFuture();  // see kGiveUp
    absl::Time sent_at = absl::InfiniteFuture();  // in flight, or not
    std::vector<uint8_t> transactions;  // the numbers of the tries in flight
    std::vector<uint8_t> data;          // the parts so far
  };
  // The transactions of a port in order of arrival.
  using Queue = std::list<Transaction>;

  static bool InFlight(const Transaction& t) {
    return t.sent_at != absl::InfiniteFuture();
  }
  static Queue::iterator FindInFlight(Queue& queue);
  // The transaction whose turn it is: ready, and no earlier one waits for
  // the same device. end() while one is in flight.
  static Queue::iterator FindNext(Queue& queue, absl::Time now);

  void Send(const RdmPort& port, Transaction& t, absl::Time now);
  // Takes it out of the queue and reports it.
  void Finish(Queue& queue, Queue::iterator it, RdmResult::Outcome outcome,
              std::vector<uint8_t> data);
  // The answer to the query itself, at once or from the device's queue.
  void OnAnswer(Queue& queue, Queue::iterator it, const rdm::Response& response,
                absl::Time now);
  // Something else that the device had in its queue.
  void OnOtherQueued(const RdmPort& port, Queue& queue, Queue::iterator it,
                     const rdm::Response& response, absl::Time now);
  // Queues a background poll of `device`.
  void AddPoll(const RdmPort& port, const rdm::Uid& device);
  // Adds the background polls that are due.
  void Poll(absl::Time now);
  // The answer to a background poll.
  void OnPolled(const RdmPort& port, Queue& queue, Queue::iterator it,
                const rdm::Response& response);

  const rdm::Uid server_;
  Sender send_;
  Counter& sent_;
  Counter& retries_;
  Counter& no_answer_;
  Counter& busy_;
  uint8_t last_transaction_ = 0;
  std::map<RdmPort, Queue> ports_;  // no empty queues between calls
  Background background_;
  absl::Time next_poll_ = absl::InfinitePast();
  bool polling_ = false;              // the last Poll() found devices
  std::map<RdmPort, size_t> turns_;   // whose turn it is, by index
  std::set<rdm::Uid> without_queue_;  // they NACKed QUEUED_MESSAGE
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDM_TRANSACTIONS_H_
