# Sources: FUNCTIONAL.org F-20..F-25, DATAPATH.org, D-08, D-16, D-21;
# src/shaping/stream_slot.cc, param_streams.h, src/outputs/*
Feature: Rates of the outputs
  A client may send only what changed, and as fast as it likes. The server
  keeps slow devices from being flooded and keeps cyclic protocols alive.
  Each kind of message has its delivery model:
    STREAM_CHANNELS   cyclic: latest value, limited rate, repeated (an Enttec
                      or DMXKing dongle repeats it by itself)
    CONTROL_PARAM     latest value for each address, repeated only if asked for
    CONTROL_CUE       event: in order, never dropped and never repeated
    STREAM_TIMECODE   latest time, sent as MTC and Art-Net need it, no repeats
    RDM requests      transactional: one at a time, with retries and timeouts

  Rule: Maximum rate

    @F-22 @D-08
    Scenario: The first update goes out at once
      When client A sends sACN universe 5 by multicast with level 100
      Then sACN universe 5 by multicast gets level 100 0 to 0.02 seconds later

    @F-22 @F-24 @D-08
    Scenario Outline: Updates that come too fast are merged into the latest: <universe>
      At most 44 frames a second are sent, at equal distances. No update waits
      in a queue, and the last one is always sent.

      When client A sends <universe> with a new level each 0.004 seconds, for 2 seconds
      Then <universe> got 40 to 44 packets a second meanwhile
      And the packets of <universe> were at least 0.02 seconds apart
      And <universe> gets the last of the new levels

      Examples:
        | universe                            |
        | sACN universe 5 by multicast        |
        | Art-Net Port-Address 5 by broadcast |

    @F-22 @F-24
    Scenario Outline: The maximum rate of the output <output> can be set
      The maximum of each universe of a USB port is "/outputs/dmx512/max_rate_hz".

      Given client A sends <universe> with level 100
      When a client sets "/outputs/<output>/max_rate_hz" to <rate>
      And client A sends <universe> with a new level each 0.004 seconds, for 2 seconds
      Then <universe> got <least> to <rate> packets a second meanwhile
      And "/info/server/generation" is 1

      Examples:
        | output | rate | least | universe                            |
        | sacn   | 30   | 27    | sACN universe 5 by multicast        |
        | artnet | 20   | 18    | Art-Net Port-Address 5 by broadcast |

    @F-22 @unit
    Scenario Outline: The maximum rate of a USB DMX port: <port>
      Then a port of the kind <port> sends at most <rate> frames a second

      Examples:
        | port                      | rate                                             |
        | a DMXKing or Enttec Pro   | "/outputs/dmx512/max_rate_hz", 44 without it     |
        | an Enttec Open DMX        | the same, but never more than 30                 |

  Rule: Minimum rate

    @F-20 @F-21
    Scenario Outline: Levels without news are sent again once a second: <universe>
      Given client A sends <universe> with level 100
      When nothing changes for 4 seconds
      Then <universe> got 1 packets a second meanwhile
      And <universe> stays at level 100
      And "/info/metrics/since_start/outputs/<stream>/repeats" is at least 3

      Examples:
        | universe                            | stream                              |
        | sACN universe 5 by multicast        | sacn/streams/239.255.0.5:5568/5     |
        | Art-Net Port-Address 5 by broadcast | artnet/streams/all/5                |

    @F-21 @F-24
    Scenario Outline: The minimum rate of the output <output> can be set
      It counts from the next frame on. dmx512 has the same setting.

      Given client A sends <universe> with level 100
      When a client sets "/outputs/<output>/min_rate_hz" to 5
      And nothing changes for 1 seconds
      And nothing changes for 3 seconds
      Then <universe> got 5 packets a second meanwhile
      And "/info/server/generation" is 1

      Examples:
        | output | universe                            |
        | sacn   | sACN universe 5 by multicast        |
        | artnet | Art-Net Port-Address 5 by broadcast |

    @F-24
    Scenario: One universe has rates of its own
      It keeps the rates of the output that its entry does not name. The outputs
      artnet and dmx512 have such entries too.

      Given client A sends sACN universe 3 by multicast with level 100
      And client A sends sACN universe 4 by multicast with level 100
      When a client sets "/outputs/sacn/universes" to {"3": {"max_rate_hz": 20}}
      And client A sends sACN universe 3 by multicast with a new level each 0.004 seconds, for 2 seconds
      Then sACN universe 3 by multicast got 18 to 20 packets a second meanwhile
      When client A sends sACN universe 4 by multicast with a new level each 0.004 seconds, for 2 seconds
      Then sACN universe 4 by multicast got 40 to 44 packets a second meanwhile
      And sACN universe 3 by multicast got 1 packets a second meanwhile
      When a client sets "/outputs/sacn/universes/3" to null
      And client A sends sACN universe 3 by multicast with a new level each 0.004 seconds, for 2 seconds
      Then sACN universe 3 by multicast got 40 to 44 packets a second meanwhile
      And "/info/server/generation" is 1

    @F-24 @F-71
    Scenario Outline: Rates that are refused: <values> of <output>
      Given the setting "/outputs/sacn/min_rate_hz" is 5
      When a client sets "/outputs/<output>" to <values>
      Then the change is refused with the code <code>

      Examples:
        | output           | values                                | code          |
        | sacn             | {"max_rate_hz": 45}                   | maximum       |
        | artnet           | {"min_rate_hz": 0}                    | minimum       |
        | dmx512           | {"max_rate_hz": 10, "min_rate_hz": 11} | min_above_max |
        | osc              | {"max_rate_hz": 1001}                 | maximum       |
        | sacn/universes   | {"0": {"max_rate_hz": 20}}            | bad_universe  |
        | artnet/universes | {"32768": {"max_rate_hz": 20}}        | bad_universe  |
        | dmx512/universes | {"3": {"max_rate_hz": 45}}            | maximum       |
        | sacn/universes   | {"3": {"max_rate_hz": 4}}             | min_above_max |

    @F-21 @unit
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

  Rule: Values and commands
    Both have the maximum rate of their output, 250 a second at first. It counts
    for each parameter, and for all commands of one OSC device or MIDI port.

    @F-21 @F-23
    Scenario: Nothing is repeated
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over UDP at 10.0.0.9:8000
      And client A sends CONTROL_PARAM(audio.level = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      And nothing changes for 2 seconds
      Then 10.0.0.9:8000 gets only these OSC messages, in this order
        | message                       |
        | /lighting/cue/1/START         |
        | /audio/level with float32 0.5 |

    @F-22 @F-24
    Scenario: A parameter without settings
      When client A moves audio.level at 10.0.0.9:8000 for 2 seconds, with 1000 values a second
      Then 10.0.0.9:8000 got 200 to 250 OSC messages a second meanwhile
      And 10.0.0.9:8000 gets the OSC message /audio/level with float32 1

    @F-22 @F-24
    Scenario: Values are decimated
      Each that is sent is the latest at that time, and the last position is
      always sent.

      Given client A sends CONTROL_PARAM(audio.level = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      When a client sets "/outputs/osc/max_rate_hz" to 50
      And client A moves audio.level at 10.0.0.9:8000 for 2 seconds, with 200 values a second
      Then 10.0.0.9:8000 got 45 to 50 OSC messages a second meanwhile
      And 10.0.0.9:8000 gets the OSC message /audio/level with float32 1

    @F-22 @D-16
    Scenario: Parameters are independent of each other
      Given the setting "/outputs/osc/max_rate_hz" is 2
      When client A sends CONTROL_PARAM(audio.level = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      And client A sends CONTROL_PARAM(audio.pan = F32 0.25) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /audio/pan with float32 0.25 0 to 0.1 seconds later

    @F-23 @F-24
    Scenario: Commands are delayed
      None is dropped, merged or repeated.

      Given the setting "/outputs/osc/max_rate_hz" is 50
      When client A sends the cues 1 to 20 to 10.0.0.9:8000 at the same time
      Then 10.0.0.9:8000 gets the cues 1 to 20 in this order, 0.02 seconds apart

    @F-23 @F-24
    Scenario: Commands without settings are 4 milliseconds apart
      When client A sends the cues 1 to 50 to 10.0.0.9:8000 at the same time
      Then 10.0.0.9:8000 gets the cues 1 to 50 in this order, 0.004 seconds apart

    @F-23 @D-16
    Scenario: A command does not overtake the values before it
      The last value waits for its sending time, but the cue takes it along.

      Given the setting "/outputs/osc/max_rate_hz" is 2
      When client A sends CONTROL_PARAM(audio.level = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      And client A sends CONTROL_PARAM(audio.level = F32 0.75) for OSC over UDP at 10.0.0.9:8000
      And client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets only these OSC messages, in this order
        | message                        |
        | /audio/level with float32 0.5  |
        | /audio/level with float32 0.75 |
        | /lighting/cue/1/START          |

    @F-23 @F-24
    Scenario: Commands that wait keep their place among the values
      Given the setting "/outputs/osc/max_rate_hz" is 2
      When client A sends the cues 1 to 2 to 10.0.0.9:8000 at the same time
      And client A sends CONTROL_PARAM(audio.level = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      And client A sends CONTROL_CUE(lighting.cue.3 START) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /audio/level with float32 0.5 before /lighting/cue/3/START

    @F-24
    Scenario: No maximum rate
      Given the server runs
      When a client sets "/outputs/osc/max_rate_hz" to 0
      And client A sends the cues 1 to 50 to 10.0.0.9:8000 at the same time
      Then 10.0.0.9:8000 gets the cues 1 to 50 in this order, 0 seconds apart
      And "/info/server/generation" is 1

    @F-24 @unit
    Scenario: MIDI without a maximum rate keeps to the speed of its line
      Given "/outputs/midi/max_rate_hz" is 0
      When a client sends more than the line can carry
      Then values are decimated and commands wait until the line is free

    @F-21 @F-24
    Scenario: Repeats can be asked for
      The last value of each parameter is repeated while the client that set it
      is connected. Commands are not.

      Given client A sends CONTROL_PARAM(audio.level = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      And client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over UDP at 10.0.0.9:9000
      When a client sets "/outputs/osc/min_rate_hz" to 5
      And nothing changes for 1 seconds
      And nothing changes for 2 seconds
      Then 10.0.0.9:8000 got 5 OSC messages a second meanwhile
      And 10.0.0.9:9000 got 0 OSC messages a second meanwhile
      When a client sets "/outputs/osc/min_rate_hz" to 0
      And nothing changes for 1 seconds
      And nothing changes for 1 seconds
      Then 10.0.0.9:8000 got 0 OSC messages a second meanwhile
      And "/info/server/generation" is 1

    @F-21 @F-24
    Scenario: Repeats end with the client
      Given the setting "/outputs/osc/min_rate_hz" is 5
      And client A sends CONTROL_PARAM(audio.level = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      When client A disconnects
      And nothing changes for 1 seconds
      And nothing changes for 1 seconds
      Then 10.0.0.9:8000 got 0 OSC messages a second meanwhile

    @F-23 @F-24
    Scenario: Too many commands wait
      1024 can wait for one device. The first one is sent at once.

      Given the setting "/outputs/osc/max_rate_hz" is 1
      When client A sends the cues 1 to 1025 to 10.0.0.9:8000 at the same time
      Then client A gets no answer
      When client A sends CONTROL_CUE(lighting.cue.2000 START) for OSC over UDP at 10.0.0.9:8000
      Then client A gets STATE_ERROR(CONFIG_ERROR)
      And 10.0.0.9:8000 gets the OSC message /lighting/cue/2/START

    @unit
    Scenario: Parameters that are no longer used are forgotten
      Given a parameter whose sources have all gone
      When it was not used for 1 minute
      Then the server frees its state

    @F-24 @F-71
    Scenario Outline: The target <key> is refused
      When a client sets "/outputs/osc/targets" to {<key>: {"bundle": true}}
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
    The number of streams of the sACN output is in the folder 11, "Limits".

    @D-48
    Scenario: Too many streams of the Art-Net output
      Given the setting "/limits/streams" is 1
      And client A sends Art-Net Port-Address 1 by broadcast with level 100
      Then client A gets STATE_ERROR(CONFIG_ERROR) when it sends Art-Net Port-Address 2 by broadcast with level 100
      And client A sends Art-Net Port-Address 1 by broadcast with level 200
      And Art-Net Port-Address 1 by broadcast gets level 200

    @D-48
    Scenario: Too many OSC parameters
      Given the setting "/limits/streams" is 1
      And client A sends CONTROL_PARAM(audio.level = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      When client A sends CONTROL_PARAM(audio.pan = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      Then client A gets STATE_ERROR(CONFIG_ERROR)
      When client A sends CONTROL_PARAM(audio.level = F32 0.75) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /audio/level with float32 0.75

    @N-03 @unit
    Scenario: Many universes at full rate
      The load test measures it, with a release build on a PC.

      Given 1000 universes of 512 channels at 44 updates a second
      Then each universe keeps its rate
      And a packet is late by at most one period of the rate limit and the time to send it
