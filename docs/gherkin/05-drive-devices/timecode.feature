# Sources: FUNCTIONAL.org F-11, F-50, ADAPTERS.org; src/outputs/timecode.cc,
# src/outputs/midi/midi_streams.cc, src/midi/midi.cc,
# src/outputs/artnet/artnet_streams.cc
Feature: Timecode
  STREAM_TIMECODE becomes MIDI Time Code (MTC) on a MIDI port, and ArtTimeCode
  on the network.

  Background:
    Given the MIDI port 0 is configured and plugged in

  @F-11 @F-14
  Scenario Outline: Ways to send it
    When a client sends STREAM_TIMECODE to <protocol> with the SERIAL address 0
    Then <result>

    Examples:
      | protocol | result                                            |
      | MTC      | the port gets MIDI Time Code                      |
      | MIDI     | the port gets MIDI Time Code                      |

  @F-11 @F-14
  Scenario Outline: Timecode to Art-Net
    Given "/outputs/artnet/enabled" is true
    When a client sends the time 01:02:03:04 at <rate> frames to ARTNET over UDP
    Then an ArtTimeCode with the time <sent> and the type <type> goes to the address

    Examples:
      | rate | sent        | type |
      | 24   | 01:02:03:04 | 0    |
      | 25   | 01:02:03:04 | 1    |
      | 30   | 01:02:03:04 | 3    |
      | 60   | 01:02:03:02 | 3    |

  @F-17
  Scenario Outline: Timecode to all Art-Net devices
    Given "/outputs/artnet/strict" is <strict>
    When a client sends a time with MC = 1 to ARTNET
    Then it goes to the broadcast address of each used interface

    Examples:
      | strict |
      | false  |
      | true   |

  @F-20
  Scenario: Art-Net timecode is not repeated
    Given a client sent a time to an Art-Net address
    When it sends the same time again, or nothing more
    Then nothing is sent

  @F-28
  Scenario: One source for each Art-Net address
    Given source A sends timecode to an Art-Net address
    When source B sends timecode to the same address
    Then source B gets STATE_ERROR(CONFIG_ERROR) with "another source sends timecode to this address"
    And source B can send it once source A is lost

  @F-11
  Scenario Outline: Rates
    When a client sends a time with the rate <rate>
    Then <result>

    Examples:
      | rate | result                                                       |
      | 24   | it is sent as MTC at 24 frames                               |
      | 25   | it is sent as MTC at 25 frames                               |
      | 30   | it is sent as MTC at 30 frames without drop                  |
      | 60   | it is sent as MTC at 30 frames, with half of the frame number |
      | 29   | the server answers STATE_ERROR(VALIDATION_FAILED)            |
      | 0    | the server answers STATE_ERROR(VALIDATION_FAILED)            |

  @F-11
  Scenario Outline: Times that do not exist
    When a client sends the time <time> at 25 frames
    Then the server answers STATE_ERROR(VALIDATION_FAILED)

    Examples:
      | time        |
      | 24:00:00:00 |
      | 10:60:00:00 |
      | 10:00:60:00 |
      | 10:00:00:25 |

  Scenario: Start and jumps
    When the timecode starts, goes back, or goes forward by more than a second
    Then the port gets a full frame message with the new time

  Scenario: Running
    Given the timecode runs forward one frame at a time
    Then each frame gives 4 quarter frame messages that are spread over the frame
    And 8 of them carry one complete time

  Scenario: Even frames
    Given the rate is 24 or 30
    Then a set of 8 quarter frames begins only at an even frame number

  Scenario: A few times are missing
    When the timecode goes forward by 2 frames up to a second
    Then the quarter frames begin a new set and no full frame is sent

  @F-20
  Scenario: The timecode stands still
    When a client sends the same time again and again
    Then nothing is sent

  @F-26
  Scenario: One source for each port
    Given source A sends timecode to port 0
    When source B sends timecode to port 0
    Then source B gets STATE_ERROR(CONFIG_ERROR) with "another source sends timecode to this port"

  @F-28
  Scenario: The source is lost
    Given source A sends timecode to port 0
    When source A is lost
    Then the timecode stops, and another source can send it
