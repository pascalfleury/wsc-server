#include "src/rdmnet/controller.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/memory/memory.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "etcpal/error.h"
#include "etcpal/inet.h"
#include "etcpal/log.h"
#include "rdmnet/common.h"
#include "rdmnet/controller.h"

namespace wsc_server::rdmnet {
namespace {

absl::Status FromEtc(etcpal_error_t error, const char* what) {
  if (error == kEtcPalErrOk) return absl::OkStatus();
  return absl::InternalError(
      absl::StrCat("RDMnet: ", what, ": ", etcpal_strerror(error)));
}

rdm::Uid FromEtc(const RdmUid& uid) {
  return {.manufacturer = uid.manu, .device = uid.id};
}

RdmUid ToEtc(const rdm::Uid& uid) {
  return {.manu = uid.manufacturer, .id = uid.device};
}

void Log(void* /*context*/, const EtcPalLogStrings* strings) {
  LOG(WARNING) << strings->raw;
}

}  // namespace

// What the library calls; `context` is the Controller.
struct Controller::Callbacks {
  static Controller& Self(void* context) {
    return *static_cast<Controller*>(context);
  }

  static void Connected(rdmnet_controller_t /*handle*/,
                        rdmnet_client_scope_t /*scope*/,
                        const RdmnetClientConnectedInfo* info, void* context) {
    Self(context).devices_.clear();
    BrokerAddress broker = {.port = info->broker_addr.port};
    const uint32_t ip = ETCPAL_IP_V4_ADDRESS(&info->broker_addr.ip);
    broker.ip = {static_cast<uint8_t>(ip >> 24), static_cast<uint8_t>(ip >> 16),
                 static_cast<uint8_t>(ip >> 8), static_cast<uint8_t>(ip)};
    Self(context).events_.connected(broker);
  }

  static void ConnectFailed(rdmnet_controller_t /*handle*/,
                            rdmnet_client_scope_t /*scope*/,
                            const RdmnetClientConnectFailedInfo* info,
                            void* context) {
    LOG_EVERY_N_SEC(WARNING, 60)
        << "RDMnet: no connection to the Broker: "
        << rdmnet_connect_fail_event_to_string(info->event)
        << (info->event == kRdmnetConnectFailRejected
                ? absl::StrCat(
                      " (",
                      rdmnet_connect_status_to_string(info->rdmnet_reason), ")")
                : "");
    Self(context).events_.disconnected(info->will_retry);
  }

  static void Disconnected(rdmnet_controller_t /*handle*/,
                           rdmnet_client_scope_t /*scope*/,
                           const RdmnetClientDisconnectedInfo* info,
                           void* context) {
    Self(context).devices_.clear();
    Self(context).events_.disconnected(info->will_retry);
  }

  static void ClientList(rdmnet_controller_t /*handle*/,
                         rdmnet_client_scope_t /*scope*/,
                         client_list_action_t action,
                         const RdmnetRptClientList* list, void* context) {
    std::set<rdm::Uid>& devices = Self(context).devices_;
    if (action == kRdmnetClientListReplace) devices.clear();
    for (const RdmnetRptClientEntry& client :
         std::span(list->client_entries, list->num_client_entries)) {
      if (action == kRdmnetClientListRemove) {
        devices.erase(FromEtc(client.uid));
      } else if (client.type == kRPTClientTypeDevice) {
        devices.insert(FromEtc(client.uid));
      }
    }
    Self(context).events_.devices(devices);
  }

  static bool Response(rdmnet_controller_t /*handle*/,
                       rdmnet_client_scope_t /*scope*/,
                       const RdmnetRdmResponse* response, void* context) {
    const RdmResponseHeader& header = response->rdm_header;
    Answer answer = {.sequence = std::nullopt,
                     .gateway = FromEtc(response->rdmnet_source_uid),
                     .endpoint = response->source_endpoint,
                     .uid = FromEtc(header.source_uid),
                     .sub_device = header.subdevice,
                     .pid = header.param_id,
                     .nack = header.resp_type == kRdmResponseTypeNackReason,
                     .data = {}};
    if (response->is_response_to_me) answer.sequence = response->seq_num;
    if (response->rdm_data != nullptr) {
      answer.data.assign(response->rdm_data,
                         response->rdm_data + response->rdm_data_len);
    }
    Self(context).events_.answer(std::move(answer));
    return true;  // taken: not to be delivered again
  }

  static void Status(rdmnet_controller_t /*handle*/,
                     rdmnet_client_scope_t /*scope*/,
                     const RdmnetRptStatus* status, void* context) {
    if (status->status_code == kRptStatusBroadcastComplete) return;
    Self(context).events_.no_answer(status->seq_num);
  }
};

std::string ToString(const BrokerAddress& address) {
  const auto& ip = address.ip;
  return absl::StrCat(ip[0], ".", ip[1], ".", ip[2], ".", ip[3], ":",
                      address.port);
}

Controller::Controller(Config config, Events events)
    : config_(std::move(config)), events_(std::move(events)) {}

absl::StatusOr<std::unique_ptr<Controller>> Controller::Create(Config config,
                                                               Events events) {
  EtcPalLogParams log = ETCPAL_LOG_PARAMS_INIT;
  log.action = ETCPAL_LOG_CREATE_HUMAN_READABLE;
  log.log_fn = Log;
  log.log_mask = ETCPAL_LOG_UPTO(ETCPAL_LOG_ERR);
  // No multicast: the server finds the Broker itself, and does no LLRP.
  RdmnetNetintConfig interfaces = RDMNET_NETINT_CONFIG_DEFAULT_INIT;
  interfaces.no_netints = true;
  if (absl::Status status = FromEtc(rdmnet_init(&log, &interfaces), "start");
      !status.ok()) {
    return status;
  }
  // From here on the destructor stops the library.
  std::unique_ptr<Controller> controller =
      absl::WrapUnique(new Controller(std::move(config), std::move(events)));

  const Config& own = controller->config_;
  RdmnetControllerConfig c;
  rdmnet_controller_config_init(&c, own.uid.manufacturer);
  std::ranges::copy(own.cid.bytes(), std::begin(c.cid.data));
  c.uid = ToEtc(own.uid);
  rdmnet_controller_set_callbacks(
      &c, Callbacks::Connected, Callbacks::ConnectFailed,
      Callbacks::Disconnected, Callbacks::ClientList, Callbacks::Response,
      Callbacks::Status, nullptr, controller.get());
  // The library answers with these when a controller asks us.
  c.rdm_data.model_id = 1;
  c.rdm_data.software_version_id = 1;
  c.rdm_data.manufacturer_label = "wsc-server";
  c.rdm_data.device_model_description = "wsc-server";
  c.rdm_data.software_version_label = own.version.c_str();
  c.rdm_data.device_label = own.label.c_str();
  if (absl::Status status = FromEtc(
          rdmnet_controller_create(&c, &controller->handle_), "controller");
      !status.ok()) {
    return status;
  }
  return controller;
}

Controller::~Controller() {
  if (handle_ != RDMNET_CONTROLLER_INVALID) {
    rdmnet_controller_destroy(handle_, kRdmnetDisconnectShutdown);
  }
  rdmnet_deinit();
}

absl::Status Controller::Connect(const BrokerAddress& broker) {
  RdmnetScopeConfig scope = RDMNET_SCOPE_CONFIG_DEFAULT_INIT;
  scope.scope = config_.scope.c_str();
  const auto& ip = broker.ip;
  ETCPAL_IP_SET_V4_ADDRESS(&scope.static_broker_addr.ip,
                           uint32_t{ip[0]} << 24 | uint32_t{ip[1]} << 16 |
                               uint32_t{ip[2]} << 8 | uint32_t{ip[3]});
  scope.static_broker_addr.port = broker.port;
  // The library forgets a scope whose Broker refused us for good: then this
  // fails and does no harm.
  if (scope_ != RDMNET_CLIENT_SCOPE_INVALID) {
    rdmnet_controller_remove_scope(handle_, scope_,
                                   kRdmnetDisconnectUserReconfigure);
    scope_ = RDMNET_CLIENT_SCOPE_INVALID;
  }
  return FromEtc(rdmnet_controller_add_scope(handle_, &scope, &scope_),
                 "connect");
}

absl::Status Controller::AskForDevices() {
  return FromEtc(rdmnet_controller_request_client_list(handle_, scope_),
                 "client list");
}

absl::StatusOr<uint32_t> Controller::Send(const Command& command) {
  if (command.data.size() > rdm::kMaxData) {
    return absl::InvalidArgumentError("too much data for an RDM message");
  }
  const RdmnetDestinationAddr to = {.rdmnet_uid = ToEtc(command.gateway),
                                    .endpoint = command.endpoint,
                                    .rdm_uid = ToEtc(command.uid),
                                    .subdevice = command.sub_device};
  uint32_t sequence = 0;
  if (absl::Status status = FromEtc(
          rdmnet_controller_send_rdm_command(
              handle_, scope_, &to,
              command.set ? kRdmnetCCSetCommand : kRdmnetCCGetCommand,
              command.pid, command.data.empty() ? nullptr : command.data.data(),
              static_cast<uint8_t>(command.data.size()), &sequence),
          "send");
      !status.ok()) {
    return status;
  }
  return sequence;
}

}  // namespace wsc_server::rdmnet
