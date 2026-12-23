#include "src/usb_dmx/port_driver.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "src/usb_dmx/codec/enttec_pro.h"
#include "src/usb_dmx/codec/open_dmx.h"
#include "src/usb_dmx/widget.h"
#include "src/usb_dmx/widget_rdm.h"

namespace wsc_server::usb_dmx {
namespace {

const absl::Duration kWriteTimeout = absl::Milliseconds(100);
// Two frames and a bit.
constexpr std::chrono::milliseconds kDmxBetweenRdm{50};
constexpr size_t kMaxRdmRequests = 16;

// The Pro-framed label that sends DMX on a widget's port.
uint8_t DmxLabel(WidgetKind kind, uint8_t port) {
  if (kind == WidgetKind::kDmxKingUltra) return pro::kDmxKingSendDmx + port;
  return port == 0 ? pro::kSendDmx : pro::kSendDmxPort2;
}

}  // namespace

PortDriver::PortDriver(DeviceShape shape, std::unique_ptr<SerialPort> port,
                       absl::AnyInvocable<void(absl::Status)> on_error,
                       std::optional<RdmHooks> rdm)
    : shape_(std::move(shape)),
      port_(std::move(port)),
      on_error_(std::move(on_error)),
      rdm_hooks_(std::move(rdm)),
      mailboxes_(shape_.outputs.size()),
      thread_([this](std::stop_token stop) { Run(std::move(stop)); }) {}

PortDriver::~PortDriver() {
  thread_.request_stop();
  thread_.join();
}

void PortDriver::Send(size_t output, std::span<const uint8_t> slots) {
  {
    const std::scoped_lock lock(mu_);
    if (output >= mailboxes_.size()) return;
    Mailbox& box = mailboxes_[output];
    box.size = std::min(slots.size(), box.slots.size());
    std::copy_n(slots.begin(), box.size, box.slots.begin());
    ++box.sequence;
    box.released = false;
  }
  changed_.notify_one();
}

void PortDriver::Release(size_t output) {
  const std::scoped_lock lock(mu_);
  if (output < mailboxes_.size()) mailboxes_[output].released = true;
}

void PortDriver::SendRdm(size_t output, std::vector<uint8_t> message) {
  {
    const std::scoped_lock lock(mu_);
    if (rdm_requests_.size() >= kMaxRdmRequests) return;  // it is sent again
    rdm_requests_.push_back({.output = output, .message = std::move(message)});
  }
  changed_.notify_one();
}

void PortDriver::Run(std::stop_token stop) {
  if (absl::Status status = port_->Configure({}); !status.ok()) {
    on_error_(std::move(status));
    return;
  }
  (void)port_->Purge();  // stale input from before; nothing to lose
  if (TraitsOf(shape_.kind).timing == Timing::kServer) {
    RunOpenDmx(std::move(stop));
  } else {
    RunWidget(std::move(stop));
  }
}

void PortDriver::RunWidget(std::stop_token stop) {
  std::array<uint8_t, pro::kMaxMessageSize> message{};
  if (shape_.kind == WidgetKind::kEnttecProMk2 && shape_.outputs.size() > 1) {
    for (const auto& [label, data] :
         {std::pair{pro::kSetApiKey, std::span<const uint8_t>(pro::kMk2ApiKey)},
          std::pair{pro::kPortAssignment,
                    std::span<const uint8_t>(pro::kMk2BothPortsDmx)}}) {
      const size_t size = pro::EncodeMessage(label, data, message).value();
      if (!port_->Write(std::span(message).first(size), kWriteTimeout).ok()) {
        on_error_(
            absl::UnavailableError("cannot enable the Mk2's second port"));
        return;
      }
    }
  }
  using Clock = WidgetRdm::Clock;
  std::optional<WidgetRdm> widget_rdm;
  if (rdm_hooks_) {
    widget_rdm.emplace(*port_, shape_, *rdm_hooks_);
    if (!widget_rdm->Supported()) widget_rdm.reset();
  }
  // DMX gets this time after each RDM exchange.
  Clock::time_point rdm_from = Clock::now();

  std::vector<uint64_t> written(mailboxes_.size(), 0);
  std::vector<Mailbox> pending(mailboxes_.size());
  while (!stop.stop_requested()) {
    std::optional<RdmRequest> request;
    {
      std::unique_lock lock(mu_);
      if (!widget_rdm) rdm_requests_.clear();
      const size_t waiting = rdm_requests_.size();
      const auto has_news = [&] {
        if (rdm_requests_.size() != waiting) return true;
        for (size_t i = 0; i < mailboxes_.size(); ++i) {
          if (mailboxes_[i].sequence != written[i]) return true;
        }
        return false;
      };
      if (widget_rdm) {
        changed_.wait_until(
            lock, stop,
            waiting > 0 ? rdm_from : std::max(rdm_from, widget_rdm->due()),
            has_news);
      } else {
        changed_.wait(lock, stop, has_news);
      }
      if (stop.stop_requested()) return;
      pending = mailboxes_;
      if (widget_rdm && Clock::now() >= rdm_from && !rdm_requests_.empty()) {
        request = std::move(rdm_requests_.front());
        rdm_requests_.pop_front();
      }
    }
    absl::Status status = WriteFrames(pending, written);
    if (status.ok() && widget_rdm && Clock::now() >= rdm_from &&
        (request || widget_rdm->due() <= Clock::now())) {
      status = request ? widget_rdm->Request(request->output, request->message)
                       : widget_rdm->Discover();
      // The widget has stopped its DMX output: start it again.
      for (size_t i = 0; i < pending.size(); ++i) {
        if (pending[i].sequence == 0) continue;
        written[i] = 0;
        rdm_from = Clock::now() + kDmxBetweenRdm;
      }
      if (status.ok()) status = WriteFrames(pending, written);
    }
    if (!status.ok()) {
      on_error_(std::move(status));
      return;
    }
  }
}

absl::Status PortDriver::WriteFrames(std::span<const Mailbox> mailboxes,
                                     std::vector<uint64_t>& written) {
  std::array<uint8_t, pro::kMaxMessageSize> message{};
  for (size_t i = 0; i < mailboxes.size(); ++i) {
    const Mailbox& box = mailboxes[i];
    if (box.sequence == written[i]) continue;
    written[i] = box.sequence;
    const absl::StatusOr<size_t> size =
        pro::EncodeDmx(DmxLabel(shape_.kind, shape_.outputs[i]),
                       std::span(box.slots).first(box.size), message);
    if (!size.ok()) continue;  // Send() caps at 512 slots: cannot happen
    if (absl::Status status =
            port_->Write(std::span(message).first(*size), kWriteTimeout);
        !status.ok()) {
      return status;
    }
  }
  return absl::OkStatus();
}

void PortDriver::RunOpenDmx(std::stop_token stop) {
  const absl::Duration period = TraitsOf(shape_.kind).min_frame_interval;
  std::array<uint8_t, open_dmx::kMaxFrameSize> frame{};
  Mailbox box;
  while (!stop.stop_requested()) {
    {
      std::unique_lock lock(mu_);
      // The line stays quiet before the first frame and after a release.
      if (!changed_.wait(lock, stop, [&] {
            return mailboxes_[0].sequence != 0 && !mailboxes_[0].released;
          })) {
        return;
      }
      box = mailboxes_[0];
    }
    const size_t size =
        open_dmx::EncodeFrame(std::span(box.slots).first(box.size), frame)
            .value();
    const auto start = std::chrono::steady_clock::now();
    absl::Status status = port_->SetBreak(true);
    absl::SleepFor(open_dmx::kBreak);
    if (status.ok()) status = port_->SetBreak(false);
    absl::SleepFor(open_dmx::kMarkAfterBreak);
    if (status.ok()) {
      status = port_->Write(std::span(frame).first(size), kWriteTimeout);
    }
    if (!status.ok()) {
      on_error_(std::move(status));
      return;
    }
    // Write() returns before the bytes are on the wire: the next break must
    // not cut the end of this frame off.
    const absl::Duration wait =
        std::max(period, open_dmx::WireTime(size)) -
        absl::FromChrono(std::chrono::steady_clock::now() - start);
    std::unique_lock lock(mu_);
    changed_.wait_for(lock, stop, absl::ToChronoNanoseconds(wait),
                      [] { return false; });
  }
}

}  // namespace wsc_server::usb_dmx
