# Sources: FUNCTIONAL.org F-14, CODEC.org; libwsc/validate.cc
Feature: Which messages fit which protocol and interface
  A packet that was decoded is checked against the two matrices of the WSC
  specification before it is routed.

  @F-11
  Scenario Outline: A raw tunnel must name the protocol RAW
    When client A sends <packet>
    Then client A gets STATE_ERROR(<code>)

    Examples:
      | packet                               | code           |
      | TUNNEL_RAW                           | INVALID_TUNNEL |
      | TUNNEL_RAW for OSC over UDP          | INVALID_TUNNEL |
      | TUNNEL_RAW for RAW over UDP          | NO_ROUTE       |

  @F-14
  Scenario Outline: The interfaces of <protocol>
    Then <protocol> is refused with INCOMPATIBLE_IFACE over every interface but <interfaces>

    Examples:
      | protocol  | interfaces                             |
      | DMX512    | SERIAL, USB                            |
      | ARTNET    | UDP                                    |
      | SACN      | UDP                                    |
      | KINET     | UDP                                    |
      | RDM       | SERIAL, USB, UDP, TCP                  |
      | MIDI      | SERIAL, USB, UDP                       |
      | MIDI2     | USB, UDP                               |
      | MSC       | SERIAL, USB, UDP                       |
      | MTC       | SERIAL, USB, UDP                       |
      | MMC       | SERIAL, USB                            |
      | OSC       | UDP, TCP, WEBSOCKET                    |
      | NDI       | UDP, TCP                               |
      | VISCA     | SERIAL, UDP                            |
      | MODBUS    | SERIAL, TCP, UDP                       |
      | CANOPEN   | SERIAL, USB                            |
      | ETHERCAT  | UDP                                    |
      | PROFINET  | UDP                                    |
      | GPIGPO    | SERIAL, USB                            |
      | TALLY     | UDP, TCP, SERIAL                       |
      | HTTP      | HTTP                                   |
      | WEBSOCKET | WEBSOCKET                              |
      | MQTT      | TCP, WEBSOCKET                         |
      | RAW       | UDP, TCP, SERIAL, USB, WEBSOCKET, HTTP |

  @F-43
  Scenario: RDM over TCP is an extension
    It is for RDMnet. The matrix of WSC lists only SERIAL, USB and UDP for RDM.

    When client A sends STATE_QUERY(DISCOVER) for RDM over TCP
    Then client A gets STATE_ERROR(CONFIG_ERROR) with the text "is disabled"

  @F-14
  Scenario Outline: The protocols of <type>
    These rules count for packets with GW = 1.

    Then <type> is refused with INCOMPATIBLE_PROTOCOL for every protocol but <protocols>

    Examples:
      | type            | protocols                                                                   |
      | STREAM_CHANNELS | DMX512, ARTNET, SACN, KINET, MODBUS, OSC, RAW                               |
      | STREAM_TIMECODE | MTC, OSC, MIDI, ARTNET, RAW                                                 |
      | CONTROL_CUE     | MSC, OSC, MIDI, HTTP, WEBSOCKET, GPIGPO, RAW                                |
      | CONTROL_PARAM   | OSC, MIDI, MIDI2, MODBUS, HTTP, WEBSOCKET, CANOPEN, PROFINET, ETHERCAT, RAW |

  @F-42
  Scenario Outline: <type> can go to any protocol
    Then <type> is refused with INCOMPATIBLE_PROTOCOL for no protocol

    Examples:
      | type        |
      | STATE_QUERY |

  @F-14
  Scenario: The rules for message types count only for forwarding
    When client A sends CONTROL_CUE(lighting.cue.42 START) for SACN over UDP
    Then client A gets STATE_ERROR(INCOMPATIBLE_PROTOCOL)
    When client A sends CONTROL_CUE(lighting.cue.42 START) for SACN over UDP with GW = 0
    Then client A gets STATE_ERROR(NO_ROUTE)
