// Runs the termios2 port on a pseudo-terminal: the closest thing to a serial
// port without hardware. A pty ignores the baud rate and has no modem lines.
#include "src/usb_dmx/backend/linux/termios2_serial_port.h"

#include <fcntl.h>
#include <pty.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/usb_dmx/hal/serial_port.h"

namespace wsc_server::usb_dmx {
namespace {

using ::testing::ElementsAre;

class Termios2SerialPortTest : public testing::Test {
 protected:
  void SetUp() override {
    std::array<char, 128> name{};
    ASSERT_EQ(::openpty(&master_, &slave_, name.data(), nullptr, nullptr), 0);
    path_ = name.data();
  }
  void TearDown() override {
    ::close(master_);
    ::close(slave_);
  }

  int master_ = -1;
  int slave_ = -1;
  std::string path_;
};

TEST_F(Termios2SerialPortTest, ConfiguresWritesAndReads) {
  auto port = Termios2SerialPortOpener().Open(path_);
  ASSERT_TRUE(port.ok()) << port.status();
  ASSERT_TRUE((*port)->Configure({}).ok());

  constexpr std::array<uint8_t, 3> kOut = {0x7E, 0x00, 0xE7};
  ASSERT_TRUE((*port)->Write(kOut, absl::Seconds(1)).ok());
  std::array<uint8_t, 8> got{};
  ASSERT_EQ(::read(master_, got.data(), got.size()), 3);
  EXPECT_THAT(std::span(got).first(3), ElementsAre(0x7E, 0x00, 0xE7));

  std::array<uint8_t, 8> in{};
  auto nothing = (*port)->Read(in, absl::Milliseconds(10));
  ASSERT_TRUE(nothing.ok());
  EXPECT_EQ(*nothing, 0u);

  constexpr std::array<uint8_t, 2> kIn = {1, 2};
  ASSERT_EQ(::write(master_, kIn.data(), kIn.size()), 2);
  auto read = (*port)->Read(in, absl::Seconds(1));
  ASSERT_TRUE(read.ok());
  EXPECT_EQ(*read, 2u);
  EXPECT_TRUE((*port)->Purge().ok());
}

TEST_F(Termios2SerialPortTest, MissingPortIsNotFound) {
  EXPECT_EQ(
      Termios2SerialPortOpener().Open("/dev/does-not-exist").status().code(),
      absl::StatusCode::kNotFound);
}

TEST_F(Termios2SerialPortTest, OnlyOneOpenerAtATime) {
  auto first = Termios2SerialPortOpener().Open(path_);
  ASSERT_TRUE(first.ok());
  EXPECT_FALSE(Termios2SerialPortOpener().Open(path_).ok());
}

}  // namespace
}  // namespace wsc_server::usb_dmx
