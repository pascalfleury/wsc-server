#ifndef WSC_SERVER_TESTS_RTC_CLIENT_H_
#define WSC_SERVER_TESTS_RTC_CLIENT_H_

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/container/flat_hash_map.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "nlohmann/json.hpp"
#include "rtc/rtc.h"

namespace wsc_server {

// Upper bound only; handshakes take ~30 ms (~40 ms under ThreadSanitizer,
// after the warm-up in SetUpTestSuite).
inline constexpr absl::Duration kRtcWait = absl::Seconds(10);

// A WebRTC client: signalling over a WebSocket, then WSC over data channels.
class RtcClient {
 public:
  RtcClient(const std::string& url, std::vector<std::string> labels)
      : labels_(std::move(labels)), ws_(rtcCreateWebSocket(url.c_str())) {
    rtcSetUserPointer(ws_, this);
    rtcSetOpenCallback(
        ws_, [](int, void* p) { static_cast<RtcClient*>(p)->Offer(); });
    rtcSetMessageCallback(ws_, [](int, const char* data, int size, void* p) {
      if (size < 0) static_cast<RtcClient*>(p)->OnSignal(data);
    });
  }
  ~RtcClient() {
    for (const auto& [label, dc] : channels_) rtcDeleteDataChannel(dc);
    if (pc_ >= 0) rtcDeletePeerConnection(pc_);
    rtcDeleteWebSocket(ws_);
  }

  bool WaitOpen(size_t n, absl::Duration wait = kRtcWait) {
    absl::MutexLock lock(mutex_);
    auto done = [this, n] { return open_ >= n; };
    return mutex_.AwaitWithTimeout(absl::Condition(&done), wait);
  }
  bool WaitReceived(size_t n) {
    absl::MutexLock lock(mutex_);
    auto done = [this, n] { return received_.size() >= n; };
    return mutex_.AwaitWithTimeout(absl::Condition(&done), kRtcWait);
  }

  void Send(std::string_view label, std::span<const uint8_t> bytes) {
    rtcSendMessage(channels_.at(std::string(label)),
                   reinterpret_cast<const char*>(bytes.data()),
                   static_cast<int>(bytes.size()));
  }

  // The n-th received packet and the label of the channel it came on.
  std::pair<std::string, std::vector<uint8_t>> Received(size_t n) {
    absl::MutexLock lock(mutex_);
    return received_.at(n);
  }

 private:
  void Offer() {
    rtcConfiguration config{};
    pc_ = rtcCreatePeerConnection(&config);
    rtcSetUserPointer(pc_, this);
    rtcSetLocalDescriptionCallback(
        pc_, [](int, const char* sdp, const char* type, void* p) {
          auto* self = static_cast<RtcClient*>(p);
          const std::string text =
              nlohmann::json{{"type", "offer"},
                             {"offer", {{"type", type}, {"sdp", sdp}}}}
                  .dump();
          rtcSendMessage(self->ws_, text.c_str(), -1);
        });
    rtcSetLocalCandidateCallback(
        pc_, [](int, const char* cand, const char* mid, void* p) {
          auto* self = static_cast<RtcClient*>(p);
          const std::string text = nlohmann::json{
              {"type", "ice"},
              {"candidate",
               {{"candidate", cand},
                {"sdpMid", mid},
                {"sdpMLineIndex", 0}}}}.dump();
          rtcSendMessage(self->ws_, text.c_str(), -1);
        });
    for (const std::string& label : labels_) {
      const int dc = rtcCreateDataChannel(pc_, label.c_str());
      channels_.emplace(label, dc);
      labels_by_id_.emplace(dc, label);
      rtcSetUserPointer(dc, this);
      rtcSetOpenCallback(dc, [](int, void* p) {
        auto* self = static_cast<RtcClient*>(p);
        absl::MutexLock lock(self->mutex_);
        ++self->open_;
      });
      rtcSetMessageCallback(dc, [](int id, const char* data, int size,
                                   void* p) {
        if (size < 0) return;
        auto* self = static_cast<RtcClient*>(p);
        absl::MutexLock lock(self->mutex_);
        self->received_.emplace_back(self->labels_by_id_.at(id),
                                     std::vector<uint8_t>(data, data + size));
      });
    }
  }

  void OnSignal(const char* text) {
    const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
    if (!json.is_object() || !json.contains("type")) return;
    if (json["type"] == "answer") {
      const std::string sdp = json["answer"]["sdp"].get<std::string>();
      rtcSetRemoteDescription(pc_, sdp.c_str(), "answer");
    } else if (json["type"] == "ice") {
      const std::string cand =
          json["candidate"]["candidate"].get<std::string>();
      const std::string mid = json["candidate"]["sdpMid"].get<std::string>();
      rtcAddRemoteCandidate(pc_, cand.c_str(), mid.c_str());
    }
  }

  // Written before any data channel callback can run, then read-only.
  std::vector<std::string> labels_;
  absl::flat_hash_map<std::string, int> channels_;
  absl::flat_hash_map<int, std::string> labels_by_id_;
  int ws_;
  int pc_ = -1;

  absl::Mutex mutex_;
  size_t open_ ABSL_GUARDED_BY(mutex_) = 0;
  std::vector<std::pair<std::string, std::vector<uint8_t>>> received_
      ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server

#endif  // WSC_SERVER_TESTS_RTC_CLIENT_H_
