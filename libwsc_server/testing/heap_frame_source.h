#ifndef WSC_SERVER_LIBWSC_SERVER_TESTING_HEAP_FRAME_SOURCE_H_
#define WSC_SERVER_LIBWSC_SERVER_TESTING_HEAP_FRAME_SOURCE_H_

#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>

#include "absl/status/statusor.h"
#include "libwsc_server/frame.h"

namespace wsc_server {

// A FrameSource that allocates a new Frame for every message.
class HeapFrameSource final : public FrameSource {
 public:
  absl::StatusOr<std::shared_ptr<const Frame>> AcquireCopy(
      std::span<const uint8_t> bytes) override {
    auto frame = std::make_shared<Frame>(bytes.size());
    std::ranges::copy(bytes, frame->mutable_buffer().begin());
    frame->set_size(bytes.size());
    return frame;
  }
};

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_TESTING_HEAP_FRAME_SOURCE_H_
