#include "src/outputs/rdm/rdm_transactions.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <list>
#include <map>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"

namespace wsc_server {
namespace {

// What QUEUED_MESSAGE asks for when the queue is empty: the status messages
// of errors only (E1.20, table A-4).
constexpr std::array<uint8_t, 1> kStatusError = {0x04};
constexpr absl::Duration kMinWait = absl::Milliseconds(100);

// The time in an ACK_TIMER: tenths of a second.
absl::Duration WaitOf(const rdm::Response& response) {
  return std::max(kMinWait, absl::Milliseconds(100) *
                                ((response.data[0] << 8) | response.data[1]));
}

bool Answers(const rdm::Response& response, const RdmQuery& query) {
  return response.set == (query.kind == RdmQuery::Kind::kSet) &&
         response.pid == query.pid &&
         (response.sub_device == query.sub_device ||
          query.sub_device == rdm::kAllSubDevices);
}

}  // namespace

RdmTransactions::RdmTransactions(const rdm::Uid& server, Sender send,
                                 Metrics& metrics, Background background)
    : server_(server),
      send_(std::move(send)),
      sent_(metrics.At({"outputs", "rdm", "sent"})),
      retries_(metrics.At({"outputs", "rdm", "retries"})),
      no_answer_(metrics.At({"outputs", "rdm", "no_answer"})),
      busy_(metrics.At({"outputs", "rdm", "busy"})),
      background_(std::move(background)) {}

void RdmTransactions::Add(const RdmPort& port, RdmQuery query, SourceId source,
                          Done done) {
  Queue& queue = ports_[port];
  if (queue.size() >= kMaxQueued) {
    busy_.Add();
    done({.outcome = RdmResult::Outcome::kBusy, .data = {}});
    return;
  }
  queue.push_back({.query = std::move(query),
                   .source = source,
                   .done = std::move(done),
                   .transactions = {},
                   .data = {}});
}

void RdmTransactions::Remove(SourceId source) {
  for (auto& [port, queue] : ports_) {
    queue.remove_if(
        [source](const Transaction& t) { return t.source == source; });
  }
}

RdmTransactions::Queue::iterator RdmTransactions::FindInFlight(Queue& queue) {
  return std::ranges::find_if(queue, InFlight);
}

RdmTransactions::Queue::iterator RdmTransactions::FindNext(Queue& queue,
                                                           absl::Time now) {
  if (FindInFlight(queue) != queue.end()) return queue.end();
  for (auto it = queue.begin(); it != queue.end(); ++it) {
    const bool waits_for_earlier =
        std::any_of(queue.begin(), it, [it](const Transaction& earlier) {
          return earlier.query.uid == it->query.uid;
        });
    if (it->ready <= now && !waits_for_earlier) return it;
  }
  return queue.end();
}

void RdmTransactions::Send(const RdmPort& port, Transaction& t,
                           absl::Time now) {
  t.sent_at = now;
  t.transactions.push_back(++last_transaction_);
  rdm::Request request = {.source = server_,
                          .destination = t.query.uid,
                          .transaction = last_transaction_,
                          .data = {}};
  if (t.poll) {
    request.pid = rdm::kPidQueuedMessage;
    request.data = kStatusError;
  } else {
    request.sub_device = t.query.sub_device;
    request.set = t.query.kind == RdmQuery::Kind::kSet;
    request.pid = t.query.pid;
    request.data = t.query.data;
  }
  const absl::StatusOr<std::vector<uint8_t>> message = rdm::Encode(request);
  const absl::Status status =
      message.ok() ? send_(port, *message) : message.status();
  if (!status.ok()) LOG_EVERY_N_SEC(WARNING, 5) << "RDM: " << status;
  sent_.Add();
}

void RdmTransactions::Finish(Queue& queue, Queue::iterator it,
                             RdmResult::Outcome outcome,
                             std::vector<uint8_t> data) {
  if (it->background) {  // nobody waits for it
    queue.erase(it);
    return;
  }
  if (outcome == RdmResult::Outcome::kBusy) busy_.Add();
  if (outcome == RdmResult::Outcome::kNoAnswer) no_answer_.Add();
  Done done = std::move(it->done);
  queue.erase(it);
  done({.outcome = outcome, .data = std::move(data)});
}

void RdmTransactions::OnRdm(const RdmPort& port,
                            std::span<const uint8_t> message, absl::Time now) {
  const auto found = ports_.find(port);
  if (found == ports_.end()) return;
  Queue& queue = found->second;
  const auto it = FindInFlight(queue);
  const absl::StatusOr<rdm::Response> response = rdm::DecodeResponse(message);
  if (it == queue.end() || !response.ok()) return;  // tried again in time
  // A late answer to any try counts; the gateway may be slow.
  if (response->source != it->query.uid || response->destination != server_ ||
      std::ranges::find(it->transactions, response->transaction) ==
          it->transactions.end()) {
    return;
  }
  const bool answers = Answers(*response, it->query);
  if (!answers && !it->poll) return;
  it->sent_at = absl::InfiniteFuture();
  it->transactions.clear();
  it->ready = now;
  if (it->background) {
    OnPolled(port, queue, it, *response);
  } else if (answers) {
    OnAnswer(queue, it, *response, now);
  } else {
    OnOtherQueued(port, queue, it, *response, now);
  }
}

void RdmTransactions::OnAnswer(Queue& queue, Queue::iterator it,
                               const rdm::Response& response, absl::Time now) {
  Transaction& t = *it;
  switch (response.type) {
    case rdm::ResponseType::kNack:
      Finish(queue, it, RdmResult::Outcome::kNack,
             {response.data.begin(), response.data.end()});
      return;

    case rdm::ResponseType::kAckTimer:
      t.give_up = std::min(t.give_up, now + kGiveUp);
      t.ready = now + WaitOf(response);
      // In the middle of an answer in parts: start it again.
      t.poll = t.data.empty();
      t.data.clear();
      return;

    case rdm::ResponseType::kAck:
    case rdm::ResponseType::kAckOverflow:
      t.data.insert(t.data.end(), response.data.begin(), response.data.end());
      if (t.data.size() > kMaxRdmAnswer) {
        t.data.resize(kMaxRdmAnswer);
        Finish(queue, it, RdmResult::Outcome::kTruncated, std::move(t.data));
      } else if (response.type == rdm::ResponseType::kAck) {
        Finish(queue, it, RdmResult::Outcome::kAck, std::move(t.data));
      } else if (response.set) {  // asking again would set again
        Finish(queue, it, RdmResult::Outcome::kTruncated, std::move(t.data));
      } else {
        t.give_up = std::min(t.give_up, now + kGiveUp);
      }
      return;
  }
}

void RdmTransactions::OnOtherQueued(const RdmPort& port, Queue& queue,
                                    Queue::iterator it,
                                    const rdm::Response& response,
                                    absl::Time now) {
  Transaction& t = *it;
  const bool get = t.query.kind == RdmQuery::Kind::kGet;
  if (response.type == rdm::ResponseType::kAckTimer) {
    t.ready = now + WaitOf(response);
  } else if (response.pid == rdm::kPidQueuedMessage &&
             response.type == rdm::ResponseType::kNack) {
    // It has no queue. A GET can be sent again; how a SET ended cannot be
    // known.
    t.poll = false;
    if (!get) Finish(queue, it, RdmResult::Outcome::kBusy, {});
  } else if (response.pid == rdm::kPidStatusMessages) {
    // The queue is empty.
    t.poll = !get;
    if (!get) t.ready = now + kPollInterval;
  } else if (response.type == rdm::ResponseType::kAck &&
             background_.on_queued) {
    // A message about something else: pass it on. The next one is asked
    // for at once.
    background_.on_queued(port, response);
  }
}

void RdmTransactions::AddPoll(const RdmPort& port, const rdm::Uid& device) {
  ports_[port].push_back({.query = {.kind = RdmQuery::Kind::kGet,
                                    .uid = device,
                                    .pid = rdm::kPidQueuedMessage,
                                    .data = {}},
                          .source = SourceId::kNone,
                          .done = nullptr,
                          .poll = true,
                          .background = true,
                          .transactions = {},
                          .data = {}});
}

void RdmTransactions::Poll(absl::Time now) {
  if (!background_.devices || now < next_poll_) return;
  const bool first = next_poll_ == absl::InfinitePast();
  next_poll_ = now + kBackgroundPoll;
  std::map<RdmPort, std::vector<rdm::Uid>> by_port;
  std::set<rdm::Uid> present;
  for (const RdmDevice& device : background_.devices()) {
    present.insert(device.uid);
    if (!without_queue_.contains(device.uid)) {
      by_port[device.port].push_back(device.uid);
    }
  }
  // Only what is still there: anybody on the network can list devices.
  std::erase_if(without_queue_,
                [&](const rdm::Uid& uid) { return !present.contains(uid); });
  std::erase_if(turns_, [&](const auto& entry) {
    return !by_port.contains(entry.first);
  });
  polling_ = !by_port.empty();
  if (first) return;  // the devices are asked from one interval in
  for (auto& [port, uids] : by_port) {
    if (ports_.contains(port)) continue;  // requests first
    std::ranges::sort(uids);
    size_t& turn = turns_[port];
    turn %= uids.size();
    AddPoll(port, uids[turn++]);
  }
}

void RdmTransactions::OnPolled(const RdmPort& port, Queue& queue,
                               Queue::iterator it,
                               const rdm::Response& response) {
  Transaction& t = *it;
  const rdm::Uid device = t.query.uid;
  switch (response.type) {
    case rdm::ResponseType::kNack:
      if (response.pid == rdm::kPidQueuedMessage) without_queue_.insert(device);
      break;
    case rdm::ResponseType::kAckTimer:
      break;  // asked again at its next turn
    case rdm::ResponseType::kAckOverflow:
      t.data.insert(t.data.end(), response.data.begin(), response.data.end());
      if (t.data.size() <= kMaxRdmAnswer) return;  // the next part
      break;
    case rdm::ResponseType::kAck: {
      t.data.insert(t.data.end(), response.data.begin(), response.data.end());
      const bool empty =
          (response.pid == rdm::kPidStatusMessages && t.data.empty()) ||
          response.pid == rdm::kPidQueuedMessage;
      if (!empty && t.data.size() <= kMaxRdmAnswer && background_.on_queued) {
        rdm::Response whole = response;
        whole.data = t.data;
        background_.on_queued(port, whole);
      }
      break;
    }
  }
  const bool more = response.message_count > 0 &&
                    response.type != rdm::ResponseType::kNack &&
                    response.type != rdm::ResponseType::kAckTimer;
  queue.erase(it);
  if (more) AddPoll(port, device);  // at once
}

absl::Time RdmTransactions::Tick(absl::Time now) {
  Poll(now);
  absl::Time next = polling_ ? next_poll_ : absl::InfiniteFuture();
  for (auto& [port, queue] : ports_) {
    if (const auto it = FindInFlight(queue);
        it != queue.end() && it->sent_at + kResponseTimeout <= now) {
      if (it->transactions.size() < kTries) {
        retries_.Add();
        Send(port, *it, now);
      } else {
        Finish(queue, it, RdmResult::Outcome::kNoAnswer, {});
      }
    }
    for (auto it = queue.begin(); it != queue.end();) {
      const auto current = it++;
      if (!InFlight(*current) && current->give_up <= now) {
        Finish(queue, current, RdmResult::Outcome::kBusy, {});
      }
    }
    if (const auto it = FindNext(queue, now); it != queue.end()) {
      Send(port, *it, now);
    }
    for (const Transaction& t : queue) {
      if (InFlight(t)) {
        next = std::min(next, t.sent_at + kResponseTimeout);
      } else if (t.ready > now) {
        next = std::min({next, t.ready, t.give_up});
      }
    }
  }
  std::erase_if(ports_, [](const auto& entry) { return entry.second.empty(); });
  return next;
}

}  // namespace wsc_server
