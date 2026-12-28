# Sources: FUNCTIONAL.org F-13, ARCHITECTURE.org, D-15, D-31;
# libwsc_server/signalling.cc, ws_server.cc, rtc_transports.cc
Feature: WebRTC transport
  The reference transport of WSC: data channels of a peer connection, set up
  with JSON messages on the same WebSocket. The server is always the answerer.

  Rule: Signalling

    @F-13 @unit
    Scenario: Offer and answer
      When the client sends the text
        """
        {"type": "offer", "offer": {"type": "offer", "sdp": "<SDP>"}}
        """
      Then the server answers with
        """
        {"type": "answer", "answer": {"type": "answer", "sdp": "<SDP>"}}
        """

    @F-13 @unit
    Scenario: ICE candidates go both ways
      When the client sends the text
        """
        {"type": "ice", "candidate": {"candidate": "<candidate>", "sdpMid": "0"}}
        """
      Then the server adds the candidate to the peer connection
      And the server sends its own candidates in the same form with "sdpMLineIndex" 0

    @F-13 @unit
    Scenario: Only host candidates
      Then the server uses no STUN or TURN server and offers only host candidates

    Scenario Outline: Signalling that is ignored: <what>
      When client A opens a WebSocket
      And client A sends the text <text>
      Then client A gets no answer
      And client A is still connected

      Examples:
        | what                             | text                                      |
        | no JSON                          | hello                                     |
        | no "type"                        | {"offer": {}}                             |
        | an unknown "type"                | {"type": "hello"}                         |
        | an "offer" without an SDP        | {"type": "offer", "offer": {}}            |
        | an "ice" with an empty candidate | {"type": "ice", "candidate": {"candidate": ""}} |
        | an "ice" without a candidate     | {"type": "ice"}                           |

    @unit
    Scenario: A candidate without sdpMid
      When the client sends an ICE candidate without "sdpMid"
      Then "0" is used

    @unit
    Scenario: A second offer
      Given the WebSocket has a live peer connection
      When the client sends another offer on it
      Then the offer is ignored

  Rule: Data channels

    @F-13 @D-31 @unit
    Scenario: The label decides whether a channel is WSC
      When the client opens the channel "WSC!DC:STREAM_CHANNELS"
      Then its binary messages are WSC packets
      When the client opens the channel "chat"
      Then the server closes that channel

    @D-31 @unit
    Scenario: The whole peer connection is one session
      Given a peer connection with a channel for each message type
      Then all of its channels belong to the same session
      And it counts as one source in the merges

    @D-31 @unit
    Scenario: Answers go on the channel of their type
      Given a peer connection with the channel "WSC!DC:STATE_ANSWER"
      When the server sends a STATE_ANSWER
      Then it goes on that channel

    @D-31 @unit
    Scenario: There is no channel for the type
      Given a peer connection without the channel "WSC!DC:STATE_ERROR"
      When the server sends a STATE_ERROR
      Then it goes on the channel that received a message last
      But it is dropped with a log entry when no channel received anything yet

    @unit
    Scenario: Text on a data channel
      When the client sends a message that is not binary on a data channel
      Then it is ignored

  Rule: Lifetime

    @D-31 @unit
    Scenario: The peer connection outlives its WebSocket
      Given a peer connection with an open WSC channel
      When the client closes the signalling WebSocket
      Then the session goes on over the peer connection

    @F-12 @unit
    Scenario: The timeout starts with the first channel
      Given a peer connection that takes 8 seconds to open its first WSC channel
      Then the 5 seconds of silence count from the moment that this channel opened
