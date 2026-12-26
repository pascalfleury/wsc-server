#include "src/feedback/feedback_router.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/time/time.h"
#include "libwsc_server/asio.h"
#include "src/common/config_error.h"
#include "src/common/json_text.h"
#include "src/platform/ip_address.h"
#include "src/shaping/source_id.h"

namespace wsc_server {
namespace {

using config::Json;

// How soon to ask again whether a slow client keeps up.
constexpr absl::Duration kRetry = absl::Milliseconds(20);

// Whether the route takes the message.
bool Takes(const FeedbackRoute& route, const Feedback& feedback) {
  if (route.source && feedback.message.value("source", "") != *route.source) {
    return false;
  }
  return !route.address || (!feedback.address.empty() &&
                            route.address->MatchText(feedback.address));
}

}  // namespace

std::optional<std::string> HostAddress(std::string_view text) {
  if (text.starts_with('[')) {
    const size_t end = text.find(']');
    if (end == std::string_view::npos) return std::nullopt;
    text = text.substr(1, end - 1);
  } else if (std::ranges::count(text, ':') == 1) {
    text = text.substr(0, text.find(':'));
  }
  if (const auto v4 = ParseIpv4(text)) {
    return ToString(*v4);
  }
  const auto v6 = ParseIpv6(text);
  if (!v6) return std::nullopt;
  const asio::ip::address_v6 address(*v6);
  if (address.is_v4_mapped()) {
    return asio::ip::make_address_v4(asio::ip::v4_mapped, address).to_string();
  }
  const size_t zone = std::min(text.find('%'), text.size());
  return address.to_string().append(text.substr(zone));
}

FeedbackRouter::FeedbackRouter(const asio::any_io_executor& executor,
                               const Clock& clock,
                               std::vector<FeedbackRoute> routes,
                               FeedbackLimits limits, Metrics& metrics)
    : strand_(asio::make_strand(executor)),
      timer_(strand_, [this] { Tick(); }),
      clock_(clock),
      routes_(std::move(routes)),
      limits_(limits),
      params_(metrics.Stream({"feedback", "params"})),
      received_(metrics.At({"feedback", "received"})),
      events_sent_(metrics.At({"feedback", "events", "sent"})),
      dropped_(metrics.At({"feedback", "dropped"})) {}

void FeedbackRouter::Publish(Feedback feedback) {
  if (queued_.fetch_add(1) >= limits_.queued.Get()) {
    queued_.fetch_sub(1);
    dropped_.Add();
    return;
  }
  asio::post(strand_, [this, feedback = std::move(feedback)] {
    queued_.fetch_sub(1);
    received_.Add();
    Deliver(feedback);
    // One pass over the clients after a burst, not one per message.
    if (tick_posted_) return;
    tick_posted_ = true;
    asio::post(strand_, [this] {
      tick_posted_ = false;
      Tick();
    });
  });
}

uint64_t FeedbackRouter::Connect(std::weak_ptr<FeedbackSink> session,
                                 std::string_view peer) {
  const uint64_t id = ++last_id_;
  asio::post(strand_, [this, id, session = std::move(session),
                       host = HostAddress(peer).value_or("")]() mutable {
    clients_[id] = std::make_unique<Client>(
        Client{.session = std::move(session),
               .host = std::move(host),
               .params = ParamStreams<std::string, Text>(
                   {.min_send_interval = kMinSendInterval,
                    .keepalive_interval = absl::ZeroDuration()},
                   params_),
               .events = {}});
  });
  return id;
}

void FeedbackRouter::Disconnect(uint64_t id) {
  asio::post(strand_, [this, id] { clients_.erase(id); });
}

void FeedbackRouter::Deliver(const Feedback& feedback) {
  const auto route = std::ranges::find_if(
      routes_,
      [&feedback](const FeedbackRoute& r) { return Takes(r, feedback); });
  const auto text =
      std::make_shared<const std::string>(config::DumpJson(feedback.message));
  std::string key;
  if (!feedback.event) {
    Json item = feedback.message;
    item.erase("value");
    key = config::DumpJson(item);
  }
  for (auto& [id, client] : clients_) {
    if (route != routes_.end() &&
        std::ranges::find(route->sessions, client->host) ==
            route->sessions.end()) {
      continue;
    }
    if (feedback.event) {
      if (client->events.size() < limits_.events.Get()) {
        client->events.push_back(text);
      } else {
        dropped_.Add();
      }
    } else if (client->params.size() < limits_.params.Get() ||
               client->params.contains(key)) {
      // Nobody owns a feedback parameter, so this cannot fail.
      client->params.Update(SourceId::kNone, key, text, nullptr).IgnoreError();
    } else {
      dropped_.Add();
    }
  }
}

void FeedbackRouter::Tick() {
  const absl::Time now = clock_.Now();
  absl::Time next = absl::InfiniteFuture();
  for (auto& [id, client] : clients_) {
    next = std::min(next, Tick(*client, now));
  }
  timer_.ArmFor(next, now);
}

absl::Time FeedbackRouter::Tick(Client& client, absl::Time now) {
  const std::shared_ptr<FeedbackSink> session = client.session.lock();
  if (session == nullptr) return absl::InfiniteFuture();  // about to go
  while (!client.events.empty() && session->ReadyForFeedback()) {
    session->SendFeedback(std::move(client.events.front()));
    client.events.pop_front();
    events_sent_.Add();
  }
  const absl::Time next = client.params.Poll(
      now,
      [&session, now](const std::string& /*key*/) {
        return session->ReadyForFeedback() ? absl::InfinitePast()
                                           : now + kRetry;
      },
      [&session](const std::string& /*key*/, const Text& text) {
        session->SendFeedback(text);
      });
  return client.events.empty() ? next : std::min(next, now + kRetry);
}

}  // namespace wsc_server
