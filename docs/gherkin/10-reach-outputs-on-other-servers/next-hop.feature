# Sources: ARCHITECTURE.org, ADAPTERS.org "Next hop and peer links",
# CONFIG.org, D-46; src/outputs/wsc/wsc_link.cc, src/routing/router.cc,
# src/app/app.cc
Feature: A next hop for what this server cannot output
  Servers can be chained. What a server has no output for goes on to another
  server, over normal WSC sessions.

  Background:
    Given server A with "/outputs/wsc/next" set to "ws://b:4515"

  Rule: What goes to the next hop

    @D-46
    Scenario Outline: Here or on
      When a client sends a packet for <target> to server A
      Then it goes <where>

      Examples:
        | target                                                    | where           |
        | sACN by multicast                                         | out at server A |
        | sACN to an address in a network of server A               | out at server A |
        | sACN to an address outside of the networks of server A    | to server B     |
        | Art-Net while "/outputs/artnet/enabled" is false on A     | to server B     |
        | a USB DMX universe that no interface of A plays           | to server B     |
        | a MIDI port number that is not configured on A            | to server B     |
        | a protocol without an output, such as MQTT                | to server B     |

    @D-46
    Scenario: No next hop
      Given server A has no next hop and no peers
      When a client sends sACN to an address outside of its networks
      Then server A sends it itself, by the routes of the operating system

    @D-46
    Scenario: Queries go on too
      When a client asks server A with DISCOVER for something that only server B has
      Then the client gets the answer of server B

  Rule: Sources stay apart

    @D-46 @F-26
    Scenario: One session for each source
      Given two clients of server A whose packets go to server B
      Then server A has two sessions with server B
      And server B merges them as two sources with their priorities

    @D-46 @F-28
    Scenario: A client leaves
      When a client of server A disconnects
      Then its session with server B closes, and server B applies its rules for lost sources

  Rule: Replies come back

    @D-46 @F-16
    Scenario Outline: Reply of the next hop
      Given a packet with the id 77 that went to server B
      When server B sends <reply>
      Then the client gets <result> for the id 77

      Examples:
        | reply                       | result                              |
        | the acknowledgement         | the acknowledgement                 |
        | an answer to a query        | the same status, format and data    |
        | a STATE_ERROR               | the same code and message           |

    @D-46 @F-15
    Scenario Outline: Server B cannot be used
      Given <situation>
      When a client sends a packet for server B
      Then with ACK, or as a query, it gets STATE_ERROR(NO_ROUTE)
      And without, it is dropped without an answer

      Examples:
        | situation                                                                       |
        | server B is not connected                                                       |
        | server B reads too slowly                                                       |
        | server B is silent for more than "/limits/next_hop_silence_s"                   |
        | 256 packets wait already for the connection to open                             |

    @D-46
    Scenario: No reply in time
      When server B does not reply to an ACK or a query within 5 seconds
      Then the client gets STATE_ERROR(NO_ROUTE) with "no reply from the next hop"

    @D-46 @F-41
    Scenario: Feedback of the next hop
      When server B sends feedback to server A
      Then server A does not pass it on to its clients

  Rule: The connection

    @D-46
    Scenario: It opens with the first packet
      When a source has a packet for server B
      Then server A connects to "ws://b:4515/ws?via=<ID of A>" and sends what waits once it is open

    @D-46
    Scenario: Keepalive
      Then server A sends STATE_QUERY(KEEPALIVE) on a session that sent nothing for 1 second

    @D-46
    Scenario: Server B was away
      When a session with server B closed
      Then the next packet opens it again, after 1 second at the earliest
      And after each failure the pause doubles, up to 30 seconds

    @F-83
    Scenario: Counters
      Then "/info/metrics" counts under outputs/wsc what was sent, replied and dropped

  Rule: No packet goes in circles

    @D-46
    Scenario: Two servers that are each other's next hop
      Given server B has server A as its next hop
      When a client sends server A a packet that neither can output
      Then the packet comes back to server A once
      And is refused with STATE_ERROR(NO_ROUTE) and "loop"

    @D-46
    Scenario: A long chain
      When a packet has passed more than 16 servers
      Then it is refused with STATE_ERROR(NO_ROUTE) and "loop"

  Rule: Settings

    @D-46 @F-71
    Scenario Outline: Address of the next hop
      When a client saves the next hop "<next>"
      Then the change is <result>

      Examples:
        | next                | result                              |
        |                     | accepted: no next hop               |
        | ws://b:4515         | accepted                            |
        | ws://10.0.0.2:4515  | accepted                            |
        | http://b:4515       | refused                             |
        | ws://b              | refused with the code bad_address   |

    Scenario: Many sACN input routes
      Given server A has at least as many sACN input routes as its "/limits/connections"
      Then the log warns that the next hop may refuse some of them
