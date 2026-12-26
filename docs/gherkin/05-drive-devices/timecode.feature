# Sources: FUNCTIONAL.org F-11, F-50, ADAPTERS.org; src/outputs/midi/
# midi_streams.cc, src/midi/midi.cc
Feature: Timecode to MIDI
  STREAM_TIMECODE becomes MIDI Time Code (MTC) on a MIDI port.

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

  @F-11 @doc_differs
  Scenario Outline: Protocols that the matrix allows but no output takes
    When a client sends STREAM_TIMECODE to <protocol>
    Then the server answers STATE_ERROR(VALIDATION_FAILED)

    Examples:
      | protocol         |
      | ARTNET over UDP  |
      | OSC over UDP     |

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
