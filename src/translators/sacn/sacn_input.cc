#include "src/translators/sacn/sacn_input.h"

#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/asio.h"
#include "src/e131/e131.h"

namespace wsc_server {

namespace {

absl::StatusOr<asio::ip::udp::socket> Open(
    const asio::strand<asio::any_io_executor>& strand, uint16_t port) {
  asio::ip::udp::socket socket(strand);
  asio::error_code ec;
  // Other sACN receivers on this host may listen on the same port.
  if (socket.open(asio::ip::udp::v4(), ec) ||
      socket.set_option(asio::socket_base::reuse_address(true), ec) ||
      socket.bind({asio::ip::address_v4::any(), port}, ec)) {
    return absl::UnavailableError(absl::StrCat(
        "cannot listen for sACN on UDP port ", port, ": ", ec.message()));
  }
  return socket;
}

}  // namespace

absl::StatusOr<std::unique_ptr<SacnInput>> SacnInput::Create(
    const asio::any_io_executor& executor, const Clock& clock,
    const SacnInputOptions& options, const Router& router, FramePool& pool) {
  asio::strand<asio::any_io_executor> strand = asio::make_strand(executor);
  absl::StatusOr<asio::ip::udp::socket> socket = Open(strand, options.port);
  if (!socket.ok()) return socket.status();
  auto input = std::unique_ptr<SacnInput>(new SacnInput(
      std::move(strand), *std::move(socket), clock, options, router, pool));
  for (const uint16_t universe : input->bridge_.universes()) {
    input->Join(universe);
  }
  return input;
}

SacnInput::SacnInput(asio::strand<asio::any_io_executor> strand,
                     asio::ip::udp::socket socket, const Clock& clock,
                     const SacnInputOptions& options, const Router& router,
                     FramePool& pool)
    : strand_(std::move(strand)),
      socket_(std::move(socket)),
      timer_(strand_, [this] { Tick(); }),
      clock_(clock),
      interface_(options.interface_address),
      port_(socket_.local_endpoint().port()),
      bridge_(options.routes, router, pool),
      receiver_(bridge_.universes(), options.own_cids, options.max_sources,
                *this) {}

void SacnInput::Start() {
  asio::post(strand_, [this] { Receive(); });
}

void SacnInput::JoinAgain() {
  asio::post(strand_, [this] {
    ++opened_;
    members_.clear();
    socket_ = asio::ip::udp::socket(strand_);  // closes it: frees the port
    absl::StatusOr<asio::ip::udp::socket> socket = Open(strand_, port_);
    if (!socket.ok()) {
      LOG(ERROR) << socket.status();
      return;
    }
    socket_ = *std::move(socket);
    joined_ = 0;
    for (const uint16_t universe : std::exchange(groups_, {})) Join(universe);
    Receive();
  });
}

void SacnInput::Receive() {
  socket_.async_receive_from(
      asio::buffer(buffer_), from_,
      [this, opened = opened_](const asio::error_code& ec, size_t size) {
        if (ec == asio::error::operation_aborted || opened != opened_) return;
        if (!ec) {
          receiver_.OnDatagram(std::span(buffer_).first(size), clock_.Now());
          Tick();
        }
        Receive();
      });
}

void SacnInput::Tick() {
  const absl::Time now = clock_.Now();
  timer_.ArmFor(receiver_.Tick(now), now);
}

void SacnInput::Join(uint16_t universe) {
  // Sync addresses come from the network: no more than the routes need.
  if (groups_.size() >= 2 * bridge_.universes().size() + 16) {
    LOG_EVERY_N_SEC(WARNING, 5) << "sACN input: no more multicast groups";
    return;
  }
  groups_.insert(universe);
  const asio::ip::address_v4 group(e131::MulticastAddress(universe));
  const asio::ip::multicast::join_group join(group, interface_);
  const auto join_on = [&join](asio::ip::udp::socket& socket) {
    asio::error_code ec;
    return socket.set_option(join, ec);
  };
  asio::error_code ec = join_on(socket_);
  if (ec == asio::error::no_buffer_space && !members_.empty()) {
    ec = join_on(members_.back());
  }
  if (ec == asio::error::no_buffer_space) {
    asio::ip::udp::socket& member = members_.emplace_back(strand_);
    asio::error_code opened;
    ec = member.open(asio::ip::udp::v4(), opened);
    if (!ec) ec = join_on(member);
    if (ec) members_.pop_back();  // holds no group
  }
  if (ec) {
    // Unicast still arrives; the operator sees why multicast does not.
    LOG(WARNING) << "sACN input: cannot join " << group.to_string()
                 << " (universe " << universe << "): " << ec.message();
    return;
  }
  ++joined_;
}

}  // namespace wsc_server
