#ifndef WSC_SERVER_SRC_RDM_DISCOVERY_H_
#define WSC_SERVER_SRC_RDM_DISCOVERY_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include "src/rdm/rdm.h"

namespace wsc_server::rdm {

// Finds the devices on one line (E1.20, section 7) and then watches them:
// asks for a range of UIDs, mutes the device that answers, and halves the
// range while answers collide. Once the line is silent, it asks in turns
// whether there is somebody new and whether one known device still answers.
// Pure logic: the caller sends what Next() gives, one message at a time, and
// reports the answer. Not thread-safe.
class Discovery {
 public:
  // Anybody can send anything on a line: how much one search may find.
  static constexpr size_t kMaxDevices = 512;
  static constexpr int kMuteTries = 3;
  // Single UIDs with an answer that does not decode, in one search: one is a
  // device that answers wrongly, many are noise on the line.
  static constexpr int kMaxGarbled = 8;

  // Sends as `controller`.
  explicit Discovery(const Uid& controller) : controller_(controller) {}

  enum class Kind : uint8_t {
    kBranch,  // any bytes may come back
    kMute,    // an RDM message comes back
    kUnmute,  // none answers
  };
  struct Step {
    Kind kind;
    std::vector<uint8_t> message;
  };
  Step Next();
  // What came back for the last Next(); empty: nothing.
  void OnAnswer(std::span<const uint8_t> answer);

  // Whether there is more to send at once. Else the next step can wait a
  // while.
  [[nodiscard]] bool searching() const {
    return unmutes_left_ > 0 || mute_ || !ranges_.empty();
  }
  // The devices that answer, as far as known.
  [[nodiscard]] const std::set<Uid>& devices() const { return devices_; }

 private:
  struct Range {
    uint64_t lower;
    uint64_t upper;
  };
  struct Mute {
    Uid uid;
    int tries = 0;
  };

  void OnBranchAnswer(std::span<const uint8_t> answer);
  // Returns whether `mute` is done.
  bool OnMuteAnswer(Mute& mute, std::span<const uint8_t> answer);
  // The next device to check, in turn.
  std::optional<Uid> NextToCheck();

  const Uid controller_;
  uint8_t transaction_ = 0;
  Kind last_ = Kind::kUnmute;
  // Devices stay muted when a controller leaves. The request has no answer,
  // so it is sent a few times.
  int unmutes_left_ = 3;
  std::optional<Mute> mute_;   // to be muted, before the search goes on
  std::vector<Range> ranges_;  // still to search, the last one first
  std::set<Uid> muted_;        // in this search: these must be silent
  int garbled_ = 0;            // in this search
  std::set<Uid> devices_;
  // Were there and are gone. One that kept its power is still muted when it
  // comes back, so only a question to itself finds it.
  std::set<Uid> lost_;
  bool check_next_ = false;  // check a device, not for new ones
  Uid last_checked_;
};

}  // namespace wsc_server::rdm

#endif  // WSC_SERVER_SRC_RDM_DISCOVERY_H_
