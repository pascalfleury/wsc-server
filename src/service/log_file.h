#ifndef WSC_SERVER_SRC_SERVICE_LOG_FILE_H_
#define WSC_SERVER_SRC_SERVICE_LOG_FILE_H_

#include <cstdint>
#include <filesystem>
#include <fstream>

#include "absl/base/thread_annotations.h"
#include "absl/log/log_entry.h"
#include "absl/log/log_sink.h"
#include "absl/synchronization/mutex.h"

namespace wsc_server {

// Writes the log to a file too, from construction to destruction: for a
// service whose stderr nobody keeps. A file that would exceed `max_bytes`
// becomes "<file>.1", in place of the one before it.
class LogFile final : public absl::LogSink {
 public:
  explicit LogFile(std::filesystem::path file,
                   uintmax_t max_bytes = uintmax_t{10} << 20);
  ~LogFile() override;

  void Send(const absl::LogEntry& entry) override ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  void Open(std::ios::openmode mode) ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);

  const std::filesystem::path file_;
  const uintmax_t max_bytes_;
  absl::Mutex mutex_;
  std::ofstream out_ ABSL_GUARDED_BY(mutex_);
  uintmax_t size_ ABSL_GUARDED_BY(mutex_) = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SERVICE_LOG_FILE_H_
