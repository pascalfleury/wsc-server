# Sources: FUNCTIONAL.org F-30..F-33, ADAPTERS.org, D-04; ANSI E1.31;
# src/translators/sacn/*, src/e131/e131.cc, src/app/settings.cc
Feature: A sACN console drives WSC outputs
  A console that does not know WSC sends sACN. The server turns each
  configured universe into WSC packets and routes them like any others.

  Rule: Routes say where a universe goes

    @F-30 @F-32
    Scenario Outline: Form of a route
      Given the setting "/inputs/sacn/routes" is ["<route>"]
      When source A sends universe 1 with a ramp of levels
      Then <output> gets a ramp of levels

      Examples:
        | route                     | output                                              |
        | 1:5                       | sACN universe 5 by multicast                        |
        | 1:sacn/5                  | sACN universe 5 by multicast                        |
        | 1:5@10.0.0.9              | sACN universe 5 to 10.0.0.9:5568                    |
        | 1:artnet/0                | Art-Net Port-Address 0 by broadcast                 |
        | 1:artnet/300@10.0.0.9     | Art-Net Port-Address 300 to 10.0.0.9:6454           |

      @unit
      Examples: USB DMX
        | route                     | output                                              |
        | 1:dmx512/2                | each USB DMX port that plays universe 2             |

    @F-32
    Scenario Outline: Routes that are refused
      When a client sets "/inputs/sacn/routes" to ["<route>"]
      Then the change is refused with the code bad_route

      Examples:
        | route                |
        | 0:5                  |
        | 64000:5              |
        | 1                    |
        | 1:osc/5              |
        | 1:artnet/32768       |
        | 1:dmx512/2@10.0.0.9  |
        | 1:5@host             |

    @F-30
    Scenario: The input is switched off
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And the setting "/inputs/sacn/enabled" is false
      When source A sends universe 1 with a ramp of levels
      Then nothing is sent to sACN universe 5 by multicast

    @F-32
    Scenario: One universe can have several routes
      Given the setting "/inputs/sacn/routes" is ["1:5", "1:artnet/0"]
      When source A sends universe 1 with level 200
      Then sACN universe 5 by multicast gets level 200
      And Art-Net Port-Address 0 by broadcast gets level 200

    Scenario: At most 1024 routes
      When a client sets "/inputs/sacn/routes" to a list of 1024 times "1:5"
      Then the change is accepted
      When a client sets "/inputs/sacn/routes" to a list of 1025 times "1:5"
      Then the change is refused with the code maxItems

    Scenario Outline: At most 64 characters in a route
      When a client sets "/inputs/sacn/routes" to ["<route>"]
      Then the change is <result>

      Examples: 64 and 65 characters
        | route                                                             | result                             |
        | 0000000000000000000000000000000000000000000000000000000000001:55  | accepted                           |
        | 00000000000000000000000000000000000000000000000000000000000001:55 | refused with the code maxLength    |

    @F-31 @F-32
    Scenario: What a WSC packet of the input has
      Given the setting "/inputs/sacn/routes" is ["1:artnet/3"]
      And the server passes Art-Net on to a next hop
      When source A sends universe 1 with a ramp of levels and the priority 120
      Then the next hop gets STREAM_CHANNELS for Art-Net Port-Address 3 with a ramp of levels from channel 1 and the parameter PRIORITY 120

    @F-26
    Scenario: The input is a source among others
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And source A sends universe 1 with level 100 in the channels 1 to 256 and the priority 100
      When client A sends sACN universe 5 by multicast with level 50 and the priority 100
      Then sACN universe 5 by multicast gets level 50 in the channels 257 to 512
      And sACN universe 5 by multicast gets level 100 in the channels 1 to 256
      When client A sends sACN universe 5 by multicast with level 50 and the priority 101
      Then sACN universe 5 by multicast gets level 50

  Rule: Receiving

    @F-30 @F-52
    Scenario Outline: Multicast and unicast
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      When source A sends universe 1 with level 200 <way>
      Then sACN universe 5 by multicast gets level 200

      Examples: multicast on every used interface, and the server's own address
        | way                                      |
        | by multicast on the network 10.0.0.0/24  |
        | by multicast on the network 10.1.0.0/24  |
        | to the server's address                  |

    @F-30
    Scenario: No routes
      Given the setting "/inputs/sacn/routes" is []
      When source A sends universe 1 with level 200
      Then the servers send nothing to any sACN or Art-Net universe

    @F-30
    Scenario: A universe without a route
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      When source A sends universe 2 with level 200
      Then the servers send nothing to any sACN or Art-Net universe

    @F-30
    Scenario Outline: Packets that are ignored
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And source A sends universe 1 with level 100
      And sACN universe 5 by multicast gets level 100
      When source A sends one packet <packet> for universe 1 with level 200
      Then sACN universe 5 by multicast stays at level 100

      Examples:
        | packet                                    |
        | with the option Preview_Data              |
        | with the START code 0xDD                  |
        | that lost its last byte                   |
        | with the priority 201                     |
        | with the sequence of the last one         |
        | whose sequence is 19 behind the last one  |

    @F-30
    Scenario: A packet that the server sent itself
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And source A sends universe 1 with level 100
      And sACN universe 5 by multicast gets level 100
      When a packet for universe 1 with level 200 arrives that has the CID of sACN universe 5 by multicast
      Then sACN universe 5 by multicast stays at level 100

    @F-31
    Scenario: A sequence that is far behind
      A source whose sequence is 20 or more behind has probably started again.

      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And source A sends universe 1 with level 100
      And sACN universe 5 by multicast gets level 100
      When source A goes on with a sequence that is 20 behind and level 200 for universe 1
      Then sACN universe 5 by multicast gets level 200

  Rule: Several sACN sources of one universe

    @F-31
    Scenario: The source with the higher priority counts
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And source A sends universe 1 with level 200 and the priority 100
      And sACN universe 5 by multicast gets level 200 with the priority 100
      When source B sends universe 1 with level 50 and the priority 101
      Then sACN universe 5 by multicast gets level 50 with the priority 101

    @F-31
    Scenario: With the same priority the higher level of each channel counts
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And source A sends universe 1 with level 200 in the channels 1 to 100
      When source B sends universe 1 with level 50
      Then sACN universe 5 by multicast gets level 50 in the channels 101 to 512
      And sACN universe 5 by multicast gets level 200 in the channels 1 to 100

    @F-31 @D-48
    Scenario: Too many sources
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And the setting "/limits/sacn_sources" is 2
      And source A sends universe 1 with level 100
      And source B sends universe 1 with level 50
      And sACN universe 5 by multicast gets level 100
      When source C sends universe 1 with level 200
      Then sACN universe 5 by multicast stays at level 100
      When source B ends its streams with Stream_Terminated and level 0
      Then sACN universe 5 by multicast gets level 200

    @F-31
    Scenario: A source sends fewer channels than before
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And source A sends universe 1 with level 200
      And sACN universe 5 by multicast gets level 200
      When source A sends universe 1 with level 200 in the channels 1 to 100
      Then sACN universe 5 by multicast gets level 0 in the channels 101 to 512
      And sACN universe 5 by multicast gets level 200 in the channels 1 to 100

  Rule: A source stops

    @F-31
    Scenario: Silence
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And source A sends universe 1 with level 200
      And source B sends universe 1 with level 50
      And sACN universe 5 by multicast gets level 200
      When source A falls silent
      Then sACN universe 5 by multicast gets level 50 2.5 to 3 seconds later

    @F-31
    Scenario: The source says that it ends
      The levels in its last packet are ignored.

      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And source A sends universe 1 with level 200
      And source B sends universe 1 with level 50
      And sACN universe 5 by multicast gets level 200
      When source A ends its streams with Stream_Terminated and level 255
      Then sACN universe 5 by multicast gets level 50 0 to 0.5 seconds later

    @F-28 @F-31
    Scenario: The last source is gone, and the output holds
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And the setting "/outputs/sacn/loss_action" is "hold"
      And source A sends universe 1 with level 200
      And sACN universe 5 by multicast gets level 200
      When source A ends its streams with Stream_Terminated and level 0
      Then sACN universe 5 by multicast is still sent with level 200

    @F-28 @F-31
    Scenario: The last source is gone, and the output releases
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And the setting "/outputs/sacn/loss_action" is "release"
      And source A sends universe 1 with level 200
      And sACN universe 5 by multicast gets level 200
      When source A ends its streams with Stream_Terminated and level 0
      Then sACN universe 5 by multicast ends with Stream_Terminated

  Rule: Synchronised universes

    Background:
      Given the setting "/inputs/sacn/routes" is ["1:5", "2:6"]

    @F-31
    Scenario: Levels wait for the synchronisation packet
      Given source A sends universe 1 with level 100 and the synchronisation address 7000
      And source A sends universe 2 with level 100 and the synchronisation address 7000
      And sACN universe 5 by multicast gets level 100
      And sACN universe 6 by multicast gets level 100
      And source A sends a synchronisation packet for 7000
      When source A sends universe 1 with level 200 and the synchronisation address 7000
      And source A sends universe 2 with level 200 and the synchronisation address 7000
      Then sACN universe 5 by multicast stays at level 100
      And sACN universe 6 by multicast stays at level 100
      When source A sends a synchronisation packet for 7000
      Then sACN universe 5 by multicast gets level 200
      And sACN universe 6 by multicast gets level 200

    @F-31
    Scenario: Before the first synchronisation packet
      When source A sends universe 1 with level 100 and the synchronisation address 7000
      Then sACN universe 5 by multicast gets level 100
      When source A sends universe 1 with level 200 and the synchronisation address 7000
      Then sACN universe 5 by multicast gets level 200

    @F-31
    Scenario Outline: Synchronisation packets stop
      Given source A sends universe 1 with level 100, the synchronisation address 7000 and Force_Synchronization <option>
      And sACN universe 5 by multicast gets level 100
      And source A sends a synchronisation packet for 7000
      When no synchronisation packet comes for 2.7 seconds
      And source A sends universe 1 with level 200, the synchronisation address 7000 and Force_Synchronization <option>
      Then sACN universe 5 by multicast <result>
      When source A sends a synchronisation packet for 7000
      Then sACN universe 5 by multicast gets level 200

      Examples:
        | option | result              |
        | off    | gets level 200      |
        | on     | stays at level 100  |

  Rule: Limits of the bridge

    @F-33
    Scenario: Only levels
      The input makes no cues, no parameters and no timecode.

      Given the setting "/inputs/sacn/routes" is ["1:artnet/3"]
      And the server passes Art-Net on to a next hop
      When source A sends universe 1 with level 200
      Then the next hop gets only STREAM_CHANNELS
      And the server sends nothing back to source A

    @D-40
    Scenario: The input cannot start
      Given another program has UDP port 5568 of the server's computer
      When a client sets "/inputs/sacn/routes" to ["1:5"]
      And a client restarts the server
      Then "/info/server/last_restart" has an error with "UDP port 5568"
      And the server runs with the old value of "/inputs/sacn/routes"

  @F-32
  Scenario: A chain of servers keeps the levels
    Given server B has the setting "/inputs/sacn/routes" with the value ["5:artnet/3"]
    When client A sends sACN universe 5 by multicast with a ramp of levels and the priority 100
    Then Art-Net Port-Address 3 by broadcast gets a ramp of levels
