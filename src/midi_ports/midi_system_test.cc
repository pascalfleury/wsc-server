#include "src/midi_ports/midi_system.h"

#include <memory>
#include <vector>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

// Lists the computer's ports but sends nothing: they may be real devices.
TEST(MidiSystemTest, ListsTheComputersPorts) {
  absl::StatusOr<std::unique_ptr<MidiSystem>> system = MakeMidiSystem();
  if (!system.ok()) GTEST_SKIP() << system.status();
  for (const MidiPortInfo& port : (*system)->Outputs()) {
    EXPECT_FALSE(port.name.empty());
  }
  EXPECT_FALSE(
      (*system)
          ->OpenOutput({.handle = ~0ULL, .name = "gone", .location = ""})
          .ok());
}

}  // namespace
}  // namespace wsc_server
