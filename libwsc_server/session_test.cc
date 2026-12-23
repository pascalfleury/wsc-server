#include "libwsc_server/session.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/testing/packets.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/testing/fake_clock.h"
#include "libwsc_server/testing/fake_packet_handler.h"
#include "libwsc_server/testing/fake_reply_sink.h"
#include "libwsc_server/testing/heap_frame_source.h"

namespace wsc_server {
namespace {

class FakeTransport final : public SessionTransport {
 public:
  void Send(std::span<const uint8_t> packet) override {
    sent.emplace_back(packet.begin(), packet.end());
  }
  void Close() override { closed = true; }

  std::vector<std::vector<uint8_t>> sent;
  bool closed = false;
};

class SessionTest : public testing::Test {
 protected:
  // Hands `bytes` to the session in a Frame of its own, as the transports do.
  void Receive(std::span<const uint8_t> bytes,
               std::weak_ptr<ReplySink> reply = {}) {
    session_.OnFrame(frames_.AcquireCopy(bytes).value(), std::move(reply));
  }

  // The n-th packet the session sent, decoded.
  wsc::Packet Sent(size_t n) {
    EXPECT_LT(n, transport_.sent.size());
    return wsc::Decode(transport_.sent.at(n)).value();
  }

  FakeClock clock_;
  FakeTransport transport_;
  PacketHandlerLog handled_;
  HeapFrameSource frames_;
  Session session_{transport_, std::make_unique<FakePacketHandler>(handled_),
                   clock_};
};

TEST_F(SessionTest, AnswersKeepaliveWithSuccess) {
  Receive(Keepalive(7));
  ASSERT_EQ(transport_.sent.size(), 1u);
  const wsc::Packet reply = Sent(0);
  const auto& answer = std::get<wsc::StateAnswer>(reply.body);
  EXPECT_EQ(answer.query_id, 7u);
  EXPECT_EQ(answer.status, wsc::AnswerStatus::kSuccess);
  EXPECT_EQ(reply.header.id, 1u);  // the session's own sequence
}

TEST_F(SessionTest, HandsPacketsOverInTheirOwnFrames) {
  Receive(Channels(3, wsc::Protocol::kSacn));
  ASSERT_EQ(handled_.packets.size(), 1u);
  const ReceivedPacket& message = handled_.packets[0];
  EXPECT_EQ(message.packet.header.id, 3u);
  // The views point into the frame, not into the transport's buffer.
  const auto& channels = std::get<wsc::StreamChannels>(message.packet.body);
  const std::span<const uint8_t> frame = message.frame->bytes();
  EXPECT_GE(channels.values.data(), frame.data());
  EXPECT_LE(channels.values.data() + channels.values.size(),
            frame.data() + frame.size());
  EXPECT_TRUE(transport_.sent.empty());  // no ACK requested
}

TEST_F(SessionTest, PassesItsReplySinkWithEachMessage) {
  const auto sink = std::make_shared<FakeReplySink>();
  Receive(Channels(4, wsc::Protocol::kSacn), sink);
  ASSERT_EQ(handled_.packets.size(), 1u);
  EXPECT_EQ(handled_.packets[0].reply.lock(), sink);
}

TEST_F(SessionTest, AnswersAckOnlyOnceTheHandlerAcceptedThePacket) {
  Receive(Channels(9, wsc::Protocol::kSacn, wsc::flags::kAck));
  EXPECT_TRUE(transport_.sent.empty());  // handed over, result not in yet
  session_.OnResult(handled_.packets.at(0).packet.header, absl::OkStatus());
  ASSERT_EQ(transport_.sent.size(), 1u);
  const wsc::Packet reply = Sent(0);
  const auto& answer = std::get<wsc::StateAnswer>(reply.body);
  EXPECT_EQ(answer.query_id, 9u);
  EXPECT_EQ(answer.status, wsc::AnswerStatus::kSuccess);
}

TEST_F(SessionTest, AcceptedPacketsWithoutAckGetNoAnswer) {
  Receive(Channels(10, wsc::Protocol::kSacn));
  session_.OnResult(handled_.packets.at(0).packet.header, absl::OkStatus());
  EXPECT_TRUE(transport_.sent.empty());
}

TEST_F(SessionTest, RepliesStateErrorWhenTheHandlerRejectsThePacketLater) {
  for (const uint16_t ack : {uint16_t{0}, wsc::flags::kAck}) {
    transport_.sent.clear();
    handled_.packets.clear();
    Receive(Channels(12, wsc::Protocol::kSacn, ack));
    session_.OnResult(
        handled_.packets.at(0).packet.header,
        wsc::Error(wsc::ErrorCode::kValidationFailed, "priority 250"));
    ASSERT_EQ(transport_.sent.size(), 1u) << "ack " << ack;
    const wsc::Packet reply = Sent(0);
    EXPECT_EQ(reply.header.id, 12u);
    const auto& error = std::get<wsc::StateError>(reply.body);
    EXPECT_EQ(error.code, wsc::ErrorCode::kValidationFailed);
    EXPECT_EQ(error.message, "priority 250");
  }
}

TEST_F(SessionTest, CutsALongErrorMessageBetweenCharacters) {
  Receive(Channels(12, wsc::Protocol::kSacn));
  session_.OnResult(handled_.packets.at(0).packet.header,
                    wsc::Error(wsc::ErrorCode::kValidationFailed,
                               std::string(199, 'x') + "\u00e9 and more"));
  ASSERT_EQ(transport_.sent.size(), 1u);
  const wsc::Packet reply = Sent(0);
  EXPECT_EQ(std::get<wsc::StateError>(reply.body).message,
            std::string(199, 'x'));
}

TEST_F(SessionTest, IgnoresResultsAfterClosing) {
  Receive(Channels(13, wsc::Protocol::kSacn, wsc::flags::kAck));
  clock_.Advance(absl::Seconds(6));
  ASSERT_TRUE(session_.CloseIfTimedOut());
  session_.OnResult(handled_.packets.at(0).packet.header, absl::OkStatus());
  EXPECT_TRUE(transport_.sent.empty());
}

TEST_F(SessionTest, RepliesStateErrorWithTheOffendingId) {
  handled_.status = wsc::Error(wsc::ErrorCode::kNoRoute, "no adapter");
  Receive(Channels(11, wsc::Protocol::kArtNet, wsc::flags::kAck));
  ASSERT_EQ(transport_.sent.size(), 1u);  // STATE_ERROR only, no ACK answer
  const wsc::Packet reply = Sent(0);
  EXPECT_EQ(reply.header.id, 11u);
  EXPECT_EQ(std::get<wsc::StateError>(reply.body).code,
            wsc::ErrorCode::kNoRoute);
}

TEST_F(SessionTest, RepliesStateErrorForUndecodablePackets) {
  std::vector<uint8_t> bytes = Keepalive(21);
  bytes[4] = 2;  // major version 2
  Receive(bytes);
  ASSERT_EQ(transport_.sent.size(), 1u);
  const wsc::Packet reply = Sent(0);
  EXPECT_EQ(reply.header.id, 21u);
  EXPECT_EQ(std::get<wsc::StateError>(reply.body).code,
            wsc::ErrorCode::kProtocolVersion);
}

// A message with no room in the pool is answered like a rejected one, but
// an answer or an error is never answered (two servers would loop), and a
// state update without ACK is superseded by the next one.
TEST(SessionRefusedTest, AnswersEventsAndAcksOnly) {
  EXPECT_EQ(Session::RefusedId(Keepalive(3)), 3u);
  EXPECT_EQ(Session::RefusedId(Channels(5, wsc::Protocol::kSacn)),
            std::nullopt);
  EXPECT_EQ(
      Session::RefusedId(Channels(6, wsc::Protocol::kSacn, wsc::flags::kAck)),
      6u);
  EXPECT_EQ(Session::RefusedId(EncodeOrDie(
                {.header = {.flags = 0, .id = 4},
                 .transport = std::nullopt,
                 .body = wsc::StateError{.code = wsc::ErrorCode::kNoRoute,
                                         .message = "",
                                         .context = "{}"}})),
            std::nullopt);
  const std::array<uint8_t, 5> garbage = {'h', 'e', 'l', 'l', 'o'};
  EXPECT_EQ(Session::RefusedId(garbage), std::nullopt);
}

TEST_F(SessionTest, DropsGarbageSilently) {
  const std::array<uint8_t, 5> garbage = {'h', 'e', 'l', 'l', 'o'};
  Receive(garbage);
  EXPECT_TRUE(transport_.sent.empty());
}

TEST_F(SessionTest, ClosesAfterFiveSecondsOfSilence) {
  clock_.Advance(absl::Seconds(4));
  Receive(Keepalive(1));
  clock_.Advance(absl::Seconds(5));
  EXPECT_FALSE(session_.CloseIfTimedOut());
  clock_.Advance(absl::Milliseconds(1));
  EXPECT_TRUE(session_.CloseIfTimedOut());
  EXPECT_TRUE(transport_.closed);
  EXPECT_FALSE(session_.CloseIfTimedOut());  // only once
  Receive(Keepalive(2));                     // ignored after close
  EXPECT_EQ(transport_.sent.size(), 1u);
}

TEST_F(SessionTest, TimeoutEndsTheHandlerOnce) {
  clock_.Advance(absl::Seconds(6));
  ASSERT_TRUE(session_.CloseIfTimedOut());
  session_.End();
  EXPECT_EQ(handled_.destroyed, 1);
}

TEST_F(SessionTest, EndEndsTheHandlerAndIgnoresLaterPackets) {
  session_.End();
  session_.End();
  EXPECT_EQ(handled_.destroyed, 1);
  Receive(Channels(3, wsc::Protocol::kSacn));
  EXPECT_TRUE(handled_.packets.empty());
  EXPECT_FALSE(transport_.closed);  // the transport closed itself
}

TEST_F(SessionTest, ResetTimeoutCountsTheFiveSecondsFromNow) {
  clock_.Advance(absl::Seconds(8));  // e.g. a slow WebRTC handshake
  session_.ResetTimeout();
  clock_.Advance(absl::Seconds(5));
  EXPECT_FALSE(session_.CloseIfTimedOut());
  clock_.Advance(absl::Milliseconds(1));
  EXPECT_TRUE(session_.CloseIfTimedOut());
}

// An RDM_GET; with GW = 0 it is for nobody.
std::vector<uint8_t> RdmGet(uint32_t id, uint16_t flags) {
  return EncodeOrDie(
      {.header = {.flags =
                      static_cast<uint16_t>(wsc::flags::kTransport | flags),
                  .id = id},
       .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kRdm,
                                             .iface = wsc::Iface::kUdp,
                                             .addr_type = wsc::AddrType::kNone,
                                             .addr_data = {},
                                             .params = {}},
       .body = wsc::StateQuery{.type = wsc::QueryType::kRdmGet,
                               .target_id = "6574:00000001/0060",
                               .extra = {}}});
}

TEST_F(SessionTest, QueriesForDevicesGoToTheHandlerWhichAnswersThem) {
  Receive(RdmGet(5, wsc::flags::kGateway));
  ASSERT_EQ(handled_.packets.size(), 1u);
  EXPECT_TRUE(transport_.sent.empty());

  // Larger than the session's buffer for short replies.
  const std::vector<uint8_t> data(60000, 0xAB);
  session_.OnAnswer(handled_.packets[0].packet.header,
                    {.status = wsc::AnswerStatus::kPartial,
                     .format = wsc::AnswerFormat::kRaw,
                     .data = data});
  const wsc::Packet packet = Sent(0);
  const auto& answer = std::get<wsc::StateAnswer>(packet.body);
  EXPECT_EQ(answer.query_id, 5u);
  EXPECT_EQ(answer.status, wsc::AnswerStatus::kPartial);
  EXPECT_EQ(answer.format, wsc::AnswerFormat::kRaw);
  EXPECT_EQ(std::vector<uint8_t>(answer.data.begin(), answer.data.end()), data);

  Receive(RdmGet(6, 0));
  EXPECT_EQ(handled_.packets.size(), 1u);
  const wsc::Packet refused = Sent(1);
  EXPECT_EQ(std::get<wsc::StateAnswer>(refused.body).status,
            wsc::AnswerStatus::kNotSupported);

  session_.End();
  session_.OnAnswer({.flags = 0, .id = 5}, {});
  EXPECT_EQ(transport_.sent.size(), 2u);
}

TEST_F(SessionTest, SendsFeedbackOfAnySizeAsAnAnswerToNoQuery) {
  const std::string json = R"({"value":")" + std::string(5000, 'x') + R"("})";
  session_.SendFeedback(json);
  const wsc::Packet packet = Sent(0);
  EXPECT_NE(packet.header.id, 0u);
  const auto& answer = std::get<wsc::StateAnswer>(packet.body);
  EXPECT_EQ(answer.query_id, 0u);
  EXPECT_EQ(answer.status, wsc::AnswerStatus::kSuccess);
  EXPECT_EQ(answer.format, wsc::AnswerFormat::kJson);
  EXPECT_EQ(std::string(answer.data.begin(), answer.data.end()), json);
  session_.End();
  session_.SendFeedback(json);
  EXPECT_EQ(transport_.sent.size(), 1u);
}

}  // namespace
}  // namespace wsc_server
