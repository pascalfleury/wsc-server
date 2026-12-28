# Sources: FUNCTIONAL.org F-26, F-27, DATAPATH.org, D-22, D-27;
# src/shaping/universe_buffer.cc, universe_merge.cc, universe_stream.cc
Feature: Several sources on one universe
  Several consoles, and the sACN input, can send levels for the same universe.
  The server merges them for the sACN, Art-Net and DMX512 outputs. WSC does
  not define this, so the rules are the server's own.

  Rule: A stream is one universe to one receiver

    @F-26
    Scenario: The same universe to the same receiver is merged
      When client A sends sACN universe 5 by multicast with level 100 in the channel 1
      And client B sends sACN universe 5 by multicast with level 200 in the channel 2
      Then sACN universe 5 by multicast gets level 200 in the channel 2
      And sACN universe 5 by multicast stays at level 100 in the channel 1

    @F-26
    Scenario Outline: Not merged: <first> and <second>
      When client A sends <first> with level 200
      And client B sends <second> with level 100
      Then <first> stays at level 200
      And <second> stays at level 100

      Examples:
        | first                       | second                              |
        | sACN universe 5 by multicast | sACN universe 5 to 10.0.0.9:5568   |
        | sACN universe 5 by multicast | sACN universe 6 by multicast       |
        | sACN universe 5 by multicast | Art-Net Port-Address 5 by broadcast |

  Rule: Parts of a universe

    @F-27 @D-27
    Scenario: A partial update keeps the other channels of its source
      Given client A sends sACN universe 5 by multicast with level 100 in the channels 1 to 10
      When client A sends sACN universe 5 by multicast with level 200 in the channel 5
      Then sACN universe 5 by multicast gets level 200 in the channel 5
      And sACN universe 5 by multicast stays at level 100 in the channels 1 to 4
      And sACN universe 5 by multicast stays at level 100 in the channels 6 to 10

    @F-27 @D-27
    Scenario: The output sends the full universe
      The channels that no source wrote are 0.

      When client A sends sACN universe 5 by multicast with level 200 in the channel 5
      Then sACN universe 5 by multicast gets level 200 in the channel 5
      And sACN universe 5 by multicast gets 512 channels
      And sACN universe 5 by multicast stays at level 0 in the channels 6 to 512

    @F-27
    Scenario Outline: <count> channels from channel <first> are <result>
      When client A sends STREAM_CHANNELS(universe 5, <count> channels from <first>) for SACN over UDP with MC = 1 and ACK = 1
      Then client A gets <answer>

      Examples:
        | first | count | result   | answer                         |
        | 1     | 512   | accepted | STATE_ANSWER(SUCCESS)          |
        | 512   | 1     | accepted | STATE_ANSWER(SUCCESS)          |
        | 0     | 1     | refused  | STATE_ERROR(VALIDATION_FAILED) |
        | 512   | 2     | refused  | STATE_ERROR(VALIDATION_FAILED) |
        | 1     | 513   | refused  | STATE_ERROR(VALIDATION_FAILED) |

    @F-27
    Scenario: An update without values
      Given client A sends sACN universe 5 by multicast with level 100
      When client A sends STREAM_CHANNELS(universe 5, 0 channels from 1) for SACN over UDP with MC = 1 and ACK = 1
      Then client A gets STATE_ANSWER(SUCCESS)
      And sACN universe 5 by multicast stays at level 100

    @F-27 @D-27
    Scenario Outline: An output that sends only what was written: <output>
      Given the setting "/outputs/<output>/partial_dmx" is true
      When client A sends <universe> with level 200 in the channels 50 to 124
      Then <universe> gets level 200 in the channels 50 to 124
      And <universe> gets 124 channels
      And <universe> stays at level 0 in the channels 1 to 49

      Examples:
        | output | universe                            |
        | sacn   | sACN universe 5 by multicast        |
        | artnet | Art-Net Port-Address 5 by broadcast |

    @F-27 @D-27
    Scenario: The length follows the sources that count
      Given the setting "/outputs/sacn/partial_dmx" is true
      And client A sends sACN universe 5 by multicast with level 100 in the channels 1 to 124
      And client B sends sACN universe 5 by multicast with level 50 in the channels 1 to 10
      Then sACN universe 5 by multicast gets 124 channels
      When client A disconnects
      Then sACN universe 5 by multicast gets 10 channels

    @F-27 @D-27
    Scenario: When the last source is lost, its channels stay
      Given the setting "/outputs/sacn/partial_dmx" is true
      And client A sends sACN universe 5 by multicast with level 100 in the channels 1 to 124
      When client A disconnects
      Then sACN universe 5 by multicast is still sent with level 100 in the channels 1 to 124
      And sACN universe 5 by multicast gets 124 channels

    @F-27 @F-29
    Scenario: A locked range counts for the length
      Given the setting "/outputs/sacn/partial_dmx" is true
      And universe 5 of the sACN output has the exclusive range 200 to 210 with on_loss "hold"
      And the sACN range 200 to 210 of universe 5 by multicast is locked
      When client A sends sACN universe 5 by multicast with level 100 in the channels 1 to 10
      Then sACN universe 5 by multicast gets level 100 in the channels 1 to 10
      And sACN universe 5 by multicast gets 210 channels

    @F-27 @D-27
    Scenario: Shorter frames without a restart
      Given client A sends sACN universe 5 by multicast with level 100 in the channels 1 to 10
      Then sACN universe 5 by multicast gets 512 channels
      When a client sets "/outputs/sacn/partial_dmx" to true
      Then sACN universe 5 by multicast gets 10 channels
      When a client sets "/outputs/sacn/partial_dmx" to false
      Then sACN universe 5 by multicast gets 512 channels

    @F-24 @F-27
    Scenario: Shorter frames for one universe
      Given client A sends Art-Net Port-Address 3 by broadcast with level 100 in the channels 1 to 10
      And client A sends Art-Net Port-Address 4 by broadcast with level 100 in the channels 1 to 10
      When a client sets "/outputs/artnet/universes" to {"3": {"partial_dmx": true}}
      Then Art-Net Port-Address 3 by broadcast gets 10 channels
      And Art-Net Port-Address 4 by broadcast gets 512 channels

    @F-27 @D-27
    Scenario Outline: The fewest channels of <universe>
      Art-Net has an even number of channels. An Enttec DMX USB Pro gets at least
      24, an Enttec Open DMX as many as were written.

      Given the setting "/outputs/<output>/partial_dmx" is true
      When client A sends <universe> with level 200 in the channels 1 to 3
      Then <universe> gets level 200 in the channels 1 to 3
      And <universe> gets <count> channels

      Examples:
        | output | universe                            | count |
        | sacn   | sACN universe 5 by multicast        | 3     |
        | artnet | Art-Net Port-Address 5 by broadcast | 4     |

  Rule: Priority comes first

    @F-26 @D-22
    Scenario: Only the sources of the highest priority count
      Given client A sends sACN universe 5 by multicast with level 100 and the priority 100
      When client B sends sACN universe 5 by multicast with level 20 in the channel 1 and the priority 150
      Then sACN universe 5 by multicast gets level 20 in the channel 1 with the priority 150

    @F-26 @D-22
    Scenario: The next priority takes over
      Given client A sends sACN universe 5 by multicast with level 100 and the priority 100
      And client B sends sACN universe 5 by multicast with level 20 and the priority 150
      And sACN universe 5 by multicast gets level 20
      When client B disconnects
      Then sACN universe 5 by multicast gets level 100 with the priority 100

    @D-22
    Scenario Outline: The priority with <parameter>
      When client A sends STREAM_CHANNELS(universe 5, level 100) for SACN over UDP with <parameters>
      Then sACN universe 5 by multicast gets level 100 with the priority <priority>

      Examples:
        | parameter             | parameters              | priority |
        | no parameter PRIORITY | MC = 1                  | 100      |
        | PRIORITY 0            | MC = 1 and PRIORITY = 0 | 0        |
        | PRIORITY 200          | MC = 1 and PRIORITY = 200 | 200    |

    @D-22
    Scenario: The priority can change at any time
      It counts for all channels of the source.

      Given client A sends sACN universe 5 by multicast with level 100 and the priority 100
      And client B sends sACN universe 5 by multicast with level 20 and the priority 70
      When client A sends sACN universe 5 by multicast with level 100 in the channel 1 and the priority 50
      Then sACN universe 5 by multicast gets level 20

  Rule: HTP or LTP among sources of the same priority

    @F-26 @D-22
    Scenario: HTP is the default: the highest level counts
      Given "/outputs/sacn/merge" is "htp"
      When client A sends sACN universe 5 by multicast with level 180
      And client B sends sACN universe 5 by multicast with level 100
      Then sACN universe 5 by multicast stays at level 180

    @F-26 @D-22
    Scenario Outline: LTP takes the latest write of each channel: <output>
      DMX512 has HTP, or a mode for each channel range.

      Given the setting "/outputs/<output>/merge" is "ltp"
      When client A sends <universe> with level 100 in the channels 1 to 2
      And client B sends <universe> with level 50 in the channel 1
      Then <universe> gets level 50 in the channel 1
      And <universe> stays at level 100 in the channel 2

      Examples:
        | output | universe                            |
        | sacn   | sACN universe 5 by multicast        |
        | artnet | Art-Net Port-Address 5 by broadcast |

    @F-26 @D-23
    Scenario: A channel range has a mode of its own
      Given the setting "/outputs/sacn/ranges" is {"5": [{"first": 1, "last": 10, "merge": "ltp"}]}
      When client A sends sACN universe 5 by multicast with level 100
      And client B sends sACN universe 5 by multicast with level 50
      Then sACN universe 5 by multicast gets level 50 in the channels 1 to 10
      And sACN universe 5 by multicast stays at level 100 in the channels 11 to 512

  Rule: The number of sources is limited

    @D-22 @D-48
    Scenario: One source too many, and room for it without a restart
      Given the setting "/limits/universe_sources" is 2
      And client A sends sACN universe 5 by multicast with level 100
      And client B sends sACN universe 5 by multicast with level 110
      Then client C gets STATE_ERROR(CONFIG_ERROR) when it sends sACN universe 5 by multicast with level 200
      And sACN universe 5 by multicast stays at level 110
      When a client sets "/limits/universe_sources" to 3
      And client C sends sACN universe 5 by multicast with level 200
      Then sACN universe 5 by multicast gets level 200
