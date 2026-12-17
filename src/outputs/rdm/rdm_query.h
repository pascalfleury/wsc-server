#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDM_QUERY_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDM_QUERY_H_

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "absl/status/statusor.h"
#include "libwsc/packet.h"
#include "libwsc_server/packet_handler.h"
#include "src/config/config_error.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/rdm/rdm.h"

// The WSC side of the RDM module (CODEC.org, "Query type extensions"): the
// only code that reads its queries and writes its answers. An option that WSC
// adds to the Transport Descriptor is read in ParseRdmQuery() into RdmQuery,
// and what it changes in the answer is done in FormatAnswer().
namespace wsc_server {

struct RdmQuery {
  enum class Kind : uint8_t { kDiscover, kGet, kSet };
  Kind kind = Kind::kDiscover;
  // Only this gateway, when given.
  std::optional<std::array<uint8_t, 4>> gateway = std::nullopt;
  // For kGet and kSet.
  rdm::Uid uid;
  uint16_t pid = 0;
  uint16_t sub_device = 0;
  std::vector<uint8_t> data = {};
};

// How a GET or SET ended.
struct RdmResult {
  enum class Outcome : uint8_t {
    kAck,        // `data` is the parameter data
    kNack,       // refused; `data` is the reason, two bytes
    kTruncated,  // `data` is the first part of too much
    kNoAnswer,   // no such device, or it is silent
    kBusy,       // too many requests wait, or the device never finished
  };
  Outcome outcome = Outcome::kNoAnswer;
  std::vector<uint8_t> data;
};

// Fails with VALIDATION_FAILED (error.h).
absl::StatusOr<RdmQuery> ParseRdmQuery(const wsc::Packet& packet);

// The answer to a GET or SET, and to a DISCOVER.
QueryAnswer FormatAnswer(const RdmQuery& query, RdmResult result);
QueryAnswer FormatAnswer(const RdmQuery& query,
                         std::span<const RdmDevice> devices);

// A device as DISCOVER lists it.
config::Json RdmDeviceJson(const RdmDevice& device);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDM_QUERY_H_
