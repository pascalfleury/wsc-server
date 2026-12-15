#include "src/discovery/mdns_announcer.h"

#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "libwsc_server/asio.h"

namespace wsc_server {
namespace {

constexpr size_t kMaxLabel = 63;
constexpr size_t kMaxTxtEntry = 255;
constexpr std::chrono::seconds kRetryInterval{10};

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

MdnsAnnouncer::MdnsAnnouncer(Announcement announcement)
    : work_(asio::make_work_guard(io_)),
      retry_(io_),
      announcement_(std::move(announcement)) {
  asio::post(io_, [this] { Register(); });
  thread_ = std::jthread([this] { io_.run(); });
}

MdnsAnnouncer::~MdnsAnnouncer() {
  work_.reset();
  io_.stop();
  thread_ = {};  // joins
  registration_.reset();
}

void MdnsAnnouncer::Update(Announcement announcement) {
  asio::post(io_, [this, announcement = std::move(announcement)] {
    if (announcement == announcement_ && registration_ != nullptr) return;
    announcement_ = announcement;
    Register();
  });
}

void MdnsAnnouncer::Register() {
  retry_.cancel();
  registration_.reset();
  absl::StatusOr<MdnsRegistrationPtr> registration = RegisterMdns(
      io_.get_executor(), announcement_, [this](const absl::Status& status) {
        // Posted: Fail() deletes the registration that is calling.
        asio::post(io_, [this, status] { Fail(status); });
      });
  if (!registration.ok()) {
    Fail(registration.status());
    return;
  }
  registration_ = *std::move(registration);
  failing_ = false;
}

void MdnsAnnouncer::Fail(const absl::Status& status) {
  if (!failing_) {
    LOG(WARNING) << "Not announced over mDNS as \"" << announcement_.name
                 << "\", clients need the address: " << status;
  }
  failing_ = true;
  registration_.reset();
  // Also cancels the wait of an earlier failure of the same registration.
  retry_.expires_after(kRetryInterval);
  retry_.async_wait([this](const std::error_code& error) {
    if (!error) Register();
  });
}

}  // namespace wsc_server
