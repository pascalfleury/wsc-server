#ifndef WSC_SERVER_SRC_RDM_RDM_H_
#define WSC_SERVER_SRC_RDM_RDM_H_

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"

// RDM messages (ANSI E1.20), read and written with ETC's library. They are
// without the start code (0xCC), as Art-Net carries them.
namespace wsc_server::rdm {

inline constexpr size_t kMaxData = 231;  // parameter data of one message
inline constexpr uint16_t kAllSubDevices = 0xFFFF;
inline constexpr uint16_t kPidQueuedMessage = 0x0020;
inline constexpr uint16_t kPidStatusMessages = 0x0030;

// The unique ID of a device or controller.
struct Uid {
  uint16_t manufacturer = 0;  // the ESTA manufacturer ID
  uint32_t device = 0;

  friend auto operator<=>(const Uid&, const Uid&) = default;
};

// The UID in these bytes, as ArtTodData lists it.
Uid UidFromBytes(const std::array<uint8_t, 6>& bytes);

// "mmmm:dddddddd", hexadecimal.
std::string ToString(const Uid& uid);
std::optional<Uid> ParseUid(std::string_view text);

// The 48 bits of the UID, for the order and the ranges of a search.
inline uint64_t ToNumber(const Uid& uid) {
  return uint64_t{uid.manufacturer} << 32 | uid.device;
}

// Whether the UID stands for many devices, not one.
inline bool IsBroadcast(const Uid& uid) { return uid.device == 0xFFFFFFFF; }

// A GET or SET request.
struct Request {
  Uid source;
  Uid destination;
  uint8_t transaction = 0;
  uint16_t sub_device = 0;  // 0: the device itself
  bool set = false;
  uint16_t pid = 0;
  std::span<const uint8_t> data;
};

enum class ResponseType : uint8_t {
  kAck = 0x00,
  kAckTimer = 0x01,     // later; the data says when, in tenths of a second
  kNack = 0x02,         // refused; the data is the reason
  kAckOverflow = 0x03,  // the data is a part; ask again for the next
};

// The answer of a device to a GET or SET.
struct Response {
  Uid source;
  Uid destination;
  uint8_t transaction = 0;
  ResponseType type = ResponseType::kAck;
  uint8_t message_count = 0;  // what the device still has queued
  uint16_t sub_device = 0;
  bool set = false;
  uint16_t pid = 0;
  std::span<const uint8_t> data;  // views the message
};

// Fails with InvalidArgument when the data is longer than kMaxData.
absl::StatusOr<std::vector<uint8_t>> Encode(const Request& request);

// Fails with InvalidArgument on anything but a well-formed answer to a GET
// or SET. kAckTimer and kNack always have their two bytes of data.
absl::StatusOr<Response> DecodeResponse(std::span<const uint8_t> message);

// The messages of a search for devices (E1.20, section 7); discovery.h runs
// it. DISC_UNIQUE_BRANCH: every device from `lower` to `upper` that is not
// muted answers, all at once.
std::vector<uint8_t> EncodeBranch(const Uid& source, const Uid& lower,
                                  const Uid& upper, uint8_t transaction);
// DISC_MUTE: the device stays silent in the search from now on.
std::vector<uint8_t> EncodeMute(const Uid& source, const Uid& device,
                                uint8_t transaction);
// DISC_UN_MUTE to all devices; none answers.
std::vector<uint8_t> EncodeUnmuteAll(const Uid& source, uint8_t transaction);

// The device that answered a DISC_UNIQUE_BRANCH, from all the bytes on the
// line; nullopt when several answers collided, or on noise.
std::optional<Uid> DecodeBranchAnswer(std::span<const uint8_t> bytes);
// Whether `message` is the answer of `device` to a DISC_MUTE of `source`.
bool IsMuteAnswer(std::span<const uint8_t> message, const Uid& source,
                  const Uid& device);

}  // namespace wsc_server::rdm

#endif  // WSC_SERVER_SRC_RDM_RDM_H_
