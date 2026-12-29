# Sources: FUNCTIONAL.org F-14..F-17, ADAPTERS.org, D-03, D-46;
# src/routing/router.cc, routed_session.h, fan_in.h, message.h
Feature: Routing of packets to outputs
  The Transport Descriptor of each packet decides alone where it goes. The
  router keeps no state between packets.

  Rule: The output is found by protocol and interface

    @F-14 @F-50
    Scenario Outline: <protocol> over <iface> goes to the output "<output>"
      An output that is switched on answers with the list of its devices.

      Given the setting "/outputs/rdm/enabled" is true
      When client A sends STATE_QUERY(DISCOVER) for <protocol> over <iface>
      Then client A gets STATE_ANSWER(SUCCESS)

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
    Scenario Outline: No output here for <protocol> over <iface>
      Without a next hop such a packet goes nowhere.

      When client A sends <packet> for <protocol> over <iface>
      Then client A gets STATE_ERROR(NO_ROUTE) with the text "no output adapter for"

      Examples:
        | protocol  | iface     | packet                |
        | KINET     | UDP       | STREAM_CHANNELS       |
        | MIDI2     | USB       | CONTROL_PARAM         |
        | MMC       | USB       | STATE_QUERY(DISCOVER) |
        | NDI       | UDP       | STATE_QUERY(DISCOVER) |
        | VISCA     | SERIAL    | STATE_QUERY(DISCOVER) |
        | MODBUS    | TCP       | STREAM_CHANNELS       |
        | CANOPEN   | USB       | CONTROL_PARAM         |
        | ETHERCAT  | UDP       | CONTROL_PARAM         |
        | PROFINET  | UDP       | CONTROL_PARAM         |
        | GPIGPO    | USB       | CONTROL_CUE           |
        | TALLY     | TCP       | STATE_QUERY(DISCOVER) |
        | HTTP      | HTTP      | CONTROL_CUE           |
        | WEBSOCKET | WEBSOCKET | CONTROL_CUE           |
        | MQTT      | TCP       | STATE_QUERY(DISCOVER) |
        | RAW       | UDP       | TUNNEL_RAW            |
        | OSC       | TCP       | CONTROL_CUE           |
        | OSC       | WEBSOCKET | CONTROL_CUE           |
        | MIDI      | UDP       | CONTROL_CUE           |
        | MSC       | UDP       | CONTROL_CUE           |
        | MTC       | UDP       | STREAM_TIMECODE       |

    @F-14
    Scenario: A packet that shall not be forwarded
      When client A sends STREAM_CHANNELS(universe 5, level 100) for SACN over UDP with GW = 0
      Then client A gets STATE_ERROR(NO_ROUTE) with the text "packet does not request gateway forwarding (GW = 0)"

    @F-14
    Scenario: The packet is validated first
      When client A sends STREAM_CHANNELS(universe 5, level 100) for NDI over UDP
      Then client A gets STATE_ERROR(INCOMPATIBLE_PROTOCOL)

    Scenario Outline: An output that is switched off: <output>
      Given the setting "/outputs/<output>/enabled" is false
      When client A sends STREAM_CHANNELS(universe 5, level 100) for <protocol> over UDP with MC = 1
      Then client A gets STATE_ERROR(CONFIG_ERROR) with the text "is disabled"

      Examples:
        | output | protocol |
        | artnet | ARTNET   |
        | sacn   | SACN     |

    @unit
    Scenario: An output that takes no queries
      When a client sends STATE_QUERY(DISCOVER) for an output that has no device table
      Then the server answers STATE_ANSWER with the status NOT_SUPPORTED

  Rule: Sources

    @F-26
    Scenario: Each session is a source of its own
      Both come from the same computer, and the outputs merge them as two.

      When client A sends sACN universe 5 by multicast with level 100 in the channels 1 to 10
      And client B sends sACN universe 5 by multicast with level 200 in the channels 5 to 6
      Then sACN universe 5 by multicast gets level 200 in the channels 5 to 6
      When client B disconnects
      Then sACN universe 5 by multicast gets level 100 in the channels 1 to 10

    @F-28
    Scenario: A source goes everywhere at once
      Given the setting "/outputs/sacn/loss_action" is "release"
      And the setting "/outputs/artnet/loss_action" is "release"
      And client A sends sACN universe 5 by multicast with level 100
      And client A sends Art-Net Port-Address 6 by broadcast with level 100
      When client A disconnects
      Then sACN universe 5 by multicast ends with Stream_Terminated
      And nothing more is sent to Art-Net Port-Address 6 by broadcast

  Rule: Several receivers of one packet

    @N-02 @unit
    Scenario: A packet is never copied for its receivers
      When a packet goes to several outputs
      Then they all share the same bytes

    @D-46 @unit
    Scenario Outline: Several receivers give one reply
      Given a packet with ACK = 1 that goes to two receivers
      When <first> and then <second>
      Then the client gets <reply>

      Examples:
        | first                     | second                    | reply                                   |
        | the first one succeeds    | the other one succeeds    | one SUCCESS, after the second           |
        | the first one fails       | the other one succeeds    | the error at once, and nothing later    |
        | the first one succeeds    | the other one fails       | the error                               |

    @D-46 @unit
    Scenario: The first answer to a query counts
      Given a query that goes to two receivers
      When both answer
      Then the client gets the answer that came first

  Rule: MC asks for multicast

    @F-17
    Scenario: MC for sACN is the multicast group of the universe
      When client A sends STREAM_CHANNELS(universe 5, level 100) for SACN over UDP at 10.0.0.9:5568 with MC = 1
      Then sACN universe 5 by multicast gets level 100
      And nothing is sent to sACN universe 5 to 10.0.0.9:5568

    @F-17
    Scenario: MC for Art-Net is the broadcast address
      In strict mode it is the nodes that subscribed instead.

      When client A sends STREAM_CHANNELS(universe 5, level 100) for ARTNET over UDP at 10.0.0.9:6454 with MC = 1
      Then Art-Net Port-Address 5 by broadcast gets level 100
      And nothing is sent to Art-Net Port-Address 5 to 10.0.0.9:6454

    @F-17
    Scenario: OSC has no multicast
      The message goes to the address of the descriptor. The warning does not
      fill the log.

      When client A sends 20 times CONTROL_CUE(lighting.cue.42 START) for OSC over UDP at 10.0.0.9:8000 with MC = 1
      Then 10.0.0.9:8000 gets the OSC message /lighting/cue/42/START
      And the log says "OSC has no multicast" 1 times

    @F-17 @unit
    Scenario Outline: MC for the other outputs
      When a client sends a packet with MC = 1 for <protocol>
      Then <effect>, and the log warns at most once every 5 seconds

      Examples:
        | protocol       | effect                                 |
        | MIDI, MSC, MTC | it goes to the port of the descriptor  |
        | DMX512         | it goes to the USB ports of its universe |
        | RDM            | it is answered as without MC           |
