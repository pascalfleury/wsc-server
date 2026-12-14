#include "src/platform/service.h"

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

using ::testing::HasSubstr;

const ServiceSpec kSpec = {
    .executable = "/opt/wsc server/wsc-server",
    .args = {"--state_dir=/var/lib/wsc-server", "--name=50% \"$HOME\""}};

TEST(ServiceTest, SystemdUnitQuotesEachWord) {
  const std::string unit = SystemdUnit(kSpec);
  EXPECT_THAT(unit, HasSubstr("ExecStart=\"/opt/wsc server/wsc-server\" "
                              "\"--state_dir=/var/lib/wsc-server\" "
                              "\"--name=50%% \\\"$$HOME\\\"\"\n"));
  EXPECT_THAT(unit, HasSubstr("StateDirectory=wsc-server\n"));
  EXPECT_THAT(unit, HasSubstr("WantedBy=multi-user.target\n"));
}

TEST(ServiceTest, LaunchdPlistListsTheArguments) {
  const std::string plist = LaunchdPlist(
      {.executable = "/usr/local/bin/wsc-server", .args = {"--name=<A&B>"}});
  EXPECT_THAT(plist, HasSubstr("<string>/usr/local/bin/wsc-server</string>\n"
                               "    <string>--name=&lt;A&amp;B&gt;</string>\n"
                               "  </array>"));
  EXPECT_THAT(plist, HasSubstr("<key>Label</key>\n  <string>wsc-server"));
}

TEST(ServiceTest, WindowsCommandLineQuotesAsArgvReadsIt) {
  EXPECT_EQ(WindowsCommandLine(
                {.executable = "C:\\Program Files\\wsc\\wsc-server.exe",
                 .args = {"--port=4515", "--name=a \"b\"",
                          "--state_dir=C:\\Data dir\\"}}),
            "\"C:\\Program Files\\wsc\\wsc-server.exe\" --port=4515 "
            "\"--name=a \\\"b\\\"\" \"--state_dir=C:\\Data dir\\\\\"");
}

}  // namespace
}  // namespace wsc_server
