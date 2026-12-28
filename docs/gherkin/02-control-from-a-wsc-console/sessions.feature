# Sources: FUNCTIONAL.org F-11..F-19, ARCHITECTURE.org, CODEC.org, D-15, D-31;
# libwsc_server/session.cc, session_host.cc, ws_server.cc, rtc_transports.cc
Feature: WSC sessions
  A client talks to the server in a session: over a plain WebSocket or over a
  WebRTC peer connection. Both behave the same once they are open.

  Rule: A WebSocket becomes a session with its first binary message

    @F-13 @D-15
    Scenario: One packet per message
      Each binary message in either direction holds one WSC packet.

      When client A sends STATE_QUERY(KEEPALIVE)
      Then client A gets STATE_ANSWER(SUCCESS)

    @F-13
    Scenario: Text is signalling, not WSC
      It does not begin a session, so that the WebSocket is closed as one that
      does nothing.

      Given the setting "/limits/idle_timeout" is 2
      When client A opens a WebSocket
      And client A sends the text {"type": "hello"}
      Then client A gets no answer
      And the server closes the connection of client A 1.5 to 4 seconds later

    @F-13 @D-46
    Scenario Outline: The path "<path>" is served
      When client A opens a WebSocket with the path "<path>"
      And client A sends STATE_QUERY(KEEPALIVE)
      Then client A gets STATE_ANSWER(SUCCESS)

      Examples:
        | path               |
        | /ws                |
        | /ws?via=a          |
        | /ws?via=a,b        |
        | /ws?via=a,b&peer=1 |

    @F-13 @D-46
    Scenario Outline: The path "<path>" is not served
      Then no WSC client can connect with the path "<path>"

      Examples:
        | path         |
        | /            |
        | /other       |
        | /ws?via=a,,b |
        | /ws?other=1  |

  Rule: The client keeps the session alive

    @F-12
    Scenario: A keepalive is answered by the server itself
      When client A sends STATE_QUERY(KEEPALIVE) with ID = 7
      Then client A gets STATE_ANSWER(SUCCESS) for the query 7

    @F-12
    Scenario: A silent client is dropped
      The server looks once a second for clients that sent nothing for more than
      5 seconds.

      Given client A sends STATE_QUERY(KEEPALIVE)
      When client A falls silent
      Then the server closes the connection of client A 3.9 to 6.2 seconds later

    @F-12
    Scenario: Any packet counts as a sign of life
      When client A sends only STREAM_CHANNELS(universe 5, level 100) for SACN over UDP with MC = 1, once a second for 8 seconds
      Then client A is still connected

    @F-28 @F-45
    Scenario: What ends with a session
      Its source leaves every merge at once.

      Given the setting "/outputs/sacn/loss_action" is "release"
      And client A sends sACN universe 5 by multicast with level 100
      And client A sends sACN universe 6 to 10.0.0.9:5568 with level 100
      When client A disconnects
      Then sACN universe 5 by multicast ends with Stream_Terminated
      And sACN universe 6 to 10.0.0.9:5568 ends with Stream_Terminated

    @F-28 @F-45 @unit
    Scenario: RDM requests of a session that ends
      Given a session has RDM requests under way
      When the session closes or times out
      Then its RDM requests are dropped

  Rule: Answers and acknowledgements

    @F-16
    Scenario: An ACK comes after the packet was forwarded
      When client A sends STREAM_CHANNELS(universe 5, level 100) for SACN over UDP with MC = 1, ACK = 1 and ID = 12
      Then client A gets STATE_ANSWER(SUCCESS) for the query 12

    @F-16
    Scenario: An ACK request that fails gets an error instead
      When client A sends STREAM_CHANNELS(universe 5, level 100) for KINET over UDP with ACK = 1 and ID = 12
      Then client A gets STATE_ERROR(NO_ROUTE) with the id 12
      And client A gets no answer

    @F-16
    Scenario: Success without ACK is silent
      When client A sends STREAM_CHANNELS(universe 5, level 100) for SACN over UDP with MC = 1
      Then sACN universe 5 by multicast gets level 100
      And client A gets no answer

    @F-15
    Scenario: Errors are reported without ACK too
      When client A sends STREAM_CHANNELS(universe 5, level 100) for KINET over UDP with ID = 12
      Then client A gets STATE_ERROR(NO_ROUTE) with the id 12

    @F-15
    Scenario: An error without a usable id
      The STATE_ERROR has the server's own next packet id.

      When client A sends STATE_QUERY(KEEPALIVE) with ID = 40
      Then client A gets STATE_ANSWER(SUCCESS) for the query 40
      When client A sends STATE_QUERY(KEEPALIVE) with ID = 0
      Then client A gets STATE_ERROR(MALFORMED_PACKET) with the id 2

    @F-15 @unit
    Scenario: The message of a STATE_ERROR
      Then it has at most 200 bytes and is never cut inside a character

    @F-15 @F-50
    Scenario: A failure without a WSC code
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over UDP
      Then client A gets STATE_ERROR(VALIDATION_FAILED) with the text "OSC needs an IPv4 address"

    @F-42
    Scenario Outline: Queries that nobody handles: <query>
      When client A sends <query>
      Then client A gets STATE_ANSWER(NOT_SUPPORTED)

      Examples:
        | query                                              |
        | STATE_QUERY(0x55)                                  |
        | STATE_QUERY(DISCOVER)                              |
        | STATE_QUERY(DISCOVER) for SACN over UDP with GW = 0 |
        | STATE_QUERY(RDM_GET)                               |
        | STATE_QUERY(RDM_SET)                               |

    Scenario Outline: The server does not react to <answer>
      When client A sends <answer>
      Then client A gets no answer

      Examples:
        | answer       |
        | STATE_ANSWER |
        | STATE_ERROR  |

    @F-12
    Scenario: The server's packet ids
      When client A sends 3 times STATE_QUERY(KEEPALIVE)
      Then the packets that client A got have the ids 1, 2, 3

    @F-12 @unit
    Scenario: The last packet id
      Then 1 follows after 4294967295

  Rule: A slow or greedy client cannot hurt the server

    @unit
    Scenario: The send buffer is full
      Given a client that does not read
      When more bytes wait for it than the send buffer may hold
      Then further packets to it are dropped
      And the log says so at most once every 5 seconds

    @F-44 @unit
    Scenario: Feedback waits instead of being dropped by the transport
      Given a client for which 16 KiB or more wait to be sent
      Then the session is not ready for feedback
      And feedback for it waits in the server

    @F-15 @D-26 @unit
    Scenario Outline: No memory for a packet
      Given the frame pool has reached its limit
      When the client sends <packet>
      Then <reaction>

      Examples:
        | packet                                 | reaction                                       |
        | STREAM_CHANNELS without ACK            | it is dropped without an answer                |
        | STREAM_TIMECODE without ACK            | it is dropped without an answer                |
        | CONTROL_PARAM without ACK              | it is dropped without an answer                |
        | CONTROL_CUE                            | the server answers STATE_ERROR(CONFIG_ERROR)   |
        | TUNNEL_RAW                             | the server answers STATE_ERROR(CONFIG_ERROR)   |
        | STREAM_CHANNELS with ACK               | the server answers STATE_ERROR(CONFIG_ERROR)   |
        | STATE_ANSWER or STATE_ERROR            | it is dropped without an answer                |

    @D-48
    Scenario: The number of connections is limited
      Given the setting "/limits/connections" is 10
      And 10 more WSC clients are connected
      Then no other WSC client can connect

    @D-48 @unit
    Scenario: Peer connections count too
      Given "/limits/connections" WebSockets and peer connections are open
      Then one more WebRTC offer is ignored

    @D-48
    Scenario: A WebSocket that does nothing is closed
      It has neither a session nor a peer connection.

      Given the setting "/limits/idle_timeout" is 2
      When client A opens a WebSocket
      Then the server closes the connection of client A 1.9 to 4 seconds later

    @D-48 @unit
    Scenario: A peer connection that does nothing is closed
      Given a peer connection has no WSC channel for "/limits/idle_timeout"
      Then the server closes it

    Scenario: The port is in use
      Given another program has TCP port 4515 of the server's computer
      Then the server program ends at once with an error that says "cannot listen for WebSockets on"
