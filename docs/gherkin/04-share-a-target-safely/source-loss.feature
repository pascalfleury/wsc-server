# Sources: FUNCTIONAL.org F-28, F-29, DATAPATH.org, D-22, D-23;
# src/shaping/universe_stream.cc, param_streams.h, src/outputs/*
Feature: What happens when a source is lost
  A console can crash or lose its network. The server decides per target what
  the devices do then.

  Rule: A lost source leaves at once

    @F-28
    Scenario: A client closes its session, and other sources go on
      Given client A sends sACN universe 5 by multicast with level 100
      And client B sends sACN universe 5 by multicast with level 200
      And sACN universe 5 by multicast gets level 200
      When client B disconnects
      Then sACN universe 5 by multicast gets level 100 0 to 0.2 seconds later

    @F-28
    Scenario: A client is silent for more than 5 seconds
      Given client A sends sACN universe 5 by multicast with level 100
      And client B sends sACN universe 5 by multicast with level 200
      And sACN universe 5 by multicast gets level 200
      When client B falls silent
      Then sACN universe 5 by multicast gets level 100 3.9 to 6.3 seconds later

    @F-28
    Scenario: The sACN input loses its last source of a universe
      Given the setting "/inputs/sacn/routes" is ["1:5"]
      And client A sends sACN universe 5 by multicast with level 100
      And source A sends universe 1 with level 200
      And sACN universe 5 by multicast gets level 200
      When source A falls silent
      Then sACN universe 5 by multicast gets level 100 2.4 to 3.2 seconds later

  Rule: The last source of a universe is lost

    @F-28 @D-23
    Scenario: Hold is the default
      The last levels are sent on, once a second.

      Given "/outputs/sacn/loss_action" is "hold"
      And client A sends sACN universe 5 by multicast with level 100
      When client A disconnects
      Then sACN universe 5 by multicast is still sent with level 100

    @F-28 @D-23
    Scenario: Channels with a safe value go to it
      Given universe 5 of the sACN output has the exclusive range 1 to 10 with on_loss "safe_value" and the safe level 20
      And client A sends sACN universe 5 by multicast with level 100
      When client A disconnects
      Then sACN universe 5 by multicast gets level 20 in the channels 1 to 10
      And sACN universe 5 by multicast is still sent with level 100 in the channels 11 to 512

    @F-28
    Scenario: Release a sACN stream
      Given the setting "/outputs/sacn/loss_action" is "release"
      And client A sends sACN universe 5 by multicast with level 100
      When client A disconnects
      Then sACN universe 5 by multicast ends with Stream_Terminated
      And sACN universe 5 by multicast got 3 packets with Stream_Terminated

    @F-28
    Scenario: Release an Art-Net stream
      Given the setting "/outputs/artnet/loss_action" is "release"
      And client A sends Art-Net Port-Address 5 by broadcast with level 100
      When client A disconnects
      Then nothing more is sent to Art-Net Port-Address 5 by broadcast

    @F-28 @unit
    Scenario: A USB DMX port always holds
      When the last source of a USB DMX port is lost
      Then the port keeps its last levels

    @F-28
    Scenario: A new source takes a held universe over
      Given client A sends sACN universe 5 by multicast with level 200
      And client A disconnects
      And "/state/outputs/sacn/held" has the keys ["5@239.255.0.5:5568"]
      When client B sends sACN universe 5 by multicast with level 50
      Then sACN universe 5 by multicast gets level 50
      And "/state/outputs/sacn/held" is {}

  Rule: A held universe can be ended by hand

    @F-28
    Scenario: Held universes are visible, and can be ended
      Given client A sends sACN universe 5 by multicast with level 100
      When client A disconnects
      Then "/state/outputs/sacn/held" is {"5@239.255.0.5:5568": {"universe": 5, "where": "239.255.0.5:5568", "locked": false}}
      When a client removes the entry "/outputs/sacn/held/5@239.255.0.5:5568" of the state
      Then the change is accepted
      And sACN universe 5 by multicast ends with Stream_Terminated
      And "/state/outputs/sacn/held" is {}

    @F-29
    Scenario: A locked range keeps the universe
      Given universe 5 of the sACN output has the exclusive range 1 to 10 with on_loss "hold"
      And the sACN range 1 to 10 of universe 5 by multicast is locked
      When a client removes the entry "/outputs/sacn/held/5@239.255.0.5:5568" of the state
      Then the change is refused with the code locked
      And "/state/outputs/sacn/held" has the keys ["5@239.255.0.5:5568"]

    Scenario: An entry can only be ended
      Given client A sends sACN universe 5 by multicast with level 100
      And client A disconnects
      And "/state/outputs/sacn/held" has the keys ["5@239.255.0.5:5568"]
      When a client sends PATCH /api/v1/state/outputs/sacn/held with the body {"5@239.255.0.5:5568": {"locked": true}}
      Then the change is refused with the code end_only

  Rule: Parameters of machines

    @F-26 @F-29
    Scenario Outline: The first source owns a parameter of <domain>
      Given the setting "/outputs/osc/map" is [{"address": "<domain>.INDEX.position", "message": "param", "path": "/axis/{index}", "on_loss": "hold"}]
      When client A sends CONTROL_PARAM(<domain>.1.position = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /axis/1 with float32 0.5
      When client B sends CONTROL_PARAM(<domain>.1.position = F32 0.7) for OSC over UDP at 10.0.0.9:8000
      Then client B gets STATE_ERROR(CONFIG_ERROR) with the text "another source controls this parameter"

      Examples:
        | domain      |
        | motion.axis |
        | env.zone    |

    @F-26
    Scenario Outline: Any source can write a parameter of <domain>, and the last one wins
      When client A sends CONTROL_PARAM(<domain>.1.level = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /<domain>/1/level with float32 0.5
      When client B sends CONTROL_PARAM(<domain>.1.level = F32 0.25) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /<domain>/1/level with float32 0.25

      Examples:
        | domain   |
        | lighting |
        | audio    |
        | video    |
        | network  |

    @F-29
    Scenario: No loss action is configured
      When client A sends CONTROL_PARAM(motion.axis.1.position = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      Then client A gets STATE_ERROR(CONFIG_ERROR) with the text "a motion or env parameter needs an entry with on_loss"
      And 10.0.0.9:8000 gets no OSC message

    @F-28 @F-29
    Scenario: The owner is lost: the device gets the safe value
      Another source can take the parameter then.

      Given the setting "/outputs/osc/map" is [{"address": "motion.axis.INDEX.speed", "message": "param", "path": "/axis/{index}", "type": "float32", "on_loss": "safe_value", "safe_value": 0}]
      And client A sends CONTROL_PARAM(motion.axis.1.speed = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      And 10.0.0.9:8000 gets the OSC message /axis/1 with float32 0.5
      When client A disconnects
      Then 10.0.0.9:8000 gets the OSC message /axis/1 with float32 0
      When client B sends CONTROL_PARAM(motion.axis.1.speed = F32 0.75) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /axis/1 with float32 0.75

    @F-28 @F-29
    Scenario: The owner is lost: the device keeps its value
      Given the setting "/outputs/osc/map" is [{"address": "motion.axis.INDEX.speed", "message": "param", "path": "/axis/{index}", "on_loss": "hold"}]
      And client A sends CONTROL_PARAM(motion.axis.1.speed = F32 0.5) for OSC over UDP at 10.0.0.9:8000
      And 10.0.0.9:8000 gets the OSC message /axis/1 with float32 0.5
      When client A disconnects
      Then 10.0.0.9:8000 gets only these OSC messages, in this order
        | message                  |
        | /axis/1 with float32 0.5 |
      When client B sends CONTROL_PARAM(motion.axis.1.speed = F32 0.75) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /axis/1 with float32 0.75

    @F-26
    Scenario: Cues are never arbitrated
      When client A sends CONTROL_CUE(motion.cue.1 START) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /motion/cue/1/START
      When client B sends CONTROL_CUE(motion.cue.1 STOP) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /motion/cue/1/STOP
