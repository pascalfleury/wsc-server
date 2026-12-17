#ifndef WSC_SERVER_LIBWSC_SERVER_TESTING_FAKE_REPLY_SINK_H_
#define WSC_SERVER_LIBWSC_SERVER_TESTING_FAKE_REPLY_SINK_H_

#include <cstdint>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "libwsc/packet.h"
#include "libwsc_server/packet_handler.h"

namespace wsc_server {

// Records the results and answers adapters report. Not thread-safe.
class FakeReplySink final : public ReplySink {
 public:
  struct Result {
    uint32_t id;
    absl::Status status;
  };

  struct Answer {
    uint32_t id;
    QueryAnswer answer;
  };

  void OnResult(const wsc::Header& header,
                const absl::Status& status) override {
    results.push_back({.id = header.id, .status = status});
  }

  void OnAnswer(const wsc::Header& header, QueryAnswer answer) override {
    answers.push_back({.id = header.id, .answer = std::move(answer)});
  }

  std::vector<Result> results;
  std::vector<Answer> answers;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_TESTING_FAKE_REPLY_SINK_H_
