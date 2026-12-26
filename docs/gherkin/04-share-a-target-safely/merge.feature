# Sources: FUNCTIONAL.org F-26, F-27, DATAPATH.org, D-22, D-27;
# src/shaping/universe_buffer.cc, universe_merge.cc, universe_stream.cc
Feature: Several sources on one universe
  Several consoles, and the sACN input, can send levels for the same universe.
  The server merges them for the sACN, Art-Net and DMX512 outputs. WSC does
  not define this, so the rules are the server's own.

  Rule: A stream is one universe to one receiver

    @F-26
    Scenario Outline: What is merged together
      Given two sources that send to <first> and <second>
      Then their levels are <result>

      Examples:
        | first                          | second                          | result       |
        | sACN universe 1 multicast      | sACN universe 1 multicast       | merged       |
        | sACN universe 1 multicast      | sACN universe 1 to 10.0.0.5     | not merged   |
        | sACN universe 1 multicast      | sACN universe 2 multicast       | not merged   |
        | sACN universe 1 multicast      | Art-Net Port-Address 1          | not merged   |
        | the same port of a USB dongle  | the same port of a USB dongle   | merged       |

  Rule: Parts of a universe

    @F-27 @D-27
    Scenario: A partial update keeps the other channels of its source
      Given a source that sent channels 1 to 10 at 100
      When it sends channel 5 at 200
      Then channel 5 is 200 and channels 1 to 4 and 6 to 10 stay at 100

    @F-27 @D-27
    Scenario: The output sends the full universe
      When a source sends only channel 5
      Then the output sends 512 channels
      And the channels that no source wrote are 0

    @F-27
    Scenario Outline: Channels outside of the universe
      When a client sends <count> values from channel <start>
      Then the result is <result>

      Examples:
        | start | count | result                         |
        | 1     | 512   | accepted                       |
        | 512   | 1     | accepted                       |
        | 0     | 1     | STATE_ERROR(VALIDATION_FAILED) |
        | 512   | 2     | STATE_ERROR(VALIDATION_FAILED) |
        | 1     | 513   | STATE_ERROR(VALIDATION_FAILED) |

    @F-27
    Scenario: An update without values
      When a client sends STREAM_CHANNELS with the count 0
      Then it is accepted and changes no level

    @F-27 @D-27
    Scenario Outline: An output that sends only what was written
      Given "/outputs/<output>/partial_dmx" is true
      When a source sends the channels 50 to 124 at 200
      Then the output sends the channels 1 to 124
      And the channels 1 to 49 are 0

      Examples:
        | output |
        | sacn   |
        | artnet |
        | dmx512 |

    @F-27 @D-27
    Scenario: The length follows the sources that count
      Given "/outputs/sacn/partial_dmx" is true
      And source A sends the channels 1 to 124, and source B the channels 1 to 10, with the same priority
      Then the output sends 124 channels
      When source A is lost
      Then the output sends 10 channels

    @F-27 @D-27
    Scenario: When the last source is lost, its channels stay
      Given "/outputs/sacn/partial_dmx" is true and the loss action is "hold"
      And one source that sends the channels 1 to 124
      When that source is lost
      Then the output goes on with 124 channels

    @F-27 @F-29
    Scenario: A locked range counts for the length
      Given "/outputs/sacn/partial_dmx" is true
      And the exclusive range 200 to 210 of the universe is locked
      When a source sends the channels 1 to 10
      Then the output sends 210 channels

    @F-27 @D-27
    Scenario: Shorter frames without a restart
      Given a universe of 512 channels that nobody changes any more, of which 1 to 10 were written
      When a client sets "partial_dmx" of its output to true
      Then its next repeat has 10 channels, without a restart
      When a client sets it to false
      Then its next repeat has 512 channels again

    @F-24 @F-27
    Scenario: Shorter frames for one universe
      Given "/outputs/artnet/partial_dmx" is false
      When a client sets "/outputs/artnet/universes" to {"3": {"partial_dmx": true}}
      Then universe 3 is sent up to its highest written channel
      And every other universe is sent with 512 channels

    @F-27 @D-27
    Scenario Outline: The fewest channels that a protocol takes
      Given "partial_dmx" of the output is true
      When a source sends only the channels 1 to 3
      Then <output> gets <count> channels, and the added ones are 0

      Examples:
        | output                           | count |
        | a sACN receiver                  | 3     |
        | an Art-Net node                  | 4     |
        | an Enttec DMX USB Pro            | 24    |
        | an Enttec Open DMX               | 3     |

  Rule: Priority comes first

    @F-26 @D-22
    Scenario: Only the sources of the highest priority count
      Given source A sends channel 1 at 100 with the priority 100
      And source B sends channel 1 at 20 with the priority 150
      Then channel 1 is 20

    @F-26 @D-22
    Scenario: The next priority takes over
      Given source A with the priority 100 and source B with the priority 150
      When source B leaves
      Then the levels are those of source A

    @D-22
    Scenario Outline: Priority of a packet
      When a client sends levels with <parameter>
      Then the source has the priority <priority>

      Examples:
        | parameter                 | priority |
        | no parameter PRIORITY     | 100      |
        | PRIORITY 0                | 0        |
        | PRIORITY 200              | 200      |

    @D-22
    Scenario: The priority can change at any time
      Given a source with the priority 100
      When it sends levels with the priority 50
      Then all of its channels have the priority 50

  Rule: HTP or LTP among sources of the same priority

    @F-26 @D-22
    Scenario: HTP is the default
      Given "/outputs/sacn/merge" is "htp"
      And two sources of the same priority with channel 1 at 100 and 180
      Then channel 1 is 180

    @F-26 @D-22
    Scenario: LTP takes the latest write of each channel
      Given "/outputs/sacn/merge" is "ltp"
      When source A sends channels 1 and 2 at 100
      And then source B sends channel 1 at 50
      Then channel 1 is 50 and channel 2 is 100

    @F-26 @D-23
    Scenario Outline: Where the mode is set
      Then the merge mode of <output> is set by <setting>

      Examples:
        | output  | setting                                                       |
        | sACN    | "/outputs/sacn/merge", or per channel range                   |
        | Art-Net | "/outputs/artnet/merge", or per channel range                 |
        | DMX512  | HTP, or per channel range                                     |

  Rule: The number of sources is limited

    @D-22
    Scenario: A ninth source
      Given "/limits/universe_sources" is 8
      And an output universe with 8 sources
      When one more source sends levels
      Then it gets STATE_ERROR(CONFIG_ERROR) with "universe already has 8 sources"
      And the 8 sources go on

    @D-22 @D-48
    Scenario: Room for one more source, without a restart
      Given an output universe with 8 sources
      When a client sets "/limits/universe_sources" to 9
      And one more source sends levels
      Then its levels take part in the merge
