#include "src/discovery/mdns_announcer.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "absl/log/log.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "libwsc_server/asio.h"

namespace wsc_server {
namespace {

constexpr size_t kMaxLabel = 63;
constexpr size_t kMaxTxtEntry = 255;

// `text` cut to at most `max` bytes, before a UTF-8 continuation byte.
std::string_view CutUtf8(std::string_view text, size_t max) {
  if (text.size() <= max) return text;
  size_t end = max;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
    --end;
  }
  return text.substr(0, end);
}

}  // namespace

std::string InstanceName(std::string_view name, int number) {
  if (number < 2) return std::string(CutUtf8(name, kMaxLabel));
  const std::string suffix = absl::StrCat(" (", number, ")");
  return absl::StrCat(CutUtf8(name, kMaxLabel - suffix.size()), suffix);
}

TxtEntries Txt(const Announcement& announcement) {
  TxtEntries txt = {{"id", announcement.id},
                    {"name", announcement.name},
                    {"ver", announcement.version},
                    {"outputs", absl::StrJoin(announcement.outputs, ",")},
                    {"api", absl::StrCat(announcement.api_port)}};
  for (auto& [key, value] : txt) {
    value = std::string(CutUtf8(value, kMaxTxtEntry - key.size() - 1));
  }
  return txt;
}

std::string EncodeTxt(
    std::span<const std::pair<std::string, std::string>> txt) {
  std::string record;
  for (const auto& [key, value] : txt) {
    const std::string entry = absl::StrCat(key, "=", value);
    record += static_cast<char>(entry.size());
    record += entry;
  }
  return record;
}

absl::StatusOr<std::unique_ptr<MdnsAnnouncer>> MdnsAnnouncer::Create(
    Announcement announcement) {
  std::unique_ptr<MdnsAnnouncer> announcer(
      new MdnsAnnouncer(std::move(announcement)));
  absl::StatusOr<MdnsRegistrationPtr> registration =
      RegisterMdns(announcer->io_.get_executor(), announcer->announcement_);
  if (!registration.ok()) return registration.status();
  announcer->registration_ = *std::move(registration);
  announcer->thread_ = std::jthread([io = &announcer->io_] { io->run(); });
  return announcer;
}

MdnsAnnouncer::MdnsAnnouncer(Announcement announcement)
    : work_(asio::make_work_guard(io_)),
      announcement_(std::move(announcement)) {}

MdnsAnnouncer::~MdnsAnnouncer() {
  work_.reset();
  io_.stop();
  thread_ = {};  // joins
  registration_.reset();
}

void MdnsAnnouncer::Update(Announcement announcement) {
  asio::post(io_, [this, announcement = std::move(announcement)] {
    if (announcement == announcement_ && registration_ != nullptr) return;
    registration_.reset();
    announcement_ = announcement;
    absl::StatusOr<MdnsRegistrationPtr> registration =
        RegisterMdns(io_.get_executor(), announcement_);
    if (!registration.ok()) {
      LOG(WARNING) << "Not announced as \"" << announcement_.name
                   << "\": " << registration.status();
      return;
    }
    registration_ = *std::move(registration);
  });
}

}  // namespace wsc_server
