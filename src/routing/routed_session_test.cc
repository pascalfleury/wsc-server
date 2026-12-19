#include "src/routing/routed_session.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/testing/packets.h"
#include "libwsc/types.h"
#include "libwsc_server/testing/fake_reply_sink.h"
#include "src/routing/router.h"
#include "testing/fake_output_adapter.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

class RoutedSessionTest : public testing::Test {
 protected:
  RoutedSessionTest() { EXPECT_TRUE(router_.Register(sacn_).ok()); }

  // A received packet for `protocol`; its views point into bytes_.
  ReceivedPacket Received(wsc::Protocol protocol,
                          std::weak_ptr<ReplySink> reply = {}) {
    bytes_ = Channels(1, protocol);
    return {.frame = nullptr,
            .packet = wsc::Decode(bytes_).value(),
            .reply = std::move(reply)};
  }

  std::vector<uint8_t> bytes_;
  FakeOutputAdapter sacn_{wsc::Protocol::kSacn, {wsc::Iface::kUdp}};
  Router router_;
};

TEST_F(RoutedSessionTest, RoutesPacketsUnderItsOwnSource) {
  RoutedSession first(router_);
  RoutedSession second(router_);
  EXPECT_NE(first.source(), SourceId::kNone);
  EXPECT_NE(first.source(), second.source());

  const auto sink = std::make_shared<FakeReplySink>();
  ASSERT_TRUE(first.OnPacket(Received(wsc::Protocol::kSacn, sink)).ok());
  ASSERT_EQ(sacn_.submitted.size(), 1u);
  EXPECT_EQ(sacn_.submitted[0].source, first.source());
  EXPECT_EQ(sacn_.submitted[0].reply.lock(), sink);
}

TEST_F(RoutedSessionTest, GivesItsMessagesTheServersInVia) {
  RoutedSession session(router_, {.peer = "", .via = {"a", "b"}}, "self");
  ASSERT_TRUE(session.OnPacket(Received(wsc::Protocol::kSacn)).ok());
  ASSERT_EQ(sacn_.submitted.size(), 1u);
  ASSERT_NE(sacn_.submitted[0].via, nullptr);
  EXPECT_THAT(*sacn_.submitted[0].via, ElementsAre("a", "b"));
}

TEST_F(RoutedSessionTest, MarksTheMessagesOfAPeer) {
  RoutedSession session(router_, {.peer = "", .via = {"a"}, .from_peer = true},
                        "self");
  ASSERT_TRUE(session.OnPacket(Received(wsc::Protocol::kSacn)).ok());
  ASSERT_EQ(sacn_.submitted.size(), 1u);
  EXPECT_TRUE(sacn_.submitted[0].from_peer);
}

TEST_F(RoutedSessionTest, RefusesPacketsThatComeBackInALoop) {
  RoutedSession session(router_, {.peer = "", .via = {"a", "self"}}, "self");
  const absl::Status status = session.OnPacket(Received(wsc::Protocol::kSacn));
  EXPECT_EQ(wsc::GetErrorCode(status), wsc::ErrorCode::kNoRoute);
  EXPECT_THAT(status.message(), testing::HasSubstr("loop"));
  EXPECT_TRUE(sacn_.submitted.empty());
}

TEST_F(RoutedSessionTest, RefusesPacketsThatPassedThroughTooManyServers) {
  RoutedSession session(
      router_, {.peer = "", .via = std::vector<std::string>(17, "a")}, "self");
  EXPECT_EQ(wsc::GetErrorCode(session.OnPacket(Received(wsc::Protocol::kSacn))),
            wsc::ErrorCode::kNoRoute);
  EXPECT_TRUE(sacn_.submitted.empty());
}

TEST_F(RoutedSessionTest, ReturnsTheRoutersError) {
  RoutedSession session(router_);
  const absl::Status status =
      session.OnPacket(Received(wsc::Protocol::kArtNet));
  EXPECT_EQ(wsc::GetErrorCode(status), wsc::ErrorCode::kNoRoute);
}

TEST_F(RoutedSessionTest, TheEndOfTheSessionRemovesItsSourceOnce) {
  std::optional<RoutedSession> session(router_);
  const SourceId source = session->source();
  EXPECT_TRUE(sacn_.removed.empty());
  session.reset();
  EXPECT_THAT(sacn_.removed, ElementsAre(source));
}

}  // namespace
}  // namespace wsc_server
