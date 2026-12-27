#include "src/app/lock_file.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/memory/memory.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "src/common/config_error.h"
#include "src/common/json_text.h"
#include "src/config/schema_check.h"
#include "src/core/atomic_file.h"
#include "src/shaping/range_locks.h"
#include "src/shaping/universe_buffer.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {
namespace {

using config::Json;

Json Integer(int minimum, int maximum) {
  return {{"type", "integer"}, {"minimum", minimum}, {"maximum", maximum}};
}

// The file: an array with an entry for each lock.
Json Schema() {
  const Json channel = Integer(1, UniverseBuffer::kChannels);
  Json properties = {
      {"output", {{"type", "string"}}},
      {"where", {{"type", "string"}}},
      {"universe", Integer(0, 65535)},
      {"first", channel},
      {"last", channel},
      {"on_loss", {{"enum", Json::array({"hold", "safe_value"})}}},
      {"values", {{"type", "array"}, {"items", Integer(0, 255)}}}};
  Json required = Json::array();
  for (const auto& [key, schema] : properties.items()) required.push_back(key);
  return {{"type", "array"},
          {"items",
           {{"type", "object"},
            {"properties", std::move(properties)},
            {"required", std::move(required)}}}};
}

Json ToJson(const RangeLock& lock) {
  return {{"output", lock.stream.output},
          {"where", lock.stream.where},
          {"universe", lock.stream.universe},
          {"first", lock.range.first},
          {"last", lock.range.last},
          {"on_loss", ToString(lock.range.on_loss)},
          {"values", lock.range.values}};
}

absl::StatusOr<std::vector<RangeLock>> Read(const std::filesystem::path& file) {
  std::error_code ec;
  if (!std::filesystem::exists(file, ec)) {
    if (!ec) return std::vector<RangeLock>();
    return absl::UnavailableError(
        absl::StrCat("cannot access \"", file.string(), "\": ", ec.message()));
  }
  std::ifstream in(file, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  absl::Status bad = absl::DataLossError(
      absl::StrCat("\"", file.string(),
                   "\" is not a list of locked ranges; fix it, or remove it to "
                   "release them all"));
  const absl::StatusOr<Json> entries = config::ParseJson(text.str());
  if (!in || !entries.ok() ||
      !config::CheckSchema(Schema(), *entries, "").empty()) {
    return bad;
  }
  std::vector<RangeLock> locks;
  for (const Json& entry : *entries) {
    LockedRange range{.first = entry["first"].get<uint16_t>(),
                      .last = entry["last"].get<uint16_t>(),
                      .on_loss = entry["on_loss"] == "hold"
                                     ? RangeLoss::kHold
                                     : RangeLoss::kSafeValue,
                      .values = entry["values"].get<std::vector<uint8_t>>()};
    if (range.first > range.last ||
        range.values.size() != size_t{range.last} - range.first + 1) {
      return bad;
    }
    locks.push_back({.stream = {.output = entry["output"].get<std::string>(),
                                .where = entry["where"].get<std::string>(),
                                .universe = entry["universe"].get<uint16_t>()},
                     .range = std::move(range)});
  }
  return locks;
}

}  // namespace

absl::StatusOr<std::unique_ptr<LockFile>> LockFile::Open(
    std::filesystem::path file, absl::Duration retry) {
  const absl::StatusOr<std::vector<RangeLock>> locks = Read(file);
  if (!locks.ok()) return locks.status();
  for (const RangeLock& lock : *locks) {
    LOG(WARNING) << lock.stream.output << " universe " << lock.stream.universe
                 << " channels " << lock.range.first << "-" << lock.range.last
                 << " at " << lock.stream.where
                 << " are still locked (/state/outputs/" << lock.stream.output
                 << "/locks)";
  }
  return absl::WrapUnique(new LockFile(std::move(file), retry, *locks));
}

LockFile::LockFile(std::filesystem::path file, absl::Duration retry,
                   const std::vector<RangeLock>& locks)
    : file_(std::move(file)),
      retry_(retry),
      locks_(locks,
             [this] {
               const absl::MutexLock lock(mutex_);
               changed_ = true;
               if (on_change_) on_change_();
             }),
      writer_([this] { WriteChanges(); }) {}

LockFile::~LockFile() {
  {
    const absl::MutexLock lock(mutex_);
    stop_ = true;
  }
  writer_.join();
}

void LockFile::WriteChanges() {
  bool failed = false;
  while (true) {
    bool stop = false;
    {
      const absl::MutexLock lock(mutex_);
      mutex_.AwaitWithTimeout(
          absl::Condition(
              +[](LockFile* self) ABSL_EXCLUSIVE_LOCKS_REQUIRED(self->mutex_) {
                return self->changed_ || self->stop_;
              },
              this),
          failed ? retry_ : absl::InfiniteDuration());
      stop = stop_;
      if (stop && !changed_ && !failed) return;
      changed_ = false;
    }
    const absl::Status written = Write();
    failed = !written.ok();
    if (failed) {
      LOG(ERROR) << "locked ranges are not saved, a restart of the process "
                    "may release or lock them again: "
                 << written;
    }
    if (stop) return;
  }
}

absl::Status LockFile::Write() const {
  Json entries = Json::array();
  for (const RangeLock& lock : locks_.All()) entries.push_back(ToJson(lock));
  return WriteFileAtomically(file_, config::DumpJson(entries));
}

}  // namespace wsc_server
