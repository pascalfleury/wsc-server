# Sources: FUNCTIONAL.org F-20..F-25, DATAPATH.org, D-08, D-16, D-21;
# src/shaping/stream_slot.cc, param_streams.h, src/outputs/*
Feature: Rates of the outputs
  A client may send only what changed, and as fast as it likes. The server
  keeps slow devices from being flooded and keeps cyclic protocols alive.

  Rule: Each kind of message has its delivery model

    @F-11 @F-25 @D-21
    Scenario Outline: Delivery models
      Then <message> is delivered as <model>

      Examples:
        | message                                | model                                                     |
        | STREAM_CHANNELS to sACN and Art-Net    | cyclic: latest value, limited rate, repeated              |
        | STREAM_CHANNELS to a USB DMX port      | cyclic: latest value, limited rate, the dongle repeats it |
        | CONTROL_PARAM                          | latest value for each address, never repeated             |
        | CONTROL_CUE                            | event: in order, never dropped and never repeated         |
        | STREAM_TIMECODE                        | latest time, sent as the MIDI timecode needs it           |
        | an RDM request                         | transactional: one at a time, with retries and timeouts   |

  Rule: Maximum rate

    @F-22 @D-08
    Scenario: The first update goes out at once
      Given a stream that sent nothing in the last period
      When an update arrives
      Then it is sent without waiting

    @F-22 @D-08
    Scenario: Updates that come too fast are merged into the latest
      Given a sACN stream with a limit of 44 frames a second
      When a client sends 200 different updates in one second
      Then at most 44 frames are sent in that second, at equal distances
      And each frame has the latest levels
      And the last update is always sent
      And no update waits in a queue

    @F-22 @F-24
    Scenario Outline: Maximum rates without settings
      Then <stream> sends at most <rate>

      Examples:
        | stream                         | rate                               |
        | a sACN universe                | 44 frames a second                 |
        | an Art-Net universe            | 44 frames a second                 |
        | a DMXKing or Enttec Pro port   | 44 frames a second                 |
        | an Enttec Open DMX port        | 30 frames a second                 |
        | an OSC parameter               | one message each 4 milliseconds    |
        | a MIDI parameter               | one message each 4 milliseconds    |
        | a feedback value of a session  | one message each 10 milliseconds   |

    @F-22 @F-24
    Scenario Outline: The maximum rate of an output can be set
      When a client sets "<path>" to <value>
      Then without a restart, <stream> sends at most <value> times a second

      Examples:
        | path                        | value | stream                   |
        | /outputs/sacn/max_rate_hz   | 30    | each sACN universe       |
        | /outputs/artnet/max_rate_hz | 20    | each Art-Net universe    |
        | /outputs/dmx512/max_rate_hz | 25    | each universe of a port  |
        | /outputs/osc/max_rate_hz    | 50    | each OSC parameter       |
        | /outputs/midi/max_rate_hz   | 50    | each MIDI parameter      |

    @F-22
    Scenario: An Open DMX port keeps its own limit
      Given "/outputs/dmx512/max_rate_hz" is 44
      Then an Enttec Open DMX port still sends at most 30 frames a second

  Rule: Minimum rate

    @F-20 @F-21
    Scenario: A stream without news stays alive
      Given a client that sent the levels of a sACN universe once
      When nothing changes any more
      Then the last levels are sent again once a second as long as the stream lives
      And "repeats" in the metrics counts them

    @F-21 @F-24
    Scenario Outline: The minimum rate of an output can be set
      Given levels that do not change any more
      When a client sets "/outputs/<output>/min_rate_hz" to 5
      Then from its next frame on, each universe of <output> is sent 5 times a second, without a restart

      Examples:
        | output |
        | sacn   |
        | artnet |
        | dmx512 |

    @F-24
    Scenario Outline: One universe has rates of its own
      Given universes 3 and 4 of <output>, with levels that change 44 times a second
      When a client sets "/outputs/<output>/universes" to {"3": {"max_rate_hz": 20}}
      Then without a restart, universe 3 is sent at most 20 times a second
      And universe 4 keeps the rates of the output
      And the minimum rate of universe 3 is still that of the output
      When a client removes the entry "3"
      Then without a restart, universe 3 has the rates of the output again

      Examples:
        | output |
        | sacn   |
        | artnet |
        | dmx512 |

    @F-24 @F-71
    Scenario Outline: Rates of a universe that are refused
      Given the output <output> has max_rate_hz 44 and min_rate_hz 5
      When a client saves the entry <entry> in its "universes"
      Then the change is refused with the code <code>

      Examples:
        | output | entry                            | code          |
        | sacn   | "0": max_rate_hz 20              | bad_universe  |
        | artnet | "32768": max_rate_hz 20          | bad_universe  |
        | dmx512 | "3": max_rate_hz 45              | maximum       |
        | sacn   | "3": max_rate_hz 4               | min_above_max |

    @F-24 @F-71
    Scenario Outline: Rates that are refused
      When a client saves <values> for the output <output>
      Then the change is refused with the code <code>

      Examples:
        | output | values                              | code          |
        | sacn   | max_rate_hz 45                      | maximum       |
        | artnet | min_rate_hz 0                       | minimum       |
        | dmx512 | max_rate_hz 10 and min_rate_hz 11   | min_above_max |
        | osc    | max_rate_hz 1001                    | maximum       |

    @F-21 @F-23
    Scenario Outline: What is never repeated
      When a client sends <message> once
      Then the device gets it once

      Examples:
        | message                    |
        | a cue to OSC               |
        | a parameter to OSC         |
        | a note to MIDI             |
        | a parameter to MIDI        |

    @F-21
    Scenario Outline: USB DMX keeps its own time
      Given a USB DMX port of the kind <kind> with levels
      Then <who> repeats the last frame

      Examples:
        | kind            | who                             |
        | open-dmx        | the server's thread of the port |
        | enttec-pro      | the dongle itself               |
        | enttec-pro-mk2  | the dongle itself               |
        | dmxking-ultra   | the dongle itself               |
        | dmxis           | the dongle itself               |

  Rule: Events and values keep their order

    @F-23
    Scenario: Cues stay in order
      When a client sends the cues 1, 2 and 3 quickly to one device
      Then the device gets 1, 2 and 3 in this order, each once

    @F-23 @D-16
    Scenario: A cue does not overtake the parameters before it
      Given a parameter to an OSC destination or a MIDI port waits for its next sending time
      When a cue for the same destination or port arrives
      Then the waiting parameter is sent first, and then the cue

    @F-22 @D-16
    Scenario: Parameters are independent of each other
      Given two parameters with different addresses
      When both change quickly
      Then each is limited on its own and none replaces the other

    Scenario: Parameters that are no longer used are forgotten
      Given a parameter whose sources have all gone
      When it was not used for 1 minute
      Then the server frees its state

  Rule: OSC and MIDI treat values and commands differently

    @F-24
    Scenario Outline: Rates of OSC and MIDI without settings
      Then <what> is sent <rate>

      Examples:
        | what                                 | rate                         |
        | each OSC parameter                   | at most 250 times a second   |
        | each MIDI parameter                  | at most 250 times a second   |
        | the commands of one OSC device       | at most 250 times a second   |
        | the commands of one MIDI port        | at most 250 times a second   |
        | a parameter that does not change     | once, without repeats        |

    @F-22 @F-24
    Scenario Outline: Values are decimated
      Given "/outputs/<output>/max_rate_hz" is 50
      When a client moves a slider and sends 200 values in one second
      Then at most 50 of them are sent, each the latest at that time
      And the last position is always sent

      Examples:
        | output |
        | osc    |
        | midi   |

    @F-23 @F-24
    Scenario Outline: Commands are delayed
      Given "/outputs/<output>/max_rate_hz" is 50
      When a client sends 10 cues for one destination at the same time
      Then all 10 are sent, in their order, 20 milliseconds apart
      And none is dropped, merged or repeated

      Examples:
        | output |
        | osc    |
        | midi   |

    @F-23 @F-24
    Scenario: Commands that wait keep their place among the values
      Given commands for an OSC device wait
      When a client sets a parameter of that device and then sends one more cue
      Then the device gets the value before that cue

    @F-24
    Scenario Outline: No maximum rate
      When a client sets "/outputs/<output>/max_rate_hz" to 0
      Then every value and every command is sent at once, without a restart

      Examples:
        | output |
        | osc    |
        | midi   |

    @F-24
    Scenario: MIDI without a maximum rate keeps to the speed of its line
      Given "/outputs/midi/max_rate_hz" is 0
      When a client sends more than the line can carry
      Then values are decimated and commands wait until the line is free

    @F-21 @F-24
    Scenario Outline: Repeats can be asked for
      When a client sets "/outputs/<output>/min_rate_hz" to 2
      Then the last value of each parameter is sent twice a second, without a restart, while the client is connected
      And commands are not repeated
      When a client sets it to 0
      Then no value is repeated

      Examples:
        | output |
        | osc    |
        | midi   |

    @F-23 @F-24
    Scenario: Too many commands wait
      Given 1024 cues wait for one OSC device
      When a client sends one more to it
      Then the server answers STATE_ERROR(CONFIG_ERROR)
      And the cues that wait are sent

    @F-24 @F-71
    Scenario Outline: Targets that are refused
      When a client saves "/outputs/osc/targets" with the key <key>
      Then the change is refused with the code bad_target

      Examples:
        | key         |
        | "10.0.0.5"  |
        | "desk:8000" |

    @F-24 @not_built
    Scenario: Bundles are an option of each OSC target
      Given "/outputs/osc/targets" is {"10.0.0.5:8000": {"bundle": true}}
      When 20 parameters change quickly for 10.0.0.5:8000 and for 10.0.0.6:8000
      Then 10.0.0.5:8000 gets the values that wait together in one bundle, at most 250 times a second
      And 10.0.0.6:8000 gets a datagram for each message

    @F-23 @F-24 @not_built
    Scenario: A cue and the values before it share a bundle
      Given a target with "bundle" on, for which values wait
      When a cue for it arrives
      Then one bundle has the values and then the cue, and it does not wait for the next bundle

    @F-24 @not_built
    Scenario: A bundle is no larger than an Ethernet packet
      Given a target with "bundle" on
      When more waits for it than fits into 1472 bytes
      Then it gets several bundles, in their order

    @F-24 @not_built
    Scenario: A single message needs no bundle
      Given a target with "bundle" on
      When only one message is due for it
      Then it gets a plain OSC message

    @F-24 @not_built
    Scenario: No bundles unless asked for
      Given a target that "/outputs/osc/targets" does not name
      Then each OSC message to it has a datagram of its own

    @F-24 @not_built
    Scenario: Bundles are switched without a restart
      When a client sets "bundle" of a target to true or to false
      Then its next messages follow it, without a restart

  Rule: Limits

    @D-48
    Scenario Outline: Too many streams
      Given "/limits/streams" is 1024
      And <output> has 1024 <what>
      When a client addresses one more
      Then the server answers STATE_ERROR(CONFIG_ERROR)
      And the others go on

      Examples:
        | output             | what       |
        | the sACN output    | streams    |
        | the Art-Net output | streams    |
        | the OSC output     | parameters |

    @N-03
    Scenario: Many universes at full rate
      Given 1000 universes of 512 channels at 44 updates a second
      When the server runs as a release build on a PC
      Then each universe keeps its rate
      And a packet is late by at most one period of the rate limit and the time to send it
