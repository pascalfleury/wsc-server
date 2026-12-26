# Sources: FUNCTIONAL.org F-17, F-50, ADAPTERS.org, D-37, D-38;
# src/outputs/artnet/*, src/artnet/artnet.cc
Feature: Art-Net 4 output

  Background:
    Given "/outputs/artnet/enabled" is true

  Rule: Where the levels go

    @F-14 @D-37
    Scenario Outline: The WSC universe is the Port-Address
      When a client sends levels for universe <universe> to ARTNET over UDP
      Then the result is <result>

      Examples:
        | universe | result                            |
        | 0        | Net 0, Sub-Net 0, Universe 0      |
        | 300      | Net 1, Sub-Net 2, Universe 12     |
        | 32767    | Net 127, Sub-Net 15, Universe 15  |
        | 32768    | STATE_ERROR(VALIDATION_FAILED)    |

    @F-14 @F-17 @D-38
    Scenario Outline: Destination
      Given "/outputs/artnet/strict" is <strict>
      When a client sends levels with <target>
      Then ArtDmx goes to <destination>

      Examples:
        | strict | target                          | destination                                                    |
        | false  | the IPv4 address 10.0.0.5       | 10.0.0.5 port 6454                                             |
        | true   | the IPv4 address 10.0.0.5       | 10.0.0.5 port 6454                                             |
        | false  | MC = 1                          | the broadcast address of each used interface, port 6454        |
        | true   | MC = 1                          | each node whose ArtPollReply names the Port-Address for a port |

    @D-38
    Scenario: Strict mode without a subscriber
      Given "/outputs/artnet/strict" is true
      And no node has subscribed to the Port-Address
      When a client sends levels with MC = 1
      Then the levels are accepted but nothing is sent until a node subscribes

    @F-17
    Scenario: MC wins over an address
      When a client sends levels with MC = 1 and an IPv4 address
      Then the address is ignored

    @F-14
    Scenario: No destination
      When a client sends levels with no address and MC = 0
      Then the server answers STATE_ERROR(VALIDATION_FAILED)

  Rule: Contents of ArtDmx

    @F-50 @D-27
    Scenario: Fields
      Then ArtDmx has the protocol version 14, Physical 0 and 512 channels, or an even number from 2 on with "partial_dmx"
      And its sequence counts from 1 to 255 and then from 1 again

    @F-50
    Scenario Outline: ArtSync
      Given "/outputs/artnet/sync" is <sync>
      Then after each round of ArtDmx the server sends <packet>

      Examples:
        | sync  | packet                                   |
        | false | nothing                                  |
        | true  | one ArtSync to the broadcast addresses   |

    @F-20 @F-21 @F-22
    Scenario: Rate
      Then a universe is sent at most 44 times a second and at least once a second

  Rule: The server polls the nodes

    @D-38 @F-53
    Scenario Outline: When the server sends ArtPoll
      Given <situation>
      Then the server <polls>

      Examples:
        | situation                                      | polls                                          |
        | the output has streams                         | polls at once and then every poll_ms           |
        | RDM is enabled                                 | polls all the time                             |
        | discovery is enabled                           | polls all the time                             |
        | RDM and discovery are off, and no streams      | does not poll                                  |

    @D-48
    Scenario: The interval can be changed while the server runs
      When a client sets "/outputs/artnet/poll_ms" to 5000
      Then the server polls every 5 seconds without a restart

    @D-38
    Scenario: A node is gone
      Given "/outputs/artnet/poll_ms" is 2500
      When a node does not answer for more than 5.5 seconds
      Then it is no longer in the table and gets no more ArtDmx in strict mode

    @D-48
    Scenario: Too many nodes
      Given "/limits/artnet_nodes" nodes are known
      When one more answers
      Then it is left out and the log says so

  Rule: The server answers other controllers

    @F-50
    Scenario: ArtPollReply
      When a controller sends ArtPoll
      Then the server answers with an ArtPollReply to that controller
      And the reply has the style controller, no ports, the OEM code 0x00FF and the ESTA code 0x7FF0
      And the node report is "#0001 [NNNN] wsc-server running" with a counter

    @D-38
    Scenario: Strict mode answers later
      Given "/outputs/artnet/strict" is true
      When a controller sends ArtPoll
      Then the server answers after a random time of up to 1 second
      And it does not answer a poll that targets a range of Port-Addresses

    Scenario: Traffic that is ignored
      When other Art-Net packets, damaged packets or the server's own replies arrive
      Then the server does nothing

  Rule: Faults

    Scenario: Another program has the Art-Net port
      Given UDP port 6454 cannot be opened
      When the server starts
      Then the log warns, the output still sends, and there is no RDM over Art-Net
