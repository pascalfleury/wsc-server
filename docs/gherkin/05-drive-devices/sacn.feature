# Sources: FUNCTIONAL.org F-17, F-50, ADAPTERS.org, D-27, D-28;
# src/outputs/sacn/*, src/e131/e131.cc
Feature: sACN (E1.31) output
  The rates are in the folder 03, several network interfaces in the folder 11.

  Rule: Where the levels go

    @F-14 @F-17 @F-50
    Scenario Outline: Destination: <target>
      When client A sends STREAM_CHANNELS(universe 300, level 100) for SACN over UDP <how>
      Then <to> gets level 100

      Examples:
        | target                      | how                | to                                 |
        | MC = 1                      | with MC = 1        | sACN universe 300 by multicast     |
        | an IPv4 address and port    | at 10.0.0.9:6000  | sACN universe 300 to 10.0.0.9:6000 |
        | port 0 stands for port 5568 | at 10.0.0.9:0     | sACN universe 300 to 10.0.0.9:5568 |

    @F-17
    Scenario: The multicast group of a universe
      When client A sends STREAM_CHANNELS(universe 300, level 100) for SACN over UDP with MC = 1
      Then 239.255.1.44:5568 gets a packet

    @F-14 @F-17
    Scenario Outline: No destination: <target>
      When client A sends <packet>
      Then client A gets STATE_ERROR(VALIDATION_FAILED)

      Examples:
        | target                     | packet                                                                      |
        | no address and MC = 0      | STREAM_CHANNELS(universe 300, level 100) for SACN over UDP                  |
        | an IPv6 address and MC = 0 | STREAM_CHANNELS(universe 300, level 100) for SACN over UDP at [fe80::1]:5568 |

    @F-52
    Scenario: No interface for multicast
      The packets are accepted, but nothing is sent.

      Given the setting "/server/interfaces" is ["net7"]
      When client A sends sACN universe 5 by multicast with level 100
      Then the log says "no network interface for multicast"
      And "/info/metrics/since_start/outputs/sacn/send_errors" is at least 1
      And nothing is sent to sACN universe 5 by multicast

    @F-14
    Scenario Outline: Universe <universe> with the priority <priority> is <result>
      When client A sends STREAM_CHANNELS(universe <universe>, level 100) for SACN over UDP with MC = 1, ACK = 1 and PRIORITY = <priority>
      Then client A gets <answer>

      Examples:
        | universe | priority | result   | answer                         |
        | 0        | 100      | refused  | STATE_ERROR(VALIDATION_FAILED) |
        | 1        | 100      | accepted | STATE_ANSWER(SUCCESS)          |
        | 63999    | 200      | accepted | STATE_ANSWER(SUCCESS)          |
        | 64000    | 100      | refused  | STATE_ERROR(VALIDATION_FAILED) |
        | 1        | 201      | refused  | STATE_ERROR(VALIDATION_FAILED) |

    @F-14
    Scenario Outline: Only levels can be sent as sACN, not <packet>
      When client A sends <packet> for SACN over UDP with MC = 1
      Then client A gets STATE_ERROR(INCOMPATIBLE_PROTOCOL)

      Examples:
        | packet        |
        | CONTROL_CUE   |
        | CONTROL_PARAM |

  Rule: Contents of the packets

    @F-50 @D-27 @D-28
    Scenario: Fields of a data packet
      The priority is the highest one among the sources. The CID follows from the
      server's ID, see the folder 01.

      When client A sends sACN universe 5 by multicast with level 100 and the priority 120
      Then sACN universe 5 by multicast gets packets with these fields
        | bytes      | field             | value              |
        | 0 to 15    | ACN identifier    | 0010 0000 4153432D45312E3137000000 |
        | 18 to 21   | root vector       | 00000004           |
        | 40 to 43   | framing vector    | 00000002           |
        | 44 to 54   | source name       | 7773632D73657276657200 |
        | 108        | priority          | 78                 |
        | 109 to 110 | synchronisation   | 0000               |
        | 112        | options           | 00                 |
        | 113 to 114 | universe          | 0005               |
        | 123 to 124 | property count    | 0201               |
        | 125        | START code        | 00                 |
      And sACN universe 5 by multicast gets 512 channels

    @F-50
    Scenario: The sequence number
      It counts from 0 to 255 and begins again.

      When client A sends sACN universe 5 by multicast with a new level each 0.005 seconds, for 7 seconds
      Then byte 111 of the packets of sACN universe 5 by multicast counts from 0 to 255 and begins again

  Rule: Other devices see the server's universes

    @F-50
    Scenario: Universe discovery
      The list has only what is sent by multicast. It comes every 10 seconds,
      for the first time 10 seconds after the first stream began.

      When client A sends sACN universe 1 by multicast with level 100
      And client A sends sACN universe 7 by multicast with level 100
      And client A sends sACN universe 9 to 10.0.0.9:5568 with level 100
      Then the server announces the sACN universes 1, 7 for the first time 9 to 11 seconds later
      And the server announces the sACN universes 1, 7 again 9.5 to 10.5 seconds later

    @F-50
    Scenario: Nothing to announce
      When client A sends sACN universe 9 to 10.0.0.9:5568 with level 100
      And nothing changes for 11 seconds
      Then the server announces no sACN universes

    @F-50 @unit
    Scenario: A long list
      Then it is split into pages of 512 universes

  Rule: Faults

    @F-83
    Scenario: A packet cannot be sent
      The operating system knows no way to this address. The client gets no
      error, since its packet was accepted before.

      When client A sends STREAM_CHANNELS(universe 5, level 100) for SACN over UDP at 192.0.2.1:5568 with ACK = 1
      Then client A gets STATE_ANSWER(SUCCESS)
      And "/info/metrics/since_start/outputs/sacn/send_errors" is at least 1

  Rule: Universes with another number on the network

    @F-17 @D-53
    Scenario Outline: A universe is sent under the number of the map: <output>
      Given the setting "/outputs/<output>/send_as" is {"5": 105}
      When client A sends <name> 5 by <how> with level 100
      And client A sends <name> 6 by <how> with level 60
      Then <name> 105 by <how> gets level 100
      And <name> 6 by <how> gets level 60
      And nothing is sent to <name> 5 by <how>
      And "/info/metrics/since_start/outputs/<output>/send_errors" is 0

      Examples:
        | output | name                 | how       |
        | sacn   | sACN universe        | multicast |
        | artnet | Art-Net Port-Address | broadcast |

    @F-17 @D-53
    Scenario: A universe whose number another one has is refused
      Given the setting "/outputs/sacn/send_as" is {"5": 105}
      When client A sends STREAM_CHANNELS(universe 105, level 100) for SACN over UDP with MC = 1
      Then client A gets STATE_ERROR(CONFIG_ERROR)

    @F-71 @D-53
    Scenario Outline: Maps that are refused: <value>
      When a client sets "/outputs/sacn/send_as" to <value>
      Then the change is refused with the code <code>

      Examples:
        | value              | code         |
        | {"1": 5, "2": 5}   | same_number  |
        | {"0": 5}           | bad_universe |
        | {"1": 64000}       | maximum      |
