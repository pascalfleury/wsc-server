# Sources: FUNCTIONAL.org F-30..F-33, ADAPTERS.org, D-04; ANSI E1.31;
# src/translators/sacn/*, src/e131/e131.cc, src/app/settings.cc
Feature: A sACN console drives WSC outputs
  A console that does not know WSC sends sACN. The server turns each
  configured universe into WSC packets and routes them like any others.

  Rule: Routes say where a universe goes

    @F-30 @F-32
    Scenario Outline: Form of a route
      Given "/inputs/sacn/routes" has "<route>"
      Then the input universe goes to <output>

      Examples:
        | route                     | output                                              |
        | 1:5                       | sACN universe 5 by multicast                        |
        | 1:sacn/5                  | sACN universe 5 by multicast                        |
        | 1:5@10.0.0.9              | sACN universe 5 to 10.0.0.9:5568                    |
        | 1:artnet/0                | Art-Net Port-Address 0 by broadcast                 |
        | 1:artnet/300@10.0.0.9     | Art-Net Port-Address 300 to 10.0.0.9:6454           |
        | 1:dmx512/2                | each USB DMX port that plays universe 2             |

    @F-32
    Scenario Outline: Routes that are refused
      When a client saves the route "<route>"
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

    @F-32
    Scenario: One universe can have several routes
      Given the routes "1:5" and "1:artnet/0"
      When universe 1 arrives
      Then both outputs get it

    Scenario: Number of routes
      Then there are at most 1024 routes of at most 64 characters

    @F-31 @F-32
    Scenario: What a WSC packet of the input has
      When universe 1 arrives with the priority 120
      Then the server routes STREAM_CHANNELS with the levels from channel 1 and the parameter PRIORITY 120

    @F-26
    Scenario: The input is a source among others
      Given a WSC client and the sACN input feed the same output universe
      Then the output merges them by priority and its merge mode

  Rule: Receiving

    @F-30 @F-52
    Scenario: Multicast and unicast
      Given a route for universe 1
      Then the server joins the multicast group of universe 1 on every used interface
      And it also takes packets for universe 1 that are sent to its own address

    @F-30
    Scenario: No routes
      Given "/inputs/sacn/routes" is empty
      Then the server receives no universe as input

    @F-30
    Scenario Outline: Packets that are ignored
      When <packet> arrives
      Then it changes nothing

      Examples:
        | packet                                                       |
        | a packet for a universe without a route                      |
        | a packet with the option Preview_Data                        |
        | a packet that the server sent itself                         |
        | a packet with a START code other than 0                      |
        | a damaged packet                                             |
        | a packet with a priority above 200                           |
        | a packet whose sequence is 0 to 19 behind the last one       |

    @F-31
    Scenario: A sequence that is far behind
      When a packet arrives whose sequence is 20 or more behind
      Then it counts, since the sender has probably started again

  Rule: Several sACN sources of one universe

    @F-31
    Scenario: Priority and HTP
      Given two sACN sources of universe 1
      Then the source with the higher priority counts
      And with the same priority the higher level of each channel counts

    @F-31 @D-48
    Scenario: Too many sources
      Given "/limits/sacn_sources" sources send universe 1
      When one more sends it
      Then its packets are dropped until another one stops

    @F-31
    Scenario: A source sends fewer channels than before
      Given a source that sent 512 channels
      When it sends only 100 channels
      Then its channels 101 to 512 count as 0

  Rule: A source stops

    @F-31
    Scenario: Silence
      When a source sends nothing for more than 2.5 seconds
      Then it leaves the merge

    @F-31
    Scenario: The source says that it ends
      When a packet with the option Stream_Terminated arrives
      Then the source leaves the merge at once and the levels in this packet are ignored

    @F-28 @F-31
    Scenario: The last source is gone
      When the last source of universe 1 leaves
      Then the input stops being a source of its outputs
      And each output does what its loss action says

  Rule: Synchronised universes

    @F-31
    Scenario: Levels wait for the synchronisation packet
      Given universes 1 and 2 name the synchronisation address 7000
      And synchronisation packets for 7000 arrive
      When new levels for both universes arrive
      Then they are held until the next synchronisation packet for 7000
      And then both go out together

    @F-31
    Scenario: Before the first synchronisation packet
      Given no synchronisation packet for 7000 has arrived yet
      Then levels go out at once

    @F-31
    Scenario Outline: Synchronisation packets stop
      Given a universe with Force_Synchronization <option>
      When no synchronisation packet has come for more than 2.5 seconds
      Then the levels <result>

      Examples:
        | option | result                                          |
        | off    | go out at once again                            |
        | on     | are held until the next synchronisation packet  |

  Rule: Limits of the bridge

    @F-33
    Scenario: Only levels
      Then the input makes no cues, no parameters and no timecode
      And it sends nothing back to the sACN console

    Scenario: The input cannot start
      Given UDP port 5568 cannot be opened for the input
      Then the start with these settings fails, and the rules of a failed start apply

  @F-32
  Scenario: A chain of servers keeps the levels
    Given a WSC client, server A with a sACN output, and server B with a sACN input and an Art-Net output
    When the client sends levels to server A
    Then the ArtDmx of server B has exactly these levels
