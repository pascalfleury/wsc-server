// libFuzzer target for what an RDMnet Broker sends: ETC's library parses it,
// and its controller joins RDM answers and replies to commands. The first byte
// says how many bytes arrive at a time, as from a socket. Property: no crash,
// no leak, and all that the callbacks get can be read.
//
// This uses the library's internal headers, since its interface takes only a
// connection.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "rdmnet/common_priv.h"
#include "rdmnet/controller.h"
#include "rdmnet/core/message.h"
#include "rdmnet/core/msg_buf.h"

namespace {

// Reads what lies there, for AddressSanitizer to check.
void Read(const void* data, size_t size) {
  const auto* bytes = static_cast<const volatile uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) (void)bytes[i];
}

void OnDevices(rdmnet_controller_t /*controller*/,
               rdmnet_client_scope_t /*scope*/, client_list_action_t /*action*/,
               const RdmnetRptClientList* list, void* /*context*/) {
  Read(list->client_entries,
       list->num_client_entries * sizeof(RdmnetRptClientEntry));
}

bool OnResponse(rdmnet_controller_t /*controller*/,
                rdmnet_client_scope_t /*scope*/,
                const RdmnetRdmResponse* response, void* /*context*/) {
  Read(response->original_cmd_data, response->original_cmd_data_len);
  Read(response->rdm_data, response->rdm_data_len);
  return true;
}

void OnStatus(rdmnet_controller_t /*controller*/,
              rdmnet_client_scope_t /*scope*/, const RdmnetRptStatus* status,
              void* /*context*/) {
  if (status->status_string != nullptr) {
    Read(status->status_string, std::strlen(status->status_string));
  }
}

// A controller whose scope has no Broker, so that nothing else happens there;
// it is only told that it is connected.
RCClientScope* CreateScope() {
  RdmnetNetintConfig netints = RDMNET_NETINT_CONFIG_DEFAULT_INIT;
  netints.no_netints = true;
  if (rdmnet_init(nullptr, &netints) != kEtcPalErrOk) std::abort();
  RdmnetControllerConfig config;
  rdmnet_controller_config_init(&config, 0x7FF0);
  config.cid.data[0] = 1;
  config.uid = {.manu = 0x7FF0, .id = 1};
  const auto ignore = [](auto...) {};
  rdmnet_controller_set_callbacks(&config, ignore, ignore, ignore, OnDevices,
                                  OnResponse, OnStatus, ignore, nullptr);
  config.rdm_data.manufacturer_label = "maker";
  config.rdm_data.device_model_description = "model";
  config.rdm_data.software_version_label = "1";
  config.rdm_data.device_label = "label";
  config.rdm_data.device_label_settable = true;
  rdmnet_controller_t handle = RDMNET_CONTROLLER_INVALID;
  rdmnet_client_scope_t scope_handle = RDMNET_CLIENT_SCOPE_INVALID;
  if (rdmnet_controller_create(&config, &handle) != kEtcPalErrOk ||
      rdmnet_controller_add_default_scope(handle, &scope_handle) !=
          kEtcPalErrOk) {
    std::abort();
  }
  auto* controller = static_cast<RdmnetController*>(
      rdmnet_find_struct_instance(handle, kRdmnetStructTypeController));
  RCClientScope* scope = controller->client.scopes[0];
  scope->state = kRCScopeStateConnected;
  return scope;
}

// Puts the checksums of RDM messages right, which would stop nearly every
// input.
void FixChecksums(RdmnetMessage& message) {
  if (message.vector != ACN_VECTOR_ROOT_RPT ||
      !RPT_IS_RDM_BUF_LIST(&message.data.rpt)) {
    return;
  }
  const RptRdmBufList& list = message.data.rpt.data.rdm;
  for (size_t i = 0; i < list.num_rdm_buffers; ++i) {
    RdmBuffer& rdm = list.rdm_buffers[i];
    const size_t end = rdm.data[RDM_OFFSET_LENGTH];
    if (end + 2 != rdm.data_len) continue;
    unsigned sum = 0;
    for (size_t j = 0; j < end; ++j) sum += rdm.data[j];
    rdm.data[end] = static_cast<uint8_t>(sum >> 8);
    rdm.data[end + 1] = static_cast<uint8_t>(sum & 0xFF);
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  static RCClientScope* const scope = CreateScope();
  if (size < 2) return 0;
  const size_t chunk = size_t{data[0]} + 1;
  ++data;
  --size;
  const auto buffer = std::make_unique<RCMsgBuf>();
  rc_msg_buf_init(buffer.get());
  while (size > 0) {
    const size_t space = sizeof(buffer->buf) - buffer->cur_data_size;
    const size_t n = std::min({chunk, size, space});
    if (n == 0) break;  // Full of what is no message: nothing more comes.
    std::memcpy(buffer->buf + buffer->cur_data_size, data, n);
    buffer->cur_data_size += n;
    data += n;
    size -= n;
    while (rc_msg_buf_parse_data(buffer.get()) == kEtcPalErrOk) {
      FixChecksums(buffer->msg);
      scope->conn.callbacks.message_received(&scope->conn, &buffer->msg);
      rc_free_message_resources(&buffer->msg);
    }
  }
  // As when the connection ends.
  rc_free_message_resources(&buffer->msg);
  return 0;
}
