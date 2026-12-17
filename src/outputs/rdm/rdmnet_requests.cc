#include "src/outputs/rdm/rdmnet_requests.h"

#include <cstdint>
#include <utility>
#include <vector>

#include "absl/time/time.h"

namespace wsc_server {

using Outcome = RdmResult::Outcome;

bool RdmnetRequests::Add(uint32_t id, SourceId source, absl::Time now,
                         Done done) {
  if (waiting_.size() >= kMaxWaiting) {
    done({.outcome = Outcome::kBusy, .data = {}});
    return false;
  }
  waiting_.insert_or_assign(id, Request{.source = source,
                                        .give_up = now + kGiveUp,
                                        .done = std::move(done)});
  return true;
}

void RdmnetRequests::Remove(SourceId source) {
  std::erase_if(waiting_, [source](const auto& entry) {
    return entry.second.source == source;
  });
}

bool RdmnetRequests::OnAnswer(const rdmnet::Answer& answer) {
  if (!answer.sequence) return false;
  auto node = waiting_.extract(*answer.sequence);
  if (node.empty()) return false;
  RdmResult result = {.outcome = answer.nack ? Outcome::kNack : Outcome::kAck,
                      .data = answer.data};
  if (result.data.size() > kMaxRdmAnswer) {
    result.data.resize(kMaxRdmAnswer);
    result.outcome = Outcome::kTruncated;
  }
  node.mapped().done(std::move(result));
  return true;
}

void RdmnetRequests::OnNoAnswer(uint32_t id) {
  if (auto node = waiting_.extract(id); !node.empty()) {
    node.mapped().done({.outcome = Outcome::kNoAnswer, .data = {}});
  }
}

void RdmnetRequests::FailAll() {
  while (!waiting_.empty()) OnNoAnswer(waiting_.begin()->first);
}

absl::Time RdmnetRequests::Tick(absl::Time now) {
  while (!waiting_.empty() && waiting_.begin()->second.give_up <= now) {
    auto node = waiting_.extract(waiting_.begin());
    node.mapped().done({.outcome = Outcome::kBusy, .data = {}});
  }
  return waiting_.empty() ? absl::InfiniteFuture()
                          : waiting_.begin()->second.give_up;
}

}  // namespace wsc_server
