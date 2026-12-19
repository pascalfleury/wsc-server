#include "src/outputs/rdm/rdm_adapter.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc_server/packet_handler.h"
#include "src/outputs/rdm/rdm_query.h"

namespace wsc_server {

rdm::Uid ServerRdmUid(const Uuid& server_id) {
  constexpr uint16_t kEstaPrototype = 0x7FF0;
  const std::array<uint8_t, 16> hash =
      Uuid::FromName(server_id, "rdm-uid").bytes();
  // The top bit stays clear, so it never looks like a broadcast.
  return {.manufacturer = kEstaPrototype,
          .device = (uint32_t{hash[0]} << 24 | uint32_t{hash[1]} << 16 |
                     uint32_t{hash[2]} << 8 | uint32_t{hash[3]}) &
                    0x7FFFFFFF};
}

RdmAdapter::RdmAdapter(const asio::any_io_executor& executor,
                       const Clock& clock, RdmConfig config,
                       DatagramSender& sender,
                       usb_dmx::DmxPortDirectory& usb_ports,
                       rdmnet::CommandSender* rdmnet, Metrics& metrics)
    : strand_(asio::make_strand(executor)),
      timer_(strand_, [this] { Tick(); }),
      clock_(clock),
      config_(std::move(config)),
      sender_(sender),
      usb_ports_(usb_ports),
      devices_(config_.excluded, sender, config_.max_devices),
      transactions_(
          config_.server,
          [this](const RdmPort& port, std::span<const uint8_t> message) {
            return Send(port, message);
          },
          metrics,
          {.devices =
               [this] {
                 // RDMnet devices report their changes themselves.
                 std::vector<RdmDevice> list = devices_.List(std::nullopt);
                 const std::vector<RdmDevice> usb = UsbDevicesOf(RdmQuery{});
                 list.insert(list.end(), usb.begin(), usb.end());
                 return list;
               },
           .on_queued =
               [this](const RdmPort& /*port*/, const rdm::Response& response) {
                 if (!config_.on_parameter) return;
                 config_.on_parameter(
                     {.uid = response.source,
                      .sub_device = response.sub_device,
                      .pid = response.pid,
                      .data = {response.data.begin(), response.data.end()}});
               }}),
      rdmnet_(rdmnet),
      rdmnet_devices_(
          [this](rdmnet::Command command) {
            rdmnet_->Send(++last_command_, std::move(command));
          },
          config_.max_devices),
      applied_(metrics.At({"outputs", "rdm", "applied"})),
      rejected_(metrics.At({"outputs", "rdm", "rejected"})) {}

void RdmAdapter::Submit(Message message) {
  asio::post(strand_, [this, message = std::move(message)] {
    Handle(message);
    Tick();
  });
}

void RdmAdapter::RemoveSource(SourceId source) {
  asio::post(strand_, [this, source] {
    transactions_.Remove(source);
    rdmnet_requests_.Remove(source);
    Tick();
  });
}

void RdmAdapter::OnNode(const artnet::Node& node) {
  if (!config_.enabled || node.rdm_port_addresses.empty()) return;
  asio::post(strand_, [this, node] {
    devices_.OnNode(node, clock_.Now());
    Tick();
  });
}

void RdmAdapter::OnTodData(const std::array<uint8_t, 4>& from,
                           artnet::TodData tod) {
  if (!config_.enabled) return;
  asio::post(strand_, [this, from, tod = std::move(tod)] {
    devices_.OnTodData(from, tod, clock_.Now());
    Tick();
  });
}

void RdmAdapter::OnRdm(const std::array<uint8_t, 4>& from,
                       const artnet::RdmPacket& packet) {
  if (!config_.enabled) return;
  asio::post(
      strand_,
      [this,
       port = GatewayPort{.ip = from, .port_address = packet.port_address},
       message =
           std::vector<uint8_t>(packet.message.begin(), packet.message.end())] {
        transactions_.OnRdm(port, message, clock_.Now());
        Tick();
      });
}

void RdmAdapter::OnUsbRdm(uint32_t port_id, std::vector<uint8_t> message) {
  asio::post(strand_, [this, port_id, message = std::move(message)] {
    const auto found = usb_devices_.find(port_id);
    if (found == usb_devices_.end()) return;
    transactions_.OnRdm(found->second.port, message, clock_.Now());
    Tick();
  });
}

void RdmAdapter::OnUsbDevices(uint32_t port_id, std::vector<rdm::Uid> uids) {
  asio::post(strand_, [this, port_id, uids = std::move(uids)]() mutable {
    auto found = usb_devices_.find(port_id);
    if (uids.empty()) {
      if (found == usb_devices_.end()) return;
      usb_devices_.erase(found);
    } else {
      if (found == usb_devices_.end()) {
        UsbDevices entry;
        entry.port.port_id = port_id;
        for (const auto& device : usb_ports_.Table().devices) {
          for (const auto& port : device.ports) {
            if (port.port_id == port_id) entry.port.usb_id = device.id;
          }
        }
        found = usb_devices_.emplace(port_id, std::move(entry)).first;
      }
      found->second.uids = std::move(uids);
      found->second.last_seen = clock_.Now();
    }
    Tick();
  });
}

void RdmAdapter::OnRdmnetBroker(
    const std::optional<rdmnet::BrokerAddress>& broker) {
  asio::post(strand_, [this, broker] {
    broker_ = broker;
    // The new one sends its devices.
    rdmnet_devices_.OnGateways({}, clock_.Now());
    rdmnet_requests_.FailAll();
    Tick();
  });
}

void RdmAdapter::OnRdmnetDevices(std::set<rdm::Uid> devices) {
  asio::post(strand_, [this, devices = std::move(devices)] {
    rdmnet_devices_.OnGateways(devices, clock_.Now());
    Tick();
  });
}

void RdmAdapter::OnRdmnetAnswer(rdmnet::Answer answer) {
  asio::post(strand_, [this, answer = std::move(answer)] {
    const bool about_tables = rdmnet_devices_.OnAnswer(answer, clock_.Now());
    const bool asked = rdmnet_requests_.OnAnswer(answer);
    if (!answer.sequence && !about_tables && !asked && !answer.nack &&
        config_.on_parameter) {
      config_.on_parameter(answer);
    }
    Tick();
  });
}

void RdmAdapter::OnRdmnetNoAnswer(uint32_t id) {
  asio::post(strand_, [this, id] {
    rdmnet_requests_.OnNoAnswer(id);
    Tick();
  });
}

void RdmAdapter::WithDevices(
    absl::AnyInvocable<void(std::vector<RdmDevice>,
                            std::optional<rdmnet::BrokerAddress>)>
        use) {
  asio::post(strand_, [this, use = std::move(use)]() mutable {
    use(AllDevices(), broker_);
  });
}

absl::Status RdmAdapter::Check(const RdmQuery& query) const {
  if (query.transport == RdmQuery::Transport::kArtNet && !config_.artnet) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      "no RDM through Art-Net: another program has its port");
  }
  if (query.transport == RdmQuery::Transport::kRdmnet && rdmnet_ == nullptr) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      "RDMnet did not start; the server's log says why");
  }
  if (query.transport == RdmQuery::Transport::kRdmnet && query.gateway &&
      (!broker_ || broker_->ip != *query.gateway)) {
    return wsc::Error(wsc::ErrorCode::kNoRoute,
                      "the server is not connected to this RDMnet Broker");
  }
  return absl::OkStatus();
}

void RdmAdapter::Handle(const Message& message) {
  absl::StatusOr<RdmQuery> query = ParseRdmQuery(message.packet);
  if (!query.ok()) {
    rejected_.Add();
    Report(message, query.status());
    return;
  }
  if (const absl::Status status = Check(*query); !status.ok()) {
    rejected_.Add();
    Report(message, status);
    return;
  }
  applied_.Add();
  // A transaction may take a while: keep no Frame for it.
  const auto answer = [reply = message.reply,
                       header = message.packet.header](QueryAnswer a) {
    if (const std::shared_ptr<ReplySink> sink = reply.lock()) {
      sink->OnAnswer(header, std::move(a));
    }
  };
  if (query->kind == RdmQuery::Kind::kDiscover) {
    answer(FormatAnswer(*query, Devices(*query)));
    return;
  }
  const std::vector<RdmDevice> devices = Devices(*query);
  const auto device = std::ranges::find(devices, query->uid, &RdmDevice::uid);
  if (device == devices.end()) {
    answer(FormatAnswer(*query, RdmResult{}));
    return;
  }
  auto done = [answer, query = *query](RdmResult result) {
    answer(FormatAnswer(query, std::move(result)));
  };
  const auto* rdmnet = std::get_if<RdmnetPort>(&device->port);
  if (rdmnet == nullptr) {
    transactions_.Add(device->port, *query, message.source, std::move(done));
    return;
  }
  if (rdmnet_requests_.Add(++last_command_, message.source, clock_.Now(),
                           std::move(done))) {
    rdmnet_->Send(last_command_, {.gateway = rdmnet->gateway,
                                  .endpoint = rdmnet->endpoint,
                                  .uid = query->uid,
                                  .sub_device = query->sub_device,
                                  .set = query->kind == RdmQuery::Kind::kSet,
                                  .pid = query->pid,
                                  .data = query->data});
  }
}

absl::Status RdmAdapter::Send(const RdmPort& port,
                              std::span<const uint8_t> message) {
  if (const auto* usb = std::get_if<UsbPort>(&port)) {
    usb_ports_.SendRdm(usb->port_id, {message.begin(), message.end()});
    return absl::OkStatus();
  }
  const auto& gateway = std::get<GatewayPort>(port);
  std::array<uint8_t, artnet::kMaxRdmPacketSize> packet{};
  const absl::StatusOr<size_t> size = artnet::EncodeRdm(
      {.port_address = gateway.port_address, .message = message}, packet);
  if (!size.ok()) return size.status();
  return sender_.Send({.address = gateway.ip, .port = artnet::kPort},
                      std::span(packet).first(*size));
}

std::vector<RdmDevice> RdmAdapter::Devices(const RdmQuery& query) const {
  switch (query.transport) {
    case RdmQuery::Transport::kArtNet:
      return devices_.List(query.gateway);
    case RdmQuery::Transport::kUsb:
      return UsbDevicesOf(query);
    case RdmQuery::Transport::kRdmnet:
      return rdmnet_devices_.List();
  }
  return {};
}

std::vector<RdmDevice> RdmAdapter::UsbDevicesOf(const RdmQuery& query) const {
  // The n-th of all the outputs, as for DMX512 (USB_DMX.org, Addressing).
  std::optional<uint32_t> only;
  if (query.serial_port) {
    std::vector<uint32_t> ids;
    for (const auto& device : usb_ports_.Table().devices) {
      for (const auto& port : device.ports) ids.push_back(port.port_id);
    }
    if (*query.serial_port >= ids.size()) return {};
    only = ids[*query.serial_port];
  }
  std::vector<RdmDevice> list;
  for (const auto& [port_id, entry] : usb_devices_) {
    if (only && port_id != *only) continue;
    if (query.usb_id && entry.port.usb_id != *query.usb_id) continue;
    for (const rdm::Uid& uid : entry.uids) {
      list.push_back(
          {.uid = uid, .port = entry.port, .last_seen = entry.last_seen});
    }
  }
  std::ranges::sort(list, {}, &RdmDevice::uid);
  return list;
}

std::vector<RdmDevice> RdmAdapter::AllDevices() const {
  std::vector<RdmDevice> list = devices_.List(std::nullopt);
  for (const std::vector<RdmDevice>& more :
       {UsbDevicesOf(RdmQuery{}), rdmnet_devices_.List()}) {
    list.insert(list.end(), more.begin(), more.end());
  }
  return list;
}

void RdmAdapter::Tick() {
  const absl::Time now = clock_.Now();
  const absl::Time next =
      std::min({devices_.Tick(now), transactions_.Tick(now),
                rdmnet_devices_.Tick(now), rdmnet_requests_.Tick(now)});
  ReportChanges();
  timer_.ArmFor(next, now);
}

void RdmAdapter::ReportChanges() {
  if (!config_.on_change) return;
  std::map<rdm::Uid, RdmPort> current;
  for (const RdmDevice& device : AllDevices()) {
    current.try_emplace(device.uid, device.port);
    const auto known = known_.find(device.uid);
    if (known == known_.end() || known->second != current[device.uid]) {
      known_[device.uid] = current[device.uid];
      config_.on_change(device, true);
    }
  }
  std::erase_if(known_, [&](const auto& entry) {
    if (current.contains(entry.first)) return false;
    config_.on_change(
        {.uid = entry.first, .port = entry.second, .last_seen = {}}, false);
    return true;
  });
}

}  // namespace wsc_server
