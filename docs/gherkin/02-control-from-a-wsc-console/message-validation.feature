# Sources: FUNCTIONAL.org F-14, CODEC.org; libwsc/validate.cc
Feature: Which messages fit which protocol and interface
  A packet that was decoded is checked against the two matrices of the WSC
  specification before it is routed.

  @F-11
  Scenario Outline: A raw tunnel must name the protocol RAW
    When a client sends TUNNEL_RAW with <transport>
    Then the validation result is <result>

    Examples:
      | transport                             | result             |
      | no Transport Descriptor               | valid              |
      | a descriptor with protocol RAW        | valid              |
      | a descriptor with protocol OSC        | INVALID_TUNNEL     |

  @F-14
  Scenario Outline: Interfaces that a protocol can use
    When a packet names the protocol <protocol> with an interface other than <interfaces>
    Then the server answers STATE_ERROR(INCOMPATIBLE_IFACE)

    Examples:
      | protocol  | interfaces                                  |
      | DMX512    | SERIAL, USB                                 |
      | ARTNET    | UDP                                         |
      | SACN      | UDP                                         |
      | KINET     | UDP                                         |
      | RDM       | SERIAL, USB, UDP, TCP                       |
      | MIDI      | SERIAL, USB, UDP                            |
      | MIDI2     | USB, UDP                                    |
      | MSC       | SERIAL, USB, UDP                            |
      | MTC       | SERIAL, USB, UDP                            |
      | MMC       | SERIAL, USB                                 |
      | OSC       | UDP, TCP, WEBSOCKET                         |
      | NDI       | UDP, TCP                                    |
      | VISCA     | SERIAL, UDP                                 |
      | MODBUS    | SERIAL, TCP, UDP                            |
      | CANOPEN   | SERIAL, USB                                 |
      | ETHERCAT  | UDP                                         |
      | PROFINET  | UDP                                         |
      | GPIGPO    | SERIAL, USB                                 |
      | TALLY     | UDP, TCP, SERIAL                            |
      | HTTP      | HTTP                                        |
      | WEBSOCKET | WEBSOCKET                                   |
      | MQTT      | TCP, WEBSOCKET                              |
      | RAW       | UDP, TCP, SERIAL, USB, WEBSOCKET, HTTP      |

  @F-43
  Scenario: RDM over TCP is an extension
    # The WSC matrix lists only SERIAL, USB and UDP for RDM.
    When a packet names the protocol RDM and the interface TCP
    Then the interface is accepted, for RDMnet

  @F-14
  Scenario Outline: Protocols that a message type can go to
    When a packet with GW = 1 and the type <type> names a protocol other than <protocols>
    Then the server answers STATE_ERROR(INCOMPATIBLE_PROTOCOL)

    Examples:
      | type            | protocols                                                                            |
      | STREAM_CHANNELS | DMX512, ARTNET, SACN, KINET, MODBUS, OSC, RAW                                        |
      | STREAM_TIMECODE | MTC, OSC, MIDI, ARTNET, RAW                                                          |
      | CONTROL_CUE     | MSC, OSC, MIDI, HTTP, WEBSOCKET, GPIGPO, RAW                                         |
      | CONTROL_PARAM   | OSC, MIDI, MIDI2, MODBUS, HTTP, WEBSOCKET, CANOPEN, PROFINET, ETHERCAT, RAW          |
      | TUNNEL_RAW      | RAW                                                                                  |

  @F-42
  Scenario: State messages can go to any protocol
    When a packet of the type STATE_QUERY, STATE_ANSWER or STATE_ERROR names any known protocol
    Then the protocol is accepted

  @F-14
  Scenario: The message matrix counts only for forwarding
    When a packet with GW = 0 has a message type that does not fit its protocol
    Then it does not get INCOMPATIBLE_PROTOCOL
