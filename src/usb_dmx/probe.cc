// The DMXKing probe after QLC+'s EnttecDMXUSBPro::detectDMXKingDevice()
// (Apache-2.0).
#include "src/usb_dmx/probe.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "src/usb_dmx/codec/enttec_pro.h"
#include "src/usb_dmx/hal/serial_port.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {
namespace {

constexpr int kReadAttempts = 10;
const absl::Duration kReadTimeout = absl::Milliseconds(10);
const absl::Duration kWriteTimeout = absl::Milliseconds(100);

}  // namespace

std::optional<std::vector<uint8_t>> Ask(SerialPort& port, uint8_t label,
                                        std::span<const uint8_t> data) {
  std::vector<uint8_t> request(pro::kOverhead + data.size());
  if (!pro::EncodeMessage(label, data, request).ok() ||
      !port.Write(request, kWriteTimeout).ok()) {
    return std::nullopt;
  }
  pro::ProReader reader;
  std::array<uint8_t, 256> chunk{};
  for (int attempt = 0; attempt < kReadAttempts; ++attempt) {
    const absl::StatusOr<size_t> n = port.Read(chunk, kReadTimeout);
    if (!n.ok()) return std::nullopt;
    reader.Append(std::span(chunk).first(*n));
    while (std::optional<pro::Message> message = reader.Next()) {
      if (message->label == label) return std::move(message->data);
    }
  }
  return std::nullopt;
}

std::optional<DmxKingInfo> ProbeDmxKing(SerialPort& port) {
  if (!port.Configure({}).ok() || !port.Purge().ok()) return std::nullopt;
  const auto manufacturer = Ask(port, pro::kDmxKingManufacturer);
  if (!manufacturer) return std::nullopt;
  const auto esta = pro::ParseDmxKingIdentity(*manufacturer);
  if (!esta.ok() || esta->id != pro::kDmxKingEstaId) return std::nullopt;

  DmxKingInfo info;
  if (const auto name = Ask(port, pro::kDmxKingDeviceName)) {
    if (const auto device = pro::ParseDmxKingIdentity(*name); device.ok()) {
      info.device_id = device->id;
      info.device_name = device->name;
    }
  }
  const auto count_reply = Ask(port, pro::kDmxKingPortCount);
  if (!count_reply) return info;
  const absl::StatusOr<uint8_t> count =
      pro::ParseDmxKingPortCount(*count_reply);
  if (!count.ok()) return info;
  if (const auto directions = Ask(port, pro::kDmxKingPortDirections)) {
    if (auto outputs = pro::ParseDmxKingOutputs(*directions, *count);
        outputs.ok()) {
      info.outputs = *std::move(outputs);
    }
  }
  return info;
}

DeviceShape DefaultShape(WidgetKind kind) {
  DeviceShape shape{.kind = kind, .outputs = {}};
  for (uint8_t i = 0; i < TraitsOf(kind).default_outputs; ++i) {
    shape.outputs.push_back(i);
  }
  return shape;
}

DeviceShape ShapeAfterProbe(const Classification& classification,
                            const std::optional<DmxKingInfo>& info) {
  if (classification.kind == WidgetKind::kDmxKingUltra) {  // ultraDMX MAX
    return {.kind = WidgetKind::kDmxKingUltra,
            .outputs = info ? info->outputs : std::vector<uint8_t>{}};
  }
  if (info && info->device_id == pro::kUltraDmxProDeviceId) {
    return {.kind = WidgetKind::kDmxKingUltra, .outputs = {0, 1}};
  }
  DeviceShape shape = DefaultShape(WidgetKind::kEnttecPro);
  shape.rdm = info && info->device_id == pro::kUltraDmxRdmDeviceId;
  return shape;
}

}  // namespace wsc_server::usb_dmx
