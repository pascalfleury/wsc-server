#ifndef WSC_SERVER_TESTING_FAKE_RDM_WIDGET_H_
#define WSC_SERVER_TESTING_FAKE_RDM_WIDGET_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>

#include "testing/fake_rdm_line.h"

namespace wsc_server::usb_dmx {

// An Enttec Pro (port 1) or Pro Mk2 with RDM devices on its ports, for
// FakeSerialLine::ReplyWith(). Thread-safe.
class FakeRdmWidget {
 public:
  explicit FakeRdmWidget(uint16_t firmware) : firmware_(firmware) {}

  template <typename F>
  auto WithLine(size_t port, F use) {
    const std::scoped_lock lock(mu_);
    return use(lines_[port]);
  }

  std::vector<uint8_t> operator()(std::span<const uint8_t> written) {
    const std::scoped_lock lock(mu_);
    const uint8_t label = written[1];
    if (label == 0x03) {
      return Frame(0x03, {static_cast<uint8_t>(firmware_ & 0xFF),
                          static_cast<uint8_t>(firmware_ >> 8), 9, 1, 40});
    }
    const bool second = label == 0x9D || label == 0xB6;
    const bool search = label == 0x0B || label == 0xB6;
    if (!second && !search && label != 0x07) return {};
    const uint8_t timeout = second ? 0x8E : 0x0C;
    const std::vector<uint8_t> answer =
        lines_[second ? 1 : 0].Answer(written.subspan(5, written.size() - 6));
    std::vector<uint8_t> data = {0};
    if (!search) data.push_back(0xCC);
    data.insert(data.end(), answer.begin(), answer.end());
    std::vector<uint8_t> reply;
    // 0x9C: some label that the server does not know.
    if (!answer.empty()) reply = Frame(second ? 0x9C : 0x05, data);
    if (answer.empty() || (search && firmware_ < 0x040F)) {
      const std::vector<uint8_t> end = Frame(timeout, {});
      reply.insert(reply.end(), end.begin(), end.end());
    }
    return reply;
  }

 private:
  static std::vector<uint8_t> Frame(uint8_t label,
                                    const std::vector<uint8_t>& data) {
    std::vector<uint8_t> frame = {0x7E, label,
                                  static_cast<uint8_t>(data.size() & 0xFF),
                                  static_cast<uint8_t>(data.size() >> 8)};
    frame.insert(frame.end(), data.begin(), data.end());
    frame.push_back(0xE7);
    return frame;
  }

  std::mutex mu_;
  const uint16_t firmware_;
  std::array<rdm::FakeRdmLine, 2> lines_;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_TESTING_FAKE_RDM_WIDGET_H_
