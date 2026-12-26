# Sources: FUNCTIONAL.org F-17, F-50, ADAPTERS.org, D-27, D-28;
# src/outputs/sacn/*, src/e131/e131.cc
Feature: sACN (E1.31) output

  Rule: Where the levels go

    @F-14 @F-17 @F-50
    Scenario Outline: Destination
      When a client sends STREAM_CHANNELS for universe 300 to SACN over UDP with <target>
      Then the result is <result>

      Examples:
        | target                                        | result                                        |
        | MC = 1                                        | packets to 239.255.1.44 port 5568             |
        | the IPv4 address 10.0.0.5 and port 5568       | packets to 10.0.0.5 port 5568                 |
        | the IPv4 address 10.0.0.5 and port 0          | packets to 10.0.0.5 port 5568                 |
        | the IPv4 address 10.0.0.5 and port 6000       | packets to 10.0.0.5 port 6000                 |
        | no address and MC = 0                         | STATE_ERROR(VALIDATION_FAILED)                |
        | an IPv6 address and MC = 0                    | STATE_ERROR(VALIDATION_FAILED)                |

    @F-52 @D-47
    Scenario: Multicast goes out on every chosen interface
      Given two network interfaces that the server uses
      When a client sends a multicast universe
      Then each packet goes out on both

    @F-52
    Scenario: No interface for multicast
      Given "/server/interfaces" names only interfaces that are not there
      When a client sends a multicast universe
      Then its packets are accepted, nothing is sent, and "send_errors" in the metrics counts it
      And the log says "no network interface for multicast"

    @F-14
    Scenario Outline: Limits of sACN
      When a client sends levels for universe <universe> with the priority <priority>
      Then the result is <result>

      Examples:
        | universe | priority | result                         |
        | 0        | 100      | STATE_ERROR(VALIDATION_FAILED) |
        | 1        | 100      | accepted                       |
        | 63999    | 200      | accepted                       |
        | 64000    | 100      | STATE_ERROR(VALIDATION_FAILED) |
        | 1        | 201      | STATE_ERROR(VALIDATION_FAILED) |

    @F-14
    Scenario: Only levels can be sent as sACN
      When a client sends a cue or a parameter to SACN
      Then the server answers STATE_ERROR(INCOMPATIBLE_PROTOCOL)

  Rule: Contents of the packets

    @F-50 @D-27 @D-28
    Scenario Outline: Fields of a data packet
      Then "<field>" is <value>

      Examples:
        | field           | value                                          |
        | CID             | derived from the server's ID                   |
        | source name     | wsc-server                                     |
        | priority        | the highest priority among the merged sources  |
        | synchronisation | 0: none                                        |
        | sequence        | one more for each packet of the stream, 0 to 255 |
        | START code      | 0                                              |
        | slots           | 512 levels                                     |

    @F-20 @F-21 @F-22
    Scenario: Rate
      Then a universe is sent at most 44 times a second and at least once a second

  Rule: Other devices see the server's universes

    @F-50
    Scenario: Universe discovery
      Given the server sends universes 1 and 7 by multicast and universe 9 to one address
      Then it sends a list with 1 and 7 to universe 64214 every 10 seconds
      And the first list comes 10 seconds after the first stream began
      And no list is sent while there is no multicast universe
      And the list is split into pages of 512 universes

  Rule: Faults

    @F-83
    Scenario: A packet cannot be sent
      When the operating system refuses to send a packet
      Then "send_errors" in the metrics counts it
      And the client gets no error, since its packet was accepted before
