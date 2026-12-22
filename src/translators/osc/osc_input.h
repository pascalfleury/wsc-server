#ifndef WSC_SERVER_SRC_TRANSLATORS_OSC_OSC_INPUT_H_
#define WSC_SERVER_SRC_TRANSLATORS_OSC_OSC_INPUT_H_

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/value.h"
#include "src/feedback/feedback.h"
#include "src/outputs/osc/osc_map.h"

namespace wsc_server {

// The OSC input (F-40): hands each message that arrives on one UDP port, from
// any IPv4 address, to `publish` as feedback, on its own strand. Must outlive
// the io_context's run; destroy it only after the io_context has stopped.
class OscInput {
 public:
  using Publish = absl::AnyInvocable<void(Feedback)>;

  // `map` is the OSC output's target map. Port 0: any free one (tests).
  // A message with a longer path than `max_path` bytes is dropped: each
  // path is kept per client as a feedback key.
  static absl::StatusOr<std::unique_ptr<OscInput>> Create(
      const asio::any_io_executor& executor, uint16_t port,
      std::vector<OscMapping> map, Live<size_t> max_path, Publish publish);

  // Starts receiving; call once.
  void Start();
  [[nodiscard]] uint16_t port() const { return port_; }

 private:
  OscInput(asio::ip::udp::socket socket, std::vector<OscMapping> map,
           Live<size_t> max_path, Publish publish);

  void Receive();
  void OnDatagram(size_t size);

  asio::ip::udp::socket socket_;  // its executor is the strand
  const uint16_t port_;
  const std::vector<OscMapping> map_;
  const Live<size_t> max_path_;
  Publish publish_;
  std::array<uint8_t, 8192> buffer_{};
  asio::ip::udp::endpoint from_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_TRANSLATORS_OSC_OSC_INPUT_H_
