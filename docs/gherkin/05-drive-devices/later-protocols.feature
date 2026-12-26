# Sources: FUNCTIONAL.org F-51, PLAN.org phase 13, D-21, D-22
@F-51 @not_built
Feature: Protocols that come later
  WSC lists more protocols than this server drives. Until an output exists, a
  packet for one of them goes to the next hop or gets NO_ROUTE.

  Scenario Outline: A protocol without an output
    Given no next hop is configured
    When a client sends a valid packet for <protocol>
    Then the server answers STATE_ERROR(NO_ROUTE)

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

  @F-11 @doc_differs
  Scenario: Raw tunnels are checked but go nowhere here
    # F-11 lists TUNNEL_RAW as forwarded.
    Given no next hop is configured
    When a client sends TUNNEL_RAW with the protocol RAW
    Then the server answers STATE_ERROR(NO_ROUTE)
