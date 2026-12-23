#ifndef WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAMS_H_
#define WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAMS_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc_server/value.h"
#include "src/metrics/metrics.h"
#include "src/shaping/range_locks.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_buffer.h"
#include "src/shaping/universe_stream.h"

namespace wsc_server {

// The streams of one DMX-family output by `Key`, each with the `State` that
// its protocol keeps. Not thread-safe: lives on its adapter's strand.
template <typename Key, typename State>
class UniverseStreams {
 public:
  // What a stream starts with.
  struct Start {
    StreamName name;
    std::string instance;  // first part of its counters' name; then universe
    State state;
  };

  // Counts under /outputs/<output>/streams.
  UniverseStreams(UniverseStreamConfig config, std::string output,
                  Metrics& metrics,
                  Live<size_t> max = std::numeric_limits<size_t>::max())
      : config_(std::move(config)),
        output_(std::move(output)),
        metrics_(metrics),
        max_(max) {}

  // A slice for the stream `key`, which start() describes if it is new.
  // CONFIG_ERROR for one stream more than the maximum; no stream starts with
  // a slice that is refused.
  absl::Status Apply(const Key& key, SourceId source, uint8_t priority,
                     const wsc::StreamChannels& channels, auto start) {
    auto it = streams_.find(key);
    const bool inserted = it == streams_.end();
    if (inserted) {
      if (streams_.size() >= max_.Get()) {
        return wsc::Error(
            wsc::ErrorCode::kConfigError,
            absl::StrCat("already ", max_.Get(), " streams (/limits/streams)"));
      }
      Start with = start();
      with.name.output = output_;
      const StreamCounters counters =
          metrics_.Stream({"outputs", output_, "streams"},
                          {with.instance, absl::StrCat(with.name.universe)});
      it = streams_
               .try_emplace(key,
                            Stream{.universe = UniverseStream(
                                       config_, std::move(with.name), counters),
                                   .state = std::move(with.state)})
               .first;
    }
    absl::Status status = it->second.universe.Apply(
        source, priority, channels.start_channel, channels.values);
    if (!status.ok() && inserted) streams_.erase(it);
    return status;
  }

  // Takes the source out of every stream. Calls ended(key, stream, state) for
  // each that ends by its loss action, which is then gone.
  void Remove(SourceId source, auto ended) {
    for (auto& [key, stream] : streams_) stream.universe.Remove(source);
    DropEnded(ended);
  }

  // Calls send(key, stream, state, frame) for each stream that is due, and
  // ended() as Remove() does for each that was ended. Returns the next
  // deadline, InfiniteFuture when no stream will be due.
  absl::Time Poll(absl::Time now, auto send, auto ended) {
    DropEnded(ended);
    absl::Time next = absl::InfiniteFuture();
    for (auto& [key, stream] : streams_) {
      if (const UniverseFrame* frame = stream.universe.Poll(now)) {
        send(key, stream.universe, stream.state, *frame);
      }
      next = std::min(next, stream.universe.NextDeadline());
    }
    return next;
  }

  void ForEachKey(auto use) const {
    for (const auto& [key, stream] : streams_) use(key);
  }
  std::vector<UniverseStream*> Universes() {
    std::vector<UniverseStream*> universes;
    universes.reserve(streams_.size());
    for (auto& [key, stream] : streams_) universes.push_back(&stream.universe);
    return universes;
  }
  [[nodiscard]] size_t size() const { return streams_.size(); }
  [[nodiscard]] bool empty() const { return streams_.empty(); }

 private:
  struct Stream {
    UniverseStream universe;
    State state;
  };

  void DropEnded(auto ended) {
    absl::erase_if(streams_, [&](auto& entry) {
      auto& [key, stream] = entry;
      if (!stream.universe.ended()) return false;
      ended(key, stream.universe, stream.state);
      return true;
    });
  }

  const UniverseStreamConfig config_;
  const std::string output_;
  Metrics& metrics_;
  Live<size_t> max_;
  absl::flat_hash_map<Key, Stream> streams_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAMS_H_
