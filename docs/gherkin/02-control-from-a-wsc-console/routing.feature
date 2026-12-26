# Sources: FUNCTIONAL.org F-14..F-17, ADAPTERS.org, D-03, D-46;
# src/routing/router.cc, routed_session.h, fan_in.h, message.h
Feature: Routing of packets to outputs
  The Transport Descriptor of each packet decides alone where it goes. The
  router keeps no state between packets.

  Rule: The output is found by protocol and interface

    @F-14 @F-50
    Scenario Outline: Outputs of this server
      When a client sends a packet with GW = 1, the protocol <protocol> and the interface <iface>
      Then the output "<output>" takes it

      Examples:
        | protocol | iface  | output |
        | SACN     | UDP    | sacn   |
        | ARTNET   | UDP    | artnet |
        | DMX512   | USB    | dmx512 |
        | DMX512   | SERIAL | dmx512 |
        | OSC      | UDP    | osc    |
        | MIDI     | USB    | midi   |
        | MIDI     | SERIAL | midi   |
        | MSC      | USB    | midi   |
        | MSC      | SERIAL | midi   |
        | MTC      | USB    | midi   |
        | MTC      | SERIAL | midi   |
        | RDM      | UDP    | rdm    |
        | RDM      | TCP    | rdm    |
        | RDM      | USB    | rdm    |
        | RDM      | SERIAL | rdm    |

    @F-14 @F-51
    Scenario Outline: Protocols without an output here
      Given no next hop is configured
      When a client sends a valid packet with GW = 1 for the protocol <protocol>
      Then the server answers STATE_ERROR(NO_ROUTE) with "no output adapter for"

      Examples:
        | protocol  |
        | KINET     |
        | MIDI2     |
        | MMC       |
        | NDI       |
        | VISCA     |
        | MODBUS    |
        | CANOPEN   |
        | ETHERCAT  |
        | PROFINET  |
        | GPIGPO    |
        | TALLY     |
        | HTTP      |
        | WEBSOCKET |
        | MQTT      |
        | RAW       |

    @F-14 @F-51
    Scenario Outline: Interfaces of a known protocol without an output here
      Given no next hop is configured
      When a client sends a valid packet for the protocol <protocol> on <iface>
      Then the server answers STATE_ERROR(NO_ROUTE)

      Examples:
        | protocol | iface     |
        | OSC      | TCP       |
        | OSC      | WEBSOCKET |
        | MIDI     | UDP       |
        | MSC      | UDP       |
        | MTC      | UDP       |

    @F-14
    Scenario: A packet that shall not be forwarded
      When a client sends STREAM_CHANNELS with GW = 0
      Then the server answers STATE_ERROR(NO_ROUTE) with "packet does not request gateway forwarding (GW = 0)"

    @F-14
    Scenario: The packet is validated first
      When a client sends a packet that breaks a compatibility matrix and has no output
      Then the server answers with the error of the matrix, not NO_ROUTE

    Scenario: An output that is switched off
      Given "/outputs/artnet/enabled" is false and no other server is linked
      When a client sends a packet for ARTNET over UDP
      Then the server answers STATE_ERROR(CONFIG_ERROR) with "is disabled"

    Scenario: An output that takes no queries
      When a client sends STATE_QUERY(DISCOVER) for an output that has no device table
      Then the server answers STATE_ANSWER with the status NOT_SUPPORTED

  Rule: Sources

    @F-26
    Scenario: Each session is a source of its own
      Given two sessions from the same client
      Then the outputs merge them as two sources

    @F-28
    Scenario: A source goes everywhere at once
      Given a session whose packets went to several outputs
      When the session ends
      Then every output, the next hop and every peer drop its source

  Rule: Several receivers of one packet

    @N-02
    Scenario: A packet is never copied for its receivers
      When a packet goes to several outputs
      Then they all share the same bytes

    @D-46
    Scenario Outline: Several receivers give one reply
      Given a packet with ACK = 1 that goes to two receivers
      When <first> and then <second>
      Then the client gets <reply>

      Examples:
        | first                     | second                    | reply                                   |
        | the first one succeeds    | the other one succeeds    | one SUCCESS, after the second           |
        | the first one fails       | the other one succeeds    | the error at once, and nothing later    |
        | the first one succeeds    | the other one fails       | the error                               |

    @D-46
    Scenario: The first answer to a query counts
      Given a query that goes to two receivers
      When both answer
      Then the client gets the answer that came first

  Rule: MC asks for multicast

    @F-17
    Scenario Outline: What MC means for each output
      When a client sends a packet with MC = 1 for <protocol>
      Then <effect>

      Examples:
        | protocol       | effect                                                                   |
        | SACN           | it goes to the multicast group of its universe                           |
        | ARTNET         | it goes to the broadcast addresses, or in strict mode to the subscribers |
        | OSC            | it goes to the IPv4 address of the descriptor, and the log warns         |
        | MIDI, MSC, MTC | it goes to the port of the descriptor, and the log warns                 |
        | DMX512         | it goes to the USB ports of its universe, and the log warns              |
        | RDM            | it is answered as without MC, and the log warns                          |

    @F-17
    Scenario: The warning does not fill the log
      When a client sets MC = 1 on every packet for one of MIDI, DMX512, RDM or OSC
      Then the log warns at most once every 5 seconds for that output
