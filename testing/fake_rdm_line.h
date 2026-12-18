#ifndef WSC_SERVER_TESTING_FAKE_RDM_LINE_H_
#define WSC_SERVER_TESTING_FAKE_RDM_LINE_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

#include "rdm/message.h"
#include "src/rdm/rdm.h"

namespace wsc_server::rdm {

// RDM devices on one line. They answer the messages of a search as E1.20
// says, each GET with its PID and each SET with no data, unless a Device
// field makes them misbehave (the faults of OLA's DiscoveryAgentTest). Not
// thread-safe.
class FakeRdmLine {
 public:
  struct Device {
    bool muted = false;
    bool ignores_mute = false;  // answers it, but is never silent
    bool deaf = false;          // never answers a DISC_MUTE
    int ignored_mutes = 0;      // DISC_MUTEs it misses before it answers
    int extra_bytes = 0;        // added to its DUB answer; < 0: cut short
    // Silent when both ends of a branch have its manufacturer: compares
    // UIDs wrongly.
    bool bipolar = false;
    // Behind this proxy: answers a branch only while the proxy is muted.
    std::optional<Uid> proxy = std::nullopt;
  };
  std::map<Uid, Device> devices;
  bool noise = false;  // bytes that no device sent, for each branch

  // All the bytes on the line after `message` (without its start code);
  // empty: none.
  std::vector<uint8_t> Answer(std::span<const uint8_t> message) {
    const auto uid_at = [message](size_t at) {
      return UidFromBytes({message[at], message[at + 1], message[at + 2],
                           message[at + 3], message[at + 4], message[at + 5]});
    };
    const uint8_t command_class = message[19];
    const auto pid = static_cast<uint16_t>((message[20] << 8) | message[21]);
    const Uid to = uid_at(2);
    if (command_class == E120_DISCOVERY_COMMAND) {
      if (pid == E120_DISC_UNIQUE_BRANCH) {
        return Branch(uid_at(23), uid_at(29));
      }
      if (pid == E120_DISC_UN_MUTE) {
        for (auto& [uid, device] : devices) device.muted = false;
        return {};
      }
    }
    const auto device = devices.find(to);
    if (device == devices.end()) return {};
    if (command_class == E120_DISCOVERY_COMMAND) {
      if (device->second.deaf) return {};
      if (device->second.ignored_mutes > 0) {
        --device->second.ignored_mutes;
        return {};
      }
      device->second.muted = !device->second.ignores_mute;
      return Ack(message, {0, 0});
    }
    if (command_class == E120_GET_COMMAND) {
      return Ack(message, {message[20], message[21]});
    }
    return Ack(message, {});
  }

 private:
  [[nodiscard]] std::vector<uint8_t> Branch(const Uid& lower,
                                            const Uid& upper) const {
    if (noise) return {0x12, 0x34};
    std::vector<uint8_t> line;
    for (const auto& [uid, device] : devices) {
      if (device.muted || uid < lower || uid > upper) continue;
      if (device.bipolar && uid.manufacturer == lower.manufacturer &&
          uid.manufacturer == upper.manufacturer) {
        continue;
      }
      if (device.proxy) {
        const auto proxy = devices.find(*device.proxy);
        if (proxy == devices.end() || !proxy->second.muted) continue;
      }
      const RdmUid etc = {.manu = uid.manufacturer, .id = uid.device};
      RdmBuffer answer;
      rdm_pack_dub_response(&etc, &answer);
      std::vector<uint8_t> bytes(answer.data, answer.data + answer.data_len);
      bytes.resize(static_cast<size_t>(static_cast<ptrdiff_t>(bytes.size()) +
                                       device.extra_bytes),
                   0x52);
      // Collisions: the bytes on the line are the OR of all answers.
      line.resize(std::max(line.size(), bytes.size()));
      for (size_t i = 0; i < bytes.size(); ++i) line[i] |= bytes[i];
    }
    return line;
  }

  static std::vector<uint8_t> Ack(std::span<const uint8_t> message,
                                  const std::vector<uint8_t>& data) {
    std::vector<uint8_t> answer(message.begin(), message.begin() + 23);
    for (size_t i = 0; i < 6; ++i) {
      answer[2 + i] = message[8 + i];
      answer[8 + i] = message[2 + i];
    }
    answer[1] = static_cast<uint8_t>(RDM_HEADER_SIZE + data.size());
    answer[15] = E120_RESPONSE_TYPE_ACK;
    ++answer[19];  // the command class of the response
    answer[22] = static_cast<uint8_t>(data.size());
    answer.insert(answer.end(), data.begin(), data.end());
    unsigned sum = E120_SC_RDM;
    for (const uint8_t b : answer) sum += b;
    answer.push_back(static_cast<uint8_t>(sum >> 8));
    answer.push_back(static_cast<uint8_t>(sum & 0xFF));
    return answer;
  }
};

}  // namespace wsc_server::rdm

#endif  // WSC_SERVER_TESTING_FAKE_RDM_LINE_H_
