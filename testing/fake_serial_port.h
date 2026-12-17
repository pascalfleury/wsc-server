#ifndef WSC_SERVER_TESTING_FAKE_SERIAL_PORT_H_
#define WSC_SERVER_TESTING_FAKE_SERIAL_PORT_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "src/usb_dmx/hal/serial_port.h"

namespace wsc_server::usb_dmx {

// What a driver did to a serial line, in order.
struct SerialEvent {
  enum class Kind : uint8_t { kConfigure, kBreakOn, kBreakOff, kWrite, kPurge };
  Kind kind;
  std::vector<uint8_t> bytes;  // kWrite only
  friend bool operator==(const SerialEvent&, const SerialEvent&) = default;
};

// The device end of a fake serial port; shared by the test and every
// FakeSerialPort opened on it. Thread-safe: drivers run on their own threads.
class FakeSerialLine {
 public:
  // Writing exactly `request` makes the device answer `reply`.
  void ReplyTo(std::vector<uint8_t> request, std::vector<uint8_t> reply) {
    const absl::MutexLock lock(mu_);
    replies_[std::move(request)] = std::move(reply);
  }
  // `answer` gives the device's reply to each write without a ReplyTo().
  void ReplyWith(
      std::function<std::vector<uint8_t>(std::span<const uint8_t>)> answer) {
    const absl::MutexLock lock(mu_);
    answer_ = std::move(answer);
  }
  void FailWrites(bool fail) {
    const absl::MutexLock lock(mu_);
    fail_writes_ = fail;
  }
  // While held, Write() blocks: the writer is caught mid-frame.
  void HoldWrites(bool hold) {
    const absl::MutexLock lock(mu_);
    writes_open_ = !hold;
  }
  std::vector<SerialEvent> events() const {
    const absl::MutexLock lock(mu_);
    return events_;
  }
  SerialSettings settings() const {
    const absl::MutexLock lock(mu_);
    return settings_;
  }
  // Blocks until `count` events have been recorded, or 5 s have passed.
  bool AwaitEvents(size_t count) const {
    const absl::MutexLock lock(mu_);
    const auto enough = [this, count]() ABSL_SHARED_LOCKS_REQUIRED(mu_) {
      return events_.size() >= count;
    };
    return mu_.AwaitWithTimeout(absl::Condition(&enough), absl::Seconds(5));
  }

  // Called by FakeSerialPort.
  void Record(SerialEvent event) {
    const absl::MutexLock lock(mu_);
    events_.push_back(std::move(event));
  }
  void SetSettings(const SerialSettings& settings) {
    const absl::MutexLock lock(mu_);
    settings_ = settings;
    events_.push_back({SerialEvent::Kind::kConfigure, {}});
  }
  absl::Status Write(std::span<const uint8_t> bytes) {
    const absl::MutexLock lock(mu_);
    mu_.Await(absl::Condition(&writes_open_));
    if (fail_writes_) return absl::UnavailableError("fake write failure");
    std::vector<uint8_t> written(bytes.begin(), bytes.end());
    if (const auto it = replies_.find(written); it != replies_.end()) {
      pending_.insert(pending_.end(), it->second.begin(), it->second.end());
    } else if (answer_) {
      const std::vector<uint8_t> reply = answer_(bytes);
      pending_.insert(pending_.end(), reply.begin(), reply.end());
    }
    events_.push_back({SerialEvent::Kind::kWrite, std::move(written)});
    return absl::OkStatus();
  }
  size_t Read(std::span<uint8_t> into) {
    const absl::MutexLock lock(mu_);
    const size_t n = std::min(into.size(), pending_.size());
    std::copy_n(pending_.begin(), n, into.begin());
    pending_.erase(pending_.begin(),
                   pending_.begin() + static_cast<ptrdiff_t>(n));
    return n;
  }
  void Purge() {
    const absl::MutexLock lock(mu_);
    pending_.clear();
    events_.push_back({SerialEvent::Kind::kPurge, {}});
  }

 private:
  mutable absl::Mutex mu_;
  std::vector<SerialEvent> events_ ABSL_GUARDED_BY(mu_);
  absl::flat_hash_map<std::vector<uint8_t>, std::vector<uint8_t>> replies_
      ABSL_GUARDED_BY(mu_);
  std::function<std::vector<uint8_t>(std::span<const uint8_t>)> answer_
      ABSL_GUARDED_BY(mu_);
  std::deque<uint8_t> pending_ ABSL_GUARDED_BY(mu_);
  SerialSettings settings_ ABSL_GUARDED_BY(mu_);
  bool fail_writes_ ABSL_GUARDED_BY(mu_) = false;
  bool writes_open_ ABSL_GUARDED_BY(mu_) = true;
};

// Reads never wait: what the device has not answered yet reads as 0 bytes.
class FakeSerialPort final : public SerialPort {
 public:
  explicit FakeSerialPort(std::shared_ptr<FakeSerialLine> line)
      : line_(std::move(line)) {}

  absl::Status Configure(const SerialSettings& settings) override {
    line_->SetSettings(settings);
    return absl::OkStatus();
  }
  absl::Status SetBreak(bool on) override {
    line_->Record({.kind = on ? SerialEvent::Kind::kBreakOn
                              : SerialEvent::Kind::kBreakOff,
                   .bytes = {}});
    return absl::OkStatus();
  }
  absl::Status Write(std::span<const uint8_t> bytes,
                     absl::Duration /*timeout*/) override {
    return line_->Write(bytes);
  }
  absl::StatusOr<size_t> Read(std::span<uint8_t> into,
                              absl::Duration /*timeout*/) override {
    return line_->Read(into);
  }
  absl::Status Purge() override {
    line_->Purge();
    return absl::OkStatus();
  }

 private:
  std::shared_ptr<FakeSerialLine> line_;
};

// Opens FakeSerialPorts on the lines the test created. Thread-safe.
class FakeSerialPortOpener final : public SerialPortOpener {
 public:
  std::shared_ptr<FakeSerialLine> Line(const std::string& path) {
    const absl::MutexLock lock(mu_);
    auto& line = lines_[path];
    if (!line) line = std::make_shared<FakeSerialLine>();
    return line;
  }
  void Unplug(const std::string& path) {
    const absl::MutexLock lock(mu_);
    lines_.erase(path);
  }
  void FailOpen(const std::string& path, absl::Status status) {
    const absl::MutexLock lock(mu_);
    open_errors_[path] = std::move(status);
  }
  // While held, Open() blocks: a prober is caught before it starts.
  void HoldOpens(bool hold) {
    const absl::MutexLock lock(mu_);
    opens_open_ = !hold;
  }
  // Blocks until an Open() waits on HoldOpens(), or 5 s have passed.
  bool AwaitHeldOpen() const {
    const absl::MutexLock lock(mu_);
    return mu_.AwaitWithTimeout(absl::Condition(&open_waiting_),
                                absl::Seconds(5));
  }
  int opens() const {
    const absl::MutexLock lock(mu_);
    return opens_;
  }

  absl::StatusOr<std::unique_ptr<SerialPort>> Open(
      std::string_view port_path) override {
    const absl::MutexLock lock(mu_);
    open_waiting_ = !opens_open_;
    mu_.Await(absl::Condition(&opens_open_));
    open_waiting_ = false;
    if (const auto it = open_errors_.find(port_path);
        it != open_errors_.end()) {
      return it->second;
    }
    const auto it = lines_.find(port_path);
    if (it == lines_.end()) return absl::NotFoundError(std::string(port_path));
    ++opens_;
    return std::make_unique<FakeSerialPort>(it->second);
  }

 private:
  mutable absl::Mutex mu_;
  absl::flat_hash_map<std::string, std::shared_ptr<FakeSerialLine>> lines_
      ABSL_GUARDED_BY(mu_);
  absl::flat_hash_map<std::string, absl::Status> open_errors_
      ABSL_GUARDED_BY(mu_);
  int opens_ ABSL_GUARDED_BY(mu_) = 0;
  bool opens_open_ ABSL_GUARDED_BY(mu_) = true;
  bool open_waiting_ ABSL_GUARDED_BY(mu_) = false;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_TESTING_FAKE_SERIAL_PORT_H_
