#include "src/outputs/multicast_receiver.h"

#include <cstddef>
#include <memory>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/asio.h"
#include "src/common/host_port.h"
#include "src/outputs/network_interfaces.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

absl::StatusOr<std::unique_ptr<MulticastReceiver>> MulticastReceiver::Create(
    asio::strand<asio::any_io_executor> strand, Options options,
    Handler handler) {
  auto receiver = std::unique_ptr<MulticastReceiver>(new MulticastReceiver(
      std::move(strand), std::move(options), std::move(handler)));
  if (absl::Status status = receiver->Open(); !status.ok()) return status;
  return receiver;
}

MulticastReceiver::MulticastReceiver(asio::strand<asio::any_io_executor> strand,
                                     Options options, Handler handler)
    : strand_(std::move(strand)),
      options_(std::move(options)),
      handler_(std::move(handler)),
      socket_(strand_),
      retry_(strand_) {}

void MulticastReceiver::Start() {
  asio::post(strand_, [this] {
    started_ = true;
    if (socket_.is_open()) Receive();
  });
}

void MulticastReceiver::Join(const Address& group) {
  if (groups_.insert(group).second) Update();
}

void MulticastReceiver::SetInterfaces(MulticastInterfaces interfaces) {
  asio::post(strand_, [this, interfaces = std::move(interfaces)]() mutable {
    options_.interfaces = std::move(interfaces);
    joined_.clear();
    members_.clear();
    ++opened_;
    asio::error_code ignored;
    std::ignore = socket_.close(ignored);
    Update();
  });
}

absl::Status MulticastReceiver::Open() {
  asio::ip::udp::socket socket(strand_);
  asio::error_code ec;
  const auto bind = [&](const asio::ip::address_v4& address) {
    return socket.bind({address, options_.port}, ec);
  };
  // Other receivers on this host may listen on the same port.
  if (!socket.open(asio::ip::udp::v4(), ec)) {
    std::ignore = socket.set_option(asio::socket_base::reuse_address(true), ec);
  }
  if (!ec && (!options_.only || bind(asio::ip::address_v4(*options_.only)))) {
    std::ignore = bind(asio::ip::address_v4::any());
  }
  if (ec) {
    return absl::UnavailableError(
        absl::StrCat(options_.what, ": cannot listen on UDP port ",
                     options_.port, ": ", ec.message()));
  }
  socket_ = std::move(socket);
  options_.port = socket_.local_endpoint().port();
  return absl::OkStatus();
}

void MulticastReceiver::Update() {
  bool complete = true;
  if (!socket_.is_open()) {
    if (const absl::Status status = Open(); status.ok()) {
      if (started_) Receive();
    } else {
      LOG(ERROR) << status;
      complete = false;
    }
  }
  if (socket_.is_open()) {
    const std::vector<Address> any = {{}};  // the OS chooses
    for (const Address& interface : options_.interfaces.value_or(any)) {
      for (const Address& group : groups_) {
        if (joined_.contains({group, interface})) continue;
        if (const asio::error_code ec = JoinOn(group, interface)) {
          // Unicast still arrives; the operator sees why multicast does not.
          LOG_EVERY_N_SEC(WARNING, 30)
              << options_.what << ": cannot join " << ToString(group) << " on "
              << ToString(interface) << ": " << ec.message();
          complete = false;
        } else {
          joined_.insert({group, interface});
        }
      }
    }
  }
  if (complete) return;
  retry_.expires_after(options_.retry);
  retry_.async_wait([this](const asio::error_code& ec) {
    if (!ec) Update();
  });
}

asio::error_code MulticastReceiver::JoinOn(const Address& group,
                                           const Address& interface) {
  const asio::ip::multicast::join_group join{asio::ip::address_v4(group),
                                             asio::ip::address_v4(interface)};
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
  return ec;
}

void MulticastReceiver::Receive() {
  socket_.async_receive_from(
      asio::buffer(buffer_), from_,
      [this, opened = opened_](const asio::error_code& ec, size_t size) {
        if (ec == asio::error::operation_aborted || opened != opened_) return;
        if (!ec && from_.address().is_v4()) {
          handler_(std::span(buffer_).first(size),
                   Ipv4Address{from_.address().to_v4().to_bytes()});
        }
        Receive();
      });
}

}  // namespace wsc_server
