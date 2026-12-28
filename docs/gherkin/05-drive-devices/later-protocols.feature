# Sources: FUNCTIONAL.org F-51, PLAN.org phase 13, D-21, D-22
@F-51 @not_built
Feature: Protocols that come later
  WSC lists more protocols than this server drives. Until an output exists, a
  packet for one of them goes to the next hop or gets NO_ROUTE (see the folder
  02, "Routing").

  Scenario Outline: An output for <protocol>
    When a client sends a valid packet for <protocol>
    Then the server sends it to a device

    Examples:
      | protocol              |
      | KiNET                 |
      | MIDI 2.0              |
      | MIDI Machine Control  |
      | NDI                   |
      | VISCA                 |
      | Modbus                |
      | CANopen               |
      | EtherCAT              |
      | PROFINET              |
      | GPI/GPO               |
      | Tally                 |
      | HTTP                  |
      | WebSocket             |
      | MQTT                  |
      | RAW                   |
