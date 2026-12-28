# Sources: FUNCTIONAL.org F-11, F-50, ADAPTERS.org; src/outputs/timecode.cc,
# src/outputs/midi/midi_streams.cc, src/midi/midi.cc,
# src/outputs/artnet/artnet_streams.cc
Feature: Timecode
  STREAM_TIMECODE becomes MIDI Time Code (MTC) on a MIDI port, and ArtTimeCode
  on the network.

  @F-11 @F-14
  Scenario Outline: Timecode to Art-Net at <rate> frames
    Art-Net has no 60 frames: they are sent as 30, with half of the number.

    When client A sends STREAM_TIMECODE(01:02:03:04 at <rate>) for ARTNET over UDP at 10.0.0.9:6454
    Then 10.0.0.9:6454 gets an ArtTimeCode with <sent> and the type <type>

    Examples:
      | rate | sent        | type |
      | 24   | 01:02:03:04 | 0    |
      | 25   | 01:02:03:04 | 1    |
      | 30   | 01:02:03:04 | 3    |
      | 60   | 01:02:03:02 | 3    |

  @F-17
  Scenario Outline: Timecode to all Art-Net devices, strict being <strict>
    Given the setting "/outputs/artnet/strict" is <strict>
    When client A sends STREAM_TIMECODE(01:02:03:04 at 25) for ARTNET over UDP with MC = 1
    Then 10.0.0.255:6454 gets an ArtTimeCode with 01:02:03:04 and the type 1

    Examples:
      | strict |
      | false  |
      | true   |

  @F-20
  Scenario: Art-Net timecode is not repeated
    When client A sends 3 times STREAM_TIMECODE(01:02:03:04 at 25) for ARTNET over UDP at 10.0.0.9:6454
    And nothing changes for 2 seconds
    Then 10.0.0.9:6454 got 1 ArtTimeCode

  @F-28
  Scenario: One source for each Art-Net address
    When client A sends STREAM_TIMECODE(01:02:03:04 at 25) for ARTNET over UDP at 10.0.0.9:6454
    Then 10.0.0.9:6454 gets an ArtTimeCode with 01:02:03:04 and the type 1
    When client B sends STREAM_TIMECODE(05:00:00:00 at 25) for ARTNET over UDP at 10.0.0.9:6454
    Then client B gets STATE_ERROR(CONFIG_ERROR) with the text "another source sends timecode to this address"
    When client A disconnects
    And nothing changes for 1 seconds
    And client B sends STREAM_TIMECODE(05:00:00:00 at 25) for ARTNET over UDP at 10.0.0.9:6454
    Then 10.0.0.9:6454 gets an ArtTimeCode with 05:00:00:00 and the type 1

  @F-11
  Scenario Outline: Refused: <time> at <rate> frames
    When client A sends STREAM_TIMECODE(<time> at <rate>) for ARTNET over UDP at 10.0.0.9:6454
    Then client A gets STATE_ERROR(VALIDATION_FAILED)

    Examples: Rates and times that do not exist
      | time        | rate |
      | 01:02:03:04 | 29   |
      | 01:02:03:04 | 0    |
      | 24:00:00:00 | 25   |
      | 10:60:00:00 | 25   |
      | 10:00:60:00 | 25   |
      | 10:00:00:25 | 25   |

  @unit
  Rule: Timecode to a MIDI port

    Background:
      Given the MIDI port 0 is configured and plugged in

    @F-11 @F-14
    Scenario Outline: Ways to send it
      When a client sends STREAM_TIMECODE to <protocol> with the SERIAL address 0
      Then the port gets MIDI Time Code

      Examples:
        | protocol |
        | MTC      |
        | MIDI     |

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
