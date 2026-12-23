#include "src/outputs/artnet/artnet_listener.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/log/log.h"
#include "absl/random/distributions.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/asio.h"
#include "src/artnet/artnet.h"
#include "src/platform/ip_address.h"

namespace wsc_server {
namespace {

// The local address the OS would send to `peer` from: the one to report.
asio::ip::address_v4 LocalAddressFor(const asio::any_io_executor& executor,
                                     const asio::ip::address_v4& peer) {
  asio::ip::udp::socket probe(executor);
  asio::error_code ec;
  if (probe.open(asio::ip::udp::v4(), ec) ||
      probe.connect({peer, artnet::kPort}, ec)) {
    return {};
  }
  const asio::ip::udp::endpoint local = probe.local_endpoint(ec);
  return ec ? asio::ip::address_v4() : local.address().to_v4();
}

}  // namespace

absl::StatusOr<std::unique_ptr<ArtNetListener>> ArtNetListener::Create(
    const asio::any_io_executor& executor, ArtNetListenerOptions options) {
  asio::strand<asio::any_io_executor> strand = asio::make_strand(executor);
  asio::ip::udp::socket socket(strand);
  asio::error_code ec;
  // Other Art-Net software on this host may listen on the same port.
  if (socket.open(asio::ip::udp::v4(), ec) ||
      socket.set_option(asio::socket_base::reuse_address(true), ec) ||
      socket.set_option(asio::socket_base::broadcast(true), ec) ||
      // Send() runs on other threads while the strand receives: set here, or
      // the first receive would set it meanwhile.
      socket.non_blocking(true, ec) ||
      socket.bind({asio::ip::address_v4::any(), options.port}, ec)) {
    return absl::UnavailableError(
        absl::StrCat("cannot listen for Art-Net on UDP port ", options.port,
                     ": ", ec.message()));
  }
  return std::unique_ptr<ArtNetListener>(new ArtNetListener(
      std::move(strand), std::move(socket), std::move(options)));
}

ArtNetListener::ArtNetListener(asio::strand<asio::any_io_executor> strand,
                               asio::ip::udp::socket socket,
                               ArtNetListenerOptions options)
    : strand_(std::move(strand)),
      socket_(std::move(socket)),
      poll_timer_(strand_),
      options_(std::move(options)),
      port_(socket_.local_endpoint().port()) {}

void ArtNetListener::Start(ArtNetListenerEvents events) {
  asio::post(strand_, [this, events = std::move(events)]() mutable {
    events_ = std::move(events);
    Receive();
    if (options_.always_poll) {
      polling_ = true;
      Poll();
    }
  });
}

void ArtNetListener::SetActive(bool active) {
  asio::post(strand_, [this, active] {
    if (active == polling_ || options_.always_poll) return;
    polling_ = active;
    if (polling_) {
      Poll();
    } else {
      poll_timer_.cancel();
    }
  });
}

void ArtNetListener::SetPollTo(std::vector<Ipv4Endpoint> poll_to) {
  asio::post(strand_, [this, poll_to = std::move(poll_to)]() mutable {
    options_.poll_to = std::move(poll_to);
  });
}

absl::Status ArtNetListener::Send(const Ipv4Endpoint& to,
                                  std::span<const uint8_t> datagram) {
  asio::error_code ec;
  socket_.send_to(asio::buffer(datagram.data(), datagram.size()),
                  {asio::ip::address_v4(to.address), to.port}, 0, ec);
  if (!ec) return absl::OkStatus();
  return absl::UnavailableError(
      absl::StrCat("Art-Net to ", ToString(to), ": ", ec.message()));
}

void ArtNetListener::Receive() {
  socket_.async_receive_from(
      asio::buffer(buffer_), from_,
      [this](const asio::error_code& ec, size_t size) {
        if (ec == asio::error::operation_aborted) return;
        if (!ec && from_.address().is_v4()) {
          const absl::StatusOr<artnet::Received> received =
              artnet::Decode(std::span(buffer_).first(size));
          if (!received.ok()) {
            // Not for us: other Art-Net traffic, or not Art-Net at all.
          } else if (const auto* poll = std::get_if<artnet::Poll>(&*received)) {
            OnPoll(*poll, from_.address().to_v4());
          } else {
            Report(*received, Ipv4Address{from_.address().to_v4().to_bytes()});
          }
        }
        Receive();
      });
}

void ArtNetListener::Report(const artnet::Received& received,
                            const Ipv4Address& from) {
  if (const auto* node = std::get_if<artnet::Node>(&received)) {
    if (events_.on_node && !IsSelf(*node)) events_.on_node(*node);
  } else if (const auto* tod = std::get_if<artnet::TodData>(&received)) {
    if (events_.on_tod) events_.on_tod(from, *tod);
  } else if (const auto* rdm = std::get_if<artnet::RdmPacket>(&received)) {
    if (events_.on_rdm) events_.on_rdm(from, *rdm);
  }
}

bool ArtNetListener::IsSelf(const artnet::Node& node) {
  if (node.short_name != options_.short_name ||
      node.long_name != options_.long_name) {
    return false;
  }
  const asio::ip::address_v4 ip(node.ip);
  return LocalAddressFor(strand_, ip) == ip;
}

void ArtNetListener::OnPoll(const artnet::Poll& poll,
                            const asio::ip::address_v4& poller) {
  if (!options_.strict) {
    Reply(poller);
    return;
  }
  // The server has no ports, so none is in a targeted ArtPoll's range.
  if ((poll.flags & artnet::kPollFlagTargeted) != 0) return;
  // Art-Net 4: wait up to 1 s, so that large systems do not answer at once.
  auto timer = std::make_shared<asio::steady_timer>(
      strand_, std::chrono::milliseconds(absl::Uniform(random_, 0, 1000)));
  timer->async_wait([this, timer, poller](const asio::error_code& ec) {
    if (!ec) Reply(poller);
  });
}

void ArtNetListener::Reply(const asio::ip::address_v4& poller) {
  replies_ = static_cast<uint16_t>(replies_ % 9999 + 1);
  // Art-Net node report: "#xxxx [yyyy] text", xxxx = 0001 (RcPowerOk).
  const std::string report =
      std::format("#0001 [{:04}] wsc-server running", replies_);
  const absl::StatusOr<size_t> size = artnet::EncodePollReply(
      {.ip = Ipv4Address{LocalAddressFor(strand_, poller).to_bytes()},
       .short_name = options_.short_name,
       .long_name = options_.long_name,
       .node_report = report},
      reply_);
  if (!size.ok()) {
    LOG_EVERY_N_SEC(WARNING, 5) << "ArtPollReply: " << size.status();
    return;
  }
  asio::error_code ec;
  socket_.send_to(asio::buffer(reply_.data(), *size),
                  {poller, options_.reply_port}, 0, ec);
  if (ec) {
    LOG_EVERY_N_SEC(WARNING, 5)
        << "ArtPollReply to " << poller.to_string() << ": " << ec.message();
  }
}

void ArtNetListener::Poll() {
  std::array<uint8_t, artnet::kPollSize> poll{};
  if (artnet::EncodePoll(poll).ok()) {
    for (const Ipv4Endpoint& to : options_.poll_to) {
      const absl::Status sent = Send(to, poll);
      LOG_IF_EVERY_N_SEC(WARNING, !sent.ok(), 5) << sent;
    }
  }
  poll_timer_.expires_after(
      absl::ToChronoNanoseconds(options_.poll_interval.Get()));
  poll_timer_.async_wait([this](const asio::error_code& ec) {
    if (!ec && polling_) Poll();
  });
}

}  // namespace wsc_server
