#include "src/service/log_file.h"

#include <cstdint>
#include <filesystem>
#include <ios>
#include <string_view>
#include <system_error>
#include <utility>

#include "absl/log/log.h"
#include "absl/log/log_entry.h"
#include "absl/log/log_sink_registry.h"
#include "absl/synchronization/mutex.h"

namespace wsc_server {

LogFile::LogFile(std::filesystem::path file, uintmax_t max_bytes)
    : file_(std::move(file)), max_bytes_(max_bytes) {
  bool open = false;
  {
    const absl::MutexLock lock(mutex_);
    std::error_code ignored;  // Open() fails then
    std::filesystem::create_directories(file_.parent_path(), ignored);
    Open(std::ios::app);
    open = out_.is_open();
  }
  if (!open) {
    LOG(ERROR) << "cannot write the log to \"" << file_.string() << '"';
  }
  absl::AddLogSink(this);
}

LogFile::~LogFile() { absl::RemoveLogSink(this); }

void LogFile::Send(const absl::LogEntry& entry) {
  const std::string_view text = entry.text_message_with_prefix_and_newline();
  const absl::MutexLock lock(mutex_);
  if (size_ > 0 && size_ + text.size() > max_bytes_) {
    out_.close();
    std::filesystem::path old = file_;
    old += ".1";
    std::error_code ignored;  // the file starts again all the same
    std::filesystem::rename(file_, old, ignored);
    Open(std::ios::trunc);
  }
  out_.clear();  // a full disk may have room again
  out_ << text << std::flush;
  size_ += text.size();
}

void LogFile::Open(std::ios::openmode mode) {
  out_.open(file_, std::ios::binary | std::ios::out | mode);
  std::error_code none;
  size_ = std::filesystem::file_size(file_, none);
  if (none) size_ = 0;
}

}  // namespace wsc_server
