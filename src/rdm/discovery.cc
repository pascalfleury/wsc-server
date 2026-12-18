#include "src/rdm/discovery.h"

#include <cstdint>
#include <optional>
#include <set>
#include <span>

#include "src/rdm/rdm.h"

namespace wsc_server::rdm {
namespace {

// The highest UID that is not a broadcast.
constexpr uint64_t kLastUid = 0xFFFFFFFFFFFE;

Uid FromNumber(uint64_t number) {
  return {.manufacturer = static_cast<uint16_t>(number >> 32),
          .device = static_cast<uint32_t>(number)};
}

}  // namespace

Discovery::Step Discovery::Next() {
  ++transaction_;
  if (unmutes_left_ > 0) {
    if (--unmutes_left_ == 0) {
      ranges_.push_back({.lower = 0, .upper = kLastUid});
    }
    last_ = Kind::kUnmute;
    return {.kind = last_,
            .message = EncodeUnmuteAll(controller_, transaction_)};
  }
  if (!searching()) {
    if (const std::optional<Uid> uid =
            check_next_ ? NextToCheck() : std::nullopt) {
      mute_ = {.uid = *uid};
    } else {
      muted_.clear();
      garbled_ = 0;
      ranges_.push_back({.lower = 0, .upper = kLastUid});
    }
    check_next_ = !check_next_;
  }
  if (mute_) {
    last_ = Kind::kMute;
    return {.kind = last_,
            .message = EncodeMute(controller_, mute_->uid, transaction_)};
  }
  last_ = Kind::kBranch;
  const Range& range = ranges_.back();
  return {.kind = last_,
          .message = EncodeBranch(controller_, FromNumber(range.lower),
                                  FromNumber(range.upper), transaction_)};
}

void Discovery::OnAnswer(std::span<const uint8_t> answer) {
  if (last_ == Kind::kMute && mute_ && OnMuteAnswer(*mute_, answer)) {
    mute_.reset();
  }
  if (last_ == Kind::kBranch && !ranges_.empty()) OnBranchAnswer(answer);
}

bool Discovery::OnMuteAnswer(Mute& mute, std::span<const uint8_t> answer) {
  const Uid uid = mute.uid;
  if (IsMuteAnswer(answer, controller_, uid)) {
    devices_.insert(uid);
    lost_.erase(uid);
  } else if (++mute.tries < kMuteTries && !lost_.contains(uid)) {
    return false;  // once more
  } else if (devices_.erase(uid) > 0 && lost_.size() < kMaxDevices) {
    lost_.insert(uid);
  }
  // Also without an answer: the search must not try it again and again.
  muted_.insert(uid);
  return true;
}

void Discovery::OnBranchAnswer(std::span<const uint8_t> answer) {
  const Range range = ranges_.back();
  if (answer.empty()) {
    ranges_.pop_back();
    return;
  }
  const std::optional<Uid> uid = DecodeBranchAnswer(answer);
  if (uid) {
    const uint64_t number = ToNumber(*uid);
    if (number < range.lower || number > range.upper) {
      ranges_.pop_back();  // a device that answers every question
      return;
    }
    if (!muted_.contains(*uid)) {
      if (muted_.size() >= kMaxDevices || IsBroadcast(*uid)) {
        ranges_.clear();
      } else {
        mute_ = {.uid = *uid};
      }
      return;
    }
    // It answers although it is muted, and may hide others.
  }
  if (range.lower == range.upper) {
    // One UID cannot collide: a device that answers wrongly, or noise.
    ranges_.pop_back();
    if (!uid && ++garbled_ >= kMaxGarbled) ranges_.clear();
    return;
  }
  const uint64_t middle = range.lower + (range.upper - range.lower) / 2;
  ranges_.back() = {.lower = middle + 1, .upper = range.upper};
  ranges_.push_back({.lower = range.lower, .upper = middle});
}

std::optional<Uid> Discovery::NextToCheck() {
  // The first one after the last, over both sets.
  std::optional<Uid> next;
  for (const bool after : {true, false}) {
    for (const std::set<Uid>* uids : {&devices_, &lost_}) {
      const auto it = after ? uids->upper_bound(last_checked_) : uids->begin();
      if (it != uids->end() && (!next || *it < *next)) next = *it;
    }
    if (next) break;
  }
  if (next) last_checked_ = *next;
  return next;
}

}  // namespace wsc_server::rdm
