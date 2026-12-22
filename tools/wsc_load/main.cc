// wsc-load: sends many full universes to a server over one WebSocket, takes
// the sACN that comes out on a loopback socket, and says whether every
// universe kept its rate and how late it came (N-03). Exits 0 when all did.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/flags/usage.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/synchronization/notification.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/ws_client.h"
#include "rtc/rtc.h"
#include "src/e131/e131.h"
#include "src/platform/fine_timers.h"

ABSL_FLAG(std::string, url, "ws://127.0.0.1:4515/ws",
          "The server, on this machine: its sACN comes back over loopback.");
ABSL_FLAG(
    int, universes, 256,
    "Universes of 512 channels (the server's /limits/streams caps them).");
ABSL_FLAG(absl::Duration, duration, absl::Seconds(10), "How long to send.");
ABSL_FLAG(double, min_rate, 0.95,
          "The share that each universe must get of the packets that a 44 Hz "
          "limit lets through; fewer than 44 Hz when this program is late.");
ABSL_FLAG(absl::Duration, max_delay, absl::Milliseconds(45),
          "How late 99% of the packets may be at most: up to one period in the "
          "rate limiter, and as much again.");

namespace wsc_server {
namespace {

using Clock = std::chrono::steady_clock;

constexpr double kRate = 44.0;
constexpr size_t kSlots = 512;
constexpr uint32_t kRoundsKept = 64;  // send times kept, over a second

// The first four slots of a universe hold the round it was sent in.
void PutRound(uint8_t* slots, uint32_t round) {
  for (int i = 0; i < 4; ++i) {
    slots[i] = static_cast<uint8_t>(round >> (8 * i));
  }
}
uint32_t GetRound(std::span<const uint8_t> slots) {
  uint32_t round = 0;
  for (size_t i = 0; i < 4; ++i) round |= uint32_t{slots[i]} << (8 * i);
  return round;
}

// Counts what an exact 44 Hz limit sends of a universe: an update at once when
// the last one was a period ago, else the latest one when the period is over.
class ExactLimit {
 public:
  void Update(Clock::time_point now) {
    Advance(now);
    if (waiting_) return;
    if (now < next_) {
      waiting_ = true;
    } else {
      Send(now);
    }
  }
  // Sends what waits until `now`.
  void Advance(Clock::time_point now) {
    if (waiting_ && next_ <= now) Send(next_);
  }
  [[nodiscard]] int sent() const { return sent_; }

 private:
  void Send(Clock::time_point at) {
    waiting_ = false;
    ++sent_;
    next_ = at + std::chrono::duration_cast<Clock::duration>(
                     std::chrono::duration<double>(1 / kRate));
  }

  Clock::time_point next_;  // no update goes out before
  bool waiting_ = false;
  int sent_ = 0;
};

struct UniversePacket {
  std::vector<uint8_t> bytes;
  size_t values_at = 0;  // where its channel values start
};

// The STREAM_CHANNELS packet of a universe for sACN to 127.0.0.1:port.
absl::StatusOr<UniversePacket> EncodeUniverse(uint16_t universe,
                                              uint16_t port) {
  const std::array<uint8_t, kSlots> values{};
  const std::array<uint8_t, 6> to = {127,
                                     0,
                                     0,
                                     1,
                                     static_cast<uint8_t>(port >> 8),
                                     static_cast<uint8_t>(port & 0xFF)};
  UniversePacket out;
  out.bytes.resize(kSlots + 128);  // values, header and target
  const absl::StatusOr<size_t> size = wsc::Encode(
      {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                  .id = universe},
       .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kSacn,
                                             .iface = wsc::Iface::kUdp,
                                             .addr_type = wsc::AddrType::kIpv4,
                                             .addr_data = to,
                                             .params = {}},
       .body =
           wsc::StreamChannels{
               .universe = universe, .start_channel = 1, .values = values}},
      out.bytes);
  if (!size.ok()) return size.status();
  out.bytes.resize(*size);
  const absl::StatusOr<wsc::Packet> packet = wsc::Decode(out.bytes);
  if (!packet.ok()) return packet.status();
  out.values_at = static_cast<size_t>(
      std::get<wsc::StreamChannels>(packet->body).values.data() -
      out.bytes.data());
  return out;
}

struct Load {
  explicit Load(size_t universes)
      : sent(universes * kRoundsKept), received(universes) {}

  // When universe u (from 0) was sent in a round: [u * kRoundsKept + round %
  // kRoundsKept].
  std::vector<std::atomic<Clock::rep>> sent;
  // The receiver's, until it is joined.
  std::vector<int> received;  // packets of each universe
  std::vector<float> delays_ms;
};

void Receive(asio::ip::udp::socket& socket, const std::atomic<bool>& stop,
             Load& load) {
  std::array<uint8_t, e131::kMaxPacketSize> buffer{};
  while (!stop) {
    asio::error_code ec;
    const size_t size = socket.receive(asio::buffer(buffer), 0, ec);
    const Clock::time_point now = Clock::now();
    if (ec) {
      std::this_thread::sleep_for(std::chrono::microseconds(200));
      continue;
    }
    const auto packet = e131::Decode(std::span(buffer).first(size));
    if (!packet.ok()) continue;
    const auto* data = std::get_if<e131::DataPacket>(&*packet);
    if (data == nullptr || data->slots.size() != kSlots) continue;
    const size_t universe = data->universe - size_t{1};
    if (universe >= load.received.size()) continue;
    ++load.received[universe];
    const Clock::time_point sent{
        Clock::duration(load.sent[(universe * kRoundsKept) +
                                  (GetRound(data->slots) % kRoundsKept)])};
    load.delays_ms.push_back(
        std::chrono::duration<float, std::milli>(now - sent).count());
  }
}

absl::Status Run() {
  const int universes = absl::GetFlag(FLAGS_universes);
  if (universes < 1 || universes > 63999) {
    return absl::InvalidArgumentError("--universes must be 1 to 63999");
  }
  const FineTimers fine_timers;
  asio::io_context io;
  asio::ip::udp::socket socket(io, {asio::ip::make_address_v4("127.0.0.1"), 0});
  asio::error_code ec;
  if (socket.set_option(asio::socket_base::receive_buffer_size(8 << 20), ec)) {
    std::cerr << "small receive buffer, packets may get lost: " << ec.message()
              << "\n";
  }
  socket.non_blocking(true);

  std::vector<UniversePacket> packets;
  for (int u = 1; u <= universes; ++u) {
    absl::StatusOr<UniversePacket> packet = EncodeUniverse(
        static_cast<uint16_t>(u), socket.local_endpoint().port());
    if (!packet.ok()) return packet.status();
    packets.push_back(*std::move(packet));
  }

  absl::Notification open;
  const absl::StatusOr<std::unique_ptr<WsClient>> client =
      WsClient::Open(absl::GetFlag(FLAGS_url),
                     {.on_open = [&open] { open.Notify(); },
                      .on_message = [](const std::vector<uint8_t>&) {},
                      .on_closed = [](std::string_view) {}});
  if (!client.ok()) return client.status();
  if (!open.WaitForNotificationWithTimeout(absl::Seconds(10))) {
    return absl::UnavailableError("cannot connect");
  }

  Load load(static_cast<size_t>(universes));
  std::atomic<bool> stop = false;
  std::thread receiver([&] { Receive(socket, stop, load); });
  const auto rounds = static_cast<uint32_t>(
      absl::ToDoubleSeconds(absl::GetFlag(FLAGS_duration)) * kRate);
  std::vector<ExactLimit> limits(packets.size());
  const Clock::time_point start = Clock::now();
  uint32_t late_rounds = 0;  // this program's own, not the server's
  for (uint32_t round = 0; round < rounds; ++round) {
    const auto due = start + std::chrono::duration_cast<Clock::duration>(
                                 std::chrono::duration<double>(round / kRate));
    std::this_thread::sleep_until(due);
    if (Clock::now() - due > std::chrono::milliseconds(10)) ++late_rounds;
    for (size_t u = 0; u < packets.size(); ++u) {
      PutRound(packets[u].bytes.data() + packets[u].values_at, round);
      const Clock::time_point now = Clock::now();
      load.sent[(u * kRoundsKept) + (round % kRoundsKept)] =
          now.time_since_epoch().count();
      limits[u].Update(now);
      (*client)->Send(packets[u].bytes);
    }
  }
  // What is still under way; well before the first keepalive repeat (1 s).
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  stop = true;
  receiver.join();

  if (load.delays_ms.empty()) return absl::DataLossError("no sACN came back");
  absl::c_sort(load.delays_ms);
  const auto delay = [&load](double share) {
    return load.delays_ms[static_cast<size_t>(
        share * static_cast<double>(load.delays_ms.size() - 1))];
  };
  double worst = 1;  // share of what the limit lets through
  for (size_t u = 0; u < limits.size(); ++u) {
    limits[u].Advance(Clock::now());
    worst = std::min(worst,
                     static_cast<double>(load.received[u]) / limits[u].sent());
  }
  std::cout << absl::StreamFormat(
      "%d universes, %d rounds at %.0f Hz (%d sent late by this program)\n"
      "worst universe: %.0f%% of the packets that 44 Hz lets through (%d)\n"
      "delay in ms: median %.2f, 99%% %.2f, longest %.2f\n",
      universes, rounds, kRate, late_rounds, worst * 100, limits.front().sent(),
      delay(0.5), delay(0.99), delay(1.0));
  if (worst < absl::GetFlag(FLAGS_min_rate)) {
    return absl::DataLossError("a universe did not keep its rate");
  }
  if (absl::Milliseconds(delay(0.99)) > absl::GetFlag(FLAGS_max_delay)) {
    return absl::DeadlineExceededError("the packets came too late");
  }
  return absl::OkStatus();
}

}  // namespace
}  // namespace wsc_server

int main(int argc, char** argv) {
  absl::SetProgramUsageMessage(
      "Loads a server on this machine with many universes at 44 Hz and "
      "checks the sACN it sends.\n"
      "  wsc-load --universes=1000 --duration=30s");
  absl::ParseCommandLine(argc, argv);
  const absl::Status status = wsc_server::Run();
  rtcCleanup();  // joins libdatachannel's threads before static destructors
  if (status.ok()) return EXIT_SUCCESS;
  std::cerr << "wsc-load: " << status << "\n";
  return EXIT_FAILURE;
}
