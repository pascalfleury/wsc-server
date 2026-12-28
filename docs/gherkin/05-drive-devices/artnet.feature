# Sources: FUNCTIONAL.org F-17, F-50, ADAPTERS.org, D-37, D-38;
# src/outputs/artnet/*, src/artnet/artnet.cc
Feature: Art-Net 4 output
  The rates are in the folder 03, several network interfaces in the folder 11.

  Rule: Where the levels go

    @F-14 @D-37
    Scenario Outline: Port-Address <universe>: Net <net>, Sub-Net <subnet>, Universe <low>
      The WSC universe is the Port-Address.

      When client A sends Art-Net Port-Address <universe> by broadcast with level 100
      Then Art-Net Port-Address <universe> by broadcast gets packets with these fields
        | bytes | field           | value       |
        | 14    | Sub-Net, Universe | <sub_uni> |
        | 15    | Net             | <net_byte>  |

      Examples:
        | universe | net | subnet | low | sub_uni | net_byte |
        | 0        | 0   | 0      | 0   | 00      | 00       |
        | 300      | 1   | 2      | 12  | 2C      | 01       |
        | 32767    | 127 | 15     | 15  | FF      | 7F       |

    @F-14 @D-37
    Scenario: There is no Port-Address 32768
      When client A sends STREAM_CHANNELS(universe 32768, level 100) for ARTNET over UDP with MC = 1
      Then client A gets STATE_ERROR(VALIDATION_FAILED)

    @F-14 @F-17 @D-38
    Scenario Outline: Levels for one address, strict being <strict>
      Port 0 stands for port 6454.

      Given the setting "/outputs/artnet/strict" is <strict>
      When client A sends STREAM_CHANNELS(universe 5, level 100) for ARTNET over UDP at 10.0.0.9:0
      Then Art-Net Port-Address 5 to 10.0.0.9:6454 gets level 100

      Examples:
        | strict |
        | false  |
        | true   |

    @F-17 @D-38
    Scenario: MC in strict mode goes to the nodes that play the Port-Address
      Nothing is sent until a node subscribes.

      Given the setting "/outputs/artnet/strict" is true
      When client A sends Art-Net Port-Address 5 by broadcast with level 100
      Then nothing is sent to Art-Net Port-Address 5 by broadcast
      When an Art-Net node starts that plays the Port-Addresses 5, 6
      Then Art-Net Port-Address 5 to 10.0.0.9:6454 gets level 100
      And nothing is sent to Art-Net Port-Address 5 by broadcast
      When client A sends Art-Net Port-Address 7 by broadcast with level 100
      Then nothing is sent to Art-Net Port-Address 7 to 10.0.0.9:6454

    @F-14
    Scenario: No destination
      When client A sends STREAM_CHANNELS(universe 5, level 100) for ARTNET over UDP
      Then client A gets STATE_ERROR(VALIDATION_FAILED) with the text "Art-Net needs an IPv4 address or the MC flag"

  Rule: Contents of the packets

    @F-50 @D-27
    Scenario: Fields of ArtDmx
      Shorter packets with "partial_dmx" are in the folder 04.

      When client A sends Art-Net Port-Address 5 by broadcast with level 100
      Then Art-Net Port-Address 5 by broadcast gets packets with these fields
        | bytes    | field            | value            |
        | 0 to 7   | ID               | 4172742D4E657400 |
        | 8 to 9   | OpCode, low first | 0050            |
        | 10 to 11 | protocol version | 000E             |
        | 13       | Physical         | 00               |
        | 16 to 17 | length           | 0200             |
      And Art-Net Port-Address 5 by broadcast gets 512 channels

    @F-50
    Scenario: The sequence number
      It counts from 1 to 255 and begins again with 1, since 0 switches it off.

      When client A sends Art-Net Port-Address 5 by broadcast with a new level each 0.005 seconds, for 7 seconds
      Then byte 12 of the packets of Art-Net Port-Address 5 by broadcast counts from 1 to 255 and begins again

    @F-50
    Scenario: ArtSync
      Given the setting "/outputs/artnet/sync" is true
      When client A sends Art-Net Port-Address 5 by broadcast with level 100
      Then 10.0.0.255:6454 gets the bytes 4172742D4E657400 0052 000E 0000

    @F-50
    Scenario: No ArtSync unless it is asked for
      When client A sends Art-Net Port-Address 5 by broadcast with level 100
      And nothing changes for 1 seconds
      Then 10.0.0.255:6454 does not get the bytes 4172742D4E657400 0052 000E 0000

  Rule: The server polls the nodes

    @D-38 @F-53
    Scenario Outline: The server polls all the time: <why>
      Given the setting "/discovery/enabled" is <discovery>
      And the setting "/outputs/rdm/enabled" is <rdm>
      And an Art-Net node that plays the Port-Addresses 5
      When the server runs
      Then the node gets an ArtPoll every 2.5 seconds

      Examples:
        | why               | discovery | rdm   |
        | discovery is on   | true      | false |
        | RDM is on         | false     | true  |

    @D-38 @F-53
    Scenario: Without discovery and RDM the server polls while it has streams
      Given the setting "/discovery/enabled" is false
      And the setting "/outputs/artnet/loss_action" is "release"
      And an Art-Net node that plays the Port-Addresses 5
      When the server runs
      Then the node gets no ArtPoll for 3 seconds
      When client A sends Art-Net Port-Address 5 by broadcast with level 100
      Then the node gets an ArtPoll 0 to 0.2 seconds later
      And the node gets an ArtPoll every 2.5 seconds
      When client A disconnects
      Then the node gets no ArtPoll for 3 seconds

    @D-48
    Scenario: The interval can be changed while the server runs
      Given an Art-Net node that plays the Port-Addresses 5
      And the node gets an ArtPoll every 2.5 seconds
      When a client sets "/outputs/artnet/poll_interval" to 1000
      Then the node gets an ArtPoll every 1 seconds
      And "/info/server/generation" is 1

    @D-38
    Scenario: A node is gone
      It is silent for more than two polls and half a second.

      Given the setting "/outputs/artnet/strict" is true
      And the setting "/outputs/artnet/poll_interval" is 1000
      And an Art-Net node that plays the Port-Addresses 5
      And client A sends Art-Net Port-Address 5 by broadcast with level 100
      And Art-Net Port-Address 5 to 10.0.0.9:6454 gets level 100
      When the node falls silent
      Then "/info/artnet/devices" is []
      And nothing more is sent to Art-Net Port-Address 5 to 10.0.0.9:6454

    @D-48
    Scenario: Too many nodes
      Given the setting "/limits/artnet_nodes" is 3
      And 5 Art-Net nodes with one address
      Then the log says "3 nodes heard already"
      And "/info/artnet/devices" has 3 entries

  Rule: The server answers other controllers

    @F-50
    Scenario: ArtPollReply
      It has the style controller, no ports, the OEM code 0x00FF and the ESTA
      code 0x7FF0. The report counts the replies, also those to the server's own
      polls.

      Given an Art-Net controller
      When the controller sends an ArtPoll
      Then the controller gets an ArtPollReply 0 to 0.2 seconds later
      And the ArtPollReply has the address 10.0.0.1, the style 1, 0 ports, the OEM code 0x00FF and the ESTA code 0x7FF0
      And the ArtPollReply has the report "#0001 [NNNN] wsc-server running"
      When the controller sends an ArtPoll
      Then the controller gets an ArtPollReply 0 to 0.2 seconds later
      And the ArtPollReply has the report "#0001 [NNNN] wsc-server running" with a higher number

    @D-38
    Scenario: Strict mode answers after a random time of up to 1 second
      It does not answer a poll that targets a range of Port-Addresses.

      Given the setting "/outputs/artnet/strict" is true
      And an Art-Net controller
      When the controller sends an ArtPoll
      Then the controller gets an ArtPollReply 0 to 1.1 seconds later
      When the controller sends an ArtPoll for a range of Port-Addresses
      Then the controller gets no ArtPollReply for 1.5 seconds

    Scenario Outline: Traffic that is ignored: <what>
      Given an Art-Net controller
      When the controller sends the bytes <bytes>
      Then the controller gets no ArtPollReply for 0.5 seconds
      When the controller sends an ArtPoll
      Then the controller gets an ArtPollReply 0 to 0.2 seconds later

      Examples:
        | what                  | bytes                                    |
        | no Art-Net            | 00                                       |
        | an ArtPoll that is cut | 4172742D4E657400 0020 000E              |
        | an old ArtPoll        | 4172742D4E657400 0020 000D 0000          |
        | an unknown OpCode     | 4172742D4E657400 FFFF 000E 0000          |
        | an ArtDmx of others   | 4172742D4E657400 0050 000E 0100 0500 0002 FFFF |

  Rule: Faults

    Scenario: Another program has the Art-Net port
      The output still sends, but there is no RDM over Art-Net.

      Given another program has UDP port 6454 of the server's computer
      And the setting "/outputs/rdm/enabled" is true
      When client A sends Art-Net Port-Address 5 by broadcast with level 100
      Then Art-Net Port-Address 5 by broadcast gets level 100
      And the log says "no RDM through Art-Net: it needs the Art-Net port"
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ERROR(CONFIG_ERROR)
