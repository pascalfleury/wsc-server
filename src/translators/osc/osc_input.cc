#include "src/translators/osc/osc_input.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/asio.h"
#include "src/osc/osc.h"
#include "src/outputs/osc/osc_map.h"
#include "src/translators/osc/osc_to_wsc.h"

namespace wsc_server {

absl::StatusOr<std::unique_ptr<OscInput>> OscInput::Create(
    const asio::any_io_executor& executor, uint16_t port,
    std::vector<OscMapping> map, Live<size_t> max_path, Publish publish) {
  asio::ip::udp::socket socket(asio::make_strand(executor));
  asio::error_code ec;
  if (socket.open(asio::ip::udp::v4(), ec) ||
      socket.bind({asio::ip::address_v4::any(), port}, ec)) {
    return absl::UnavailableError(absl::StrCat(
        "cannot listen for OSC on UDP port ", port, ": ", ec.message()));
  }
  return std::unique_ptr<OscInput>(new OscInput(
      std::move(socket), std::move(map), max_path, std::move(publish)));
}

OscInput::OscInput(asio::ip::udp::socket socket, std::vector<OscMapping> map,
                   Live<size_t> max_path, Publish publish)
    : socket_(std::move(socket)),
      port_(socket_.local_endpoint().port()),
      map_(std::move(map)),
      max_path_(max_path),
      publish_(std::move(publish)) {}

void OscInput::Start() {
  asio::post(socket_.get_executor(), [this] { Receive(); });
}

void OscInput::Receive() {
  socket_.async_receive_from(asio::buffer(buffer_), from_,
                             [this](const asio::error_code& ec, size_t size) {
                               if (ec == asio::error::operation_aborted) return;
                               if (!ec) OnDatagram(size);
                               Receive();
                             });
}

void OscInput::OnDatagram(size_t size) {
  const auto from = Ipv4Address{from_.address().to_v4().to_bytes()};
  // A datagram that fills the buffer may have lost its end.
  const bool ok = size < buffer_.size() &&
                  osc::Decode(std::span(buffer_).first(size),
                              [this, &from](const osc::Message& message) {
                                if (message.address.size() > max_path_.Get()) {
                                  LOG_EVERY_N_SEC(WARNING, 5)
                                      << "OSC input: dropped a path longer "
                                         "than "
                                      << max_path_.Get() << " bytes";
                                  return;
                                }
                                publish_(OscToWsc(from, message, map_));
                              });
  if (!ok) {
    LOG_EVERY_N_SEC(WARNING, 5)
        << "OSC input: ignored a datagram from " << from_.address().to_string()
        << " that is no OSC message";
  }
}

}  // namespace wsc_server
