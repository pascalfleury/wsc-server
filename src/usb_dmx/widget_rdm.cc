// What the widgets answer after OLA's EnttecUsbProWidget.cpp and Enttec's "DMX
// USB Pro Widget API Specification 1.44".
#include "src/usb_dmx/widget_rdm.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {
namespace {

using Kind = rdm::Discovery::Kind;

constexpr uint8_t kRdmStartCode = 0xCC;
constexpr uint16_t kFirstRdmFirmware = 0x0204;
// From here on, a search question that got an answer has no timeout message.
constexpr uint16_t kNoTimeoutFirmware = 0x040F;
const absl::Duration kWriteTimeout = absl::Milliseconds(100);

struct Labels {
  uint8_t send;
  uint8_t discover;
  uint8_t timeout;
};

Labels LabelsOf(uint8_t port) {
  if (port == 0) {
    return {.send = pro::kSendRdm,
            .discover = pro::kSendRdmDiscovery,
            .timeout = pro::kRdmTimeout};
  }
  return {.send = pro::kSendRdmPort2,
          .discover = pro::kSendRdmDiscoveryPort2,
          .timeout = pro::kRdmTimeoutPort2};
}

// Whether a message with this label has bytes that the port received.
bool IsReceived(uint8_t label, uint8_t port) {
  if (label == pro::kReceivedPacket) return true;
  // The second port's label depends on the API key and is not documented for
  // ours; all labels of that port have the top bit set.
  return port != 0 && label >= 0x80 && label != pro::kReceivedMidi;
}

}  // namespace

WidgetRdm::WidgetRdm(SerialPort& port, const DeviceShape& shape,
                     RdmHooks& hooks)
    : port_(port), shape_(shape), hooks_(hooks) {
  const Clock::time_point now = Clock::now();
  for (size_t i = 0; i < shape_.outputs.size(); ++i) {
    lines_.push_back({.discovery = rdm::Discovery(hooks_.controller),
                      .due = now,
                      .search_start = now});
  }
}

bool WidgetRdm::Supported() {
  const std::string_view name = TraitsOf(shape_.kind).name;
  if (shape_.kind != WidgetKind::kEnttecPro &&
      shape_.kind != WidgetKind::kEnttecProMk2) {
    LOG(INFO) << "USB DMX: no RDM on a " << name;
    return false;
  }
  // The size of the user data to return: none.
  constexpr std::array<uint8_t, 2> kNoUserData = {0, 0};
  const std::optional<std::vector<uint8_t>> parameters =
      Ask(port_, pro::kGetParameters, kNoUserData);
  uint16_t firmware = 0;
  if (parameters && parameters->size() >= 2) {
    firmware =
        static_cast<uint16_t>(((*parameters)[1] << 8) | (*parameters)[0]);
  }
  timeout_after_branch_ = firmware < kNoTimeoutFirmware;
  const bool supported = shape_.rdm || firmware >= kFirstRdmFirmware;
  LOG(INFO) << "USB DMX: " << name << " with firmware " << (firmware >> 8)
            << "." << (firmware & 0xFF)
            << (supported ? " does RDM" : " does no RDM; it needs 2.4");
  return supported;
}

WidgetRdm::Clock::time_point WidgetRdm::due() const {
  Clock::time_point due = Clock::time_point::max();
  for (const Line& line : lines_) due = std::min(due, line.due);
  return due;
}

absl::Status WidgetRdm::Discover() {
  const auto line = std::ranges::min_element(lines_, {}, &Line::due);
  if (line == lines_.end()) return absl::OkStatus();
  const auto output = static_cast<size_t>(line - lines_.begin());
  const std::set<rdm::Uid>& devices = line->discovery.devices();
  const size_t before = devices.size();
  if (!line->discovery.searching()) {
    line->search_start = Clock::now();
    line->search_found = false;
  }
  const rdm::Discovery::Step step = line->discovery.Next();
  const absl::StatusOr<std::vector<uint8_t>> answer =
      Exchange(output, step.kind, step.message);
  if (!answer.ok()) return answer.status();
  line->discovery.OnAnswer(*answer);
  line->search_found = line->search_found || devices.size() > before;

  const Clock::time_point now = Clock::now();
  line->due = now;
  const bool done = !line->discovery.searching();
  if (done) {
    // Noise, or a device that is never silent, takes a long search each time:
    // the line must not be busy with that.
    const Clock::duration search = now - line->search_start;
    line->due += line->search_found
                     ? kCheckInterval
                     : std::max<Clock::duration>(kCheckInterval, 10 * search);
  }
  if (done || devices.size() != before) {
    hooks_.on_devices(output, {devices.begin(), devices.end()});
  }
  return absl::OkStatus();
}

absl::Status WidgetRdm::Request(size_t output,
                                std::span<const uint8_t> message) {
  if (output >= lines_.size()) return absl::OkStatus();
  // Only a kMute has an answer to return; that of a GET or SET is reported.
  return Exchange(output, Kind::kUnmute, message).status();
}

absl::StatusOr<std::vector<uint8_t>> WidgetRdm::Exchange(
    size_t output, Kind kind, std::span<const uint8_t> data) {
  const uint8_t port = shape_.outputs[output];
  const Labels labels = LabelsOf(port);
  std::vector<uint8_t> packet = {kRdmStartCode};
  packet.insert(packet.end(), data.begin(), data.end());
  std::array<uint8_t, pro::kMaxMessageSize> message{};
  const absl::StatusOr<size_t> size = pro::EncodeMessage(
      kind == Kind::kBranch ? labels.discover : labels.send, packet, message);
  if (!size.ok()) return size.status();
  if (absl::Status status =
          port_.Write(std::span(message).first(*size), kWriteTimeout);
      !status.ok()) {
    return status;
  }

  std::vector<uint8_t> answer;
  std::array<uint8_t, 600> chunk{};
  const Clock::time_point deadline = Clock::now() + hooks_.answer_timeout;
  while (true) {
    while (const std::optional<pro::Message> reply = reader_.Next()) {
      if (reply->label == labels.timeout) return answer;
      if (!IsReceived(reply->label, port) || reply->data.empty()) continue;
      // A status byte, then the bytes on the line.
      const bool good = reply->data[0] == 0;
      const std::span<const uint8_t> bytes = std::span(reply->data).subspan(1);
      if (kind == Kind::kBranch) {
        if (answer.empty()) {
          answer.assign(bytes.begin(), bytes.end());
          if (!good) answer = {0};  // a collision
        }
        if (!timeout_after_branch_) return answer;
        continue;
      }
      if (!good || bytes.empty() || bytes[0] != kRdmStartCode) continue;
      answer.assign(bytes.begin() + 1, bytes.end());
      if (!rdm::DecodeResponse(answer).ok()) return answer;
      hooks_.on_message(output, answer);
      if (kind == Kind::kUnmute) return answer;
      answer.clear();  // late, from a request before this one
    }
    const Clock::duration left = deadline - Clock::now();
    if (left <= Clock::duration::zero()) return answer;
    const absl::StatusOr<size_t> n = port_.Read(chunk, absl::FromChrono(left));
    if (!n.ok()) return n.status();
    reader_.Append(std::span(chunk).first(*n));
  }
}

}  // namespace wsc_server::usb_dmx
