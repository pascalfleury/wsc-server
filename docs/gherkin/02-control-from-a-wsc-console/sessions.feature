# Sources: FUNCTIONAL.org F-11..F-19, ARCHITECTURE.org, CODEC.org, D-15, D-31;
# libwsc_server/session.cc, session_host.cc, ws_server.cc, rtc_transports.cc
Feature: WSC sessions
  A client talks to the server in a session: over a plain WebSocket or over a
  WebRTC peer connection. Both behave the same once they are open.

  Background:
    Given a running server whose WebSocket port is 4515

  Rule: A WebSocket becomes a session with its first binary message

    @F-13 @D-15
    Scenario: One packet per message
      Given a WebSocket to "ws://host:4515/ws"
      When the client sends a WSC packet as a binary message
      Then a session starts
      And each binary message in either direction holds one WSC packet

    @F-13
    Scenario: Text is signalling, not WSC
      Given a WebSocket to "ws://host:4515/ws"
      When the client sends a text message
      Then it is read as WebRTC signalling
      And no session starts on the WebSocket

    @F-13 @D-46
    Scenario Outline: Only known paths are served
      When a client opens a WebSocket with the path "<path>"
      Then the connection is <result>

      Examples:
        | path                 | result   |
        | /ws                  | accepted |
        | /ws?via=a            | accepted |
        | /ws?via=a,b          | accepted |
        | /ws?via=a,b&peer=1   | accepted |
        | /                    | closed   |
        | /other               | closed   |
        | /ws?via=a,,b         | closed   |
        | /ws?other=1          | closed   |

  Rule: The client keeps the session alive

    @F-12
    Scenario: A keepalive is answered by the server itself
      Given a session
      When the client sends STATE_QUERY(KEEPALIVE) with the id 7
      Then the server answers STATE_ANSWER with the query id 7 and the status SUCCESS

    @F-12
    Scenario: A silent client is dropped
      Given a session
      When nothing arrives from the client for more than 5 seconds
      Then the server closes the session
      # It looks once a second.
      And that happens at most 1 second late

    @F-12
    Scenario: Any packet counts as a sign of life
      Given a session
      When the client sends only STREAM_CHANNELS packets, one each second
      Then the session stays open

    @F-28 @F-45
    Scenario: What ends with a session
      Given a session that feeds outputs and has RDM requests under way
      When the session closes or times out
      Then its source leaves every merge at once
      And its RDM requests are dropped
      And no feedback is sent to it any more

  Rule: Answers and acknowledgements

    @F-16
    Scenario: An ACK comes after the packet was forwarded
      Given a session
      When the client sends a packet with ACK = 1 and the id 12
      Then the server sends STATE_ANSWER with the query id 12 and the status SUCCESS once the output has taken the packet

    @F-16
    Scenario: An ACK request that fails gets an error instead
      When the client sends a packet with ACK = 1 that no output can take
      Then the server sends STATE_ERROR with the id of that packet
      And no STATE_ANSWER

    @F-16
    Scenario: Success without ACK is silent
      When the client sends a packet with ACK = 0 that is forwarded
      Then the server sends nothing

    @F-15
    Scenario: Errors are reported without ACK too
      When the client sends a packet with ACK = 0 that is refused
      Then the server sends STATE_ERROR with the id of that packet

    @F-15
    Scenario: An error without a usable id
      When the client sends a WSC packet whose id is 0 or cannot be read
      Then the STATE_ERROR has the server's own next packet id

    @F-15
    Scenario: Contents of a STATE_ERROR
      When the server sends a STATE_ERROR
      Then it has the error code, a message in English and the context "{}"
      And the message has at most 200 bytes and is never cut inside a character

    @F-15
    Scenario: A failure without a WSC code
      When a packet is refused for a reason that has no WSC error code
      Then the STATE_ERROR has the code VALIDATION_FAILED

    @F-42
    Scenario Outline: Queries that nobody handles
      When the client sends <query>
      Then the server answers STATE_ANSWER with the status NOT_SUPPORTED

      Examples:
        | query                                                  |
        | a STATE_QUERY of an unknown query type                 |
        | STATE_QUERY(DISCOVER) with GW = 0                      |
        | STATE_QUERY(RDM_GET) with GW = 0                       |
        | STATE_QUERY(RDM_SET) with GW = 0                       |

    Scenario: The server does not react to answers
      When the client sends STATE_ANSWER or STATE_ERROR
      Then the server sends nothing back

    @F-12
    Scenario: The server's packet ids
      Then the packets of a session have the ids 1, 2, 3 and so on
      And 1 follows after 4294967295

  Rule: A slow or greedy client cannot hurt the server

    Scenario: The send buffer is full
      Given a client that does not read
      When more bytes wait for it than the send buffer may hold
      Then further packets to it are dropped
      And the log says so at most once every 5 seconds

    @F-44
    Scenario: Feedback waits instead of being dropped by the transport
      Given a client for which 16 KiB or more wait to be sent
      Then the session is not ready for feedback
      And feedback for it waits in the server

    @F-15 @D-26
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
      Given "/limits/connections" is 256
      When 256 WebSockets and peer connections are open
      Then one more WebSocket is closed
      And one more WebRTC offer is ignored

    @D-48
    Scenario Outline: Connections that do nothing are closed
      Given "/limits/idle_s" is 10
      When <connection> for 10 seconds
      Then the server closes it

      Examples:
        | connection                                                        |
        | a WebSocket has neither a session nor a peer connection           |
        | a peer connection has no WSC channel                              |

    Scenario: The port is in use
      Given another program listens on the WebSocket port
      When the server tries to listen there
      Then that fails with "cannot listen for WebSockets on" and the address
