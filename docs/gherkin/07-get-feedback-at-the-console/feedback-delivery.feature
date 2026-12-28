# Sources: FUNCTIONAL.org F-40, F-41, F-44, DATAPATH.org "Feedback",
# CONFIG.org, D-05, D-13; src/feedback/feedback_router.cc,
# libwsc_server/session.cc, src/app/app.cc
Feature: Feedback reaches the consoles
  What devices say is translated to JSON and sent to the WSC sessions without
  being asked for.

  Rule: Form of a feedback message

    @F-41 @D-13
    Scenario: An unsolicited STATE_ANSWER
      It has the query id 0 and the status SUCCESS. Its format is JSON: one
      object with the key "source".

      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends the OSC message /a to port 9001
      Then client A gets feedback whose payload is 00000000 00 01 002E and the text {"from":"10.0.0.9","path":"/a","source":"osc"}

    @F-40 @F-41
    Scenario Outline: The source "<source>" tells <what>
      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When <event>
      Then client A gets feedback with the source "<source>"

      Examples:
        | source | what                                      | event                                                     |
        | osc    | an OSC message                            | a device sends the OSC message /a to port 9001            |
        | artnet | a change in the list of Art-Net nodes     | an Art-Net node starts that plays the Port-Addresses 5    |
        | sacn   | a change in the list of sACN sources      | an sACN source announces the universes 1, 7               |

    @F-40 @F-41 @unit
    Scenario Outline: The source "<source>", in the C++ tests, tells <what>
      Then feedback with the source "<source>" tells <what>

      Examples:
        | source | what                                                             |
        | midi   | a MIDI message, or a change in the list of MIDI devices          |
        | rdm    | a changed parameter, or a change in the list of RDM devices      |
        | dmx512 | a change in the list of USB DMX interfaces                       |

    @F-41 @F-53
    Scenario: A device is added, changes and goes
      The message has the source, the "id" of the device and its whole entry
      as "value". The "value" is null when the device is gone.

      Given the setting "/outputs/artnet/poll_interval" is 1000
      And client A is connected
      When an Art-Net node starts that plays the Port-Addresses 5
      Then client A gets the only entry of "/info/artnet/devices" as feedback, with the name "Gherkin node"
      When the node changes its name to "Dimmer left"
      Then client A gets the only entry of "/info/artnet/devices" as feedback, with the name "Dimmer left"
      When the node falls silent
      Then client A gets the feedback {"source": "artnet", "id": "10.0.0.9/1", "value": null}

  Rule: Who gets it

    @F-41
    Scenario: Everybody, unless a route says otherwise
      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      And client B is connected
      When a device sends the OSC message /a to port 9001
      Then client A gets the feedback {"source": "osc", "from": "10.0.0.9", "path": "/a"}
      And client B gets the feedback {"source": "osc", "from": "10.0.0.9", "path": "/a"}

    @F-41
    Scenario Outline: The first route that matches decides: <message>
      The first route is for one address, the second for the rest of OSC, and
      there is none for other sources.

      Given the setting "/feedback/routes" is [{"source": "osc", "address": "lighting.cue.INDEX", "sessions": ["10.0.0.9"]}, {"source": "osc", "sessions": []}]
      And the setting "/inputs/osc/port" is 9001
      And client A is connected
      And client B is connected from 10.1.0.9
      When <event>
      Then client A gets <a>
      And client B gets <b>

      Examples:
        | message                 | event                                                                  | a           | b           |
        | for lighting.cue.42     | a device sends the OSC message /lighting/cue/42/START to port 9001     | feedback with the source "osc" | no feedback |
        | for audio.cue.1         | a device sends the OSC message /audio/cue/1/START to port 9001         | no feedback | no feedback |
        | without a WSC address   | a device sends the OSC message /mixer/go to port 9001                  | no feedback | no feedback |
        | of another source       | an Art-Net node starts that plays the Port-Addresses 5                 | feedback with the source "artnet" | feedback with the source "artnet" |

    @F-41
    Scenario Outline: The same console as IPv4 and IPv6: <session>
      Given the setting "/feedback/routes" is [{"sessions": ["<session>"]}]
      And the setting "/inputs/osc/port" is 9001
      And client A is connected
      And client B is connected from 10.1.0.9
      When a device sends the OSC message /a to port 9001
      Then client A gets feedback with the source "osc"
      And client B gets no feedback

      Examples:
        | session         |
        | 10.0.0.9        |
        | ::ffff:10.0.0.9 |

    @F-41 @F-71
    Scenario Outline: A route is refused: <fault>
      When a client sets "/feedback/routes" to [<route>]
      Then the change is refused with the code <code>

      Examples:
        | fault                                         | code                 | route                                              |
        | a source that is no feedback source           | enum                 | {"source": "ndi", "sessions": []}                  |
        | an address that does not begin with a domain  | bad_address          | {"address": "cue.INDEX", "sessions": []}           |
        | a session that is no IP address               | bad_session          | {"sessions": ["desk"]}                             |
        | no sessions                                   | required             | {"source": "osc"}                                  |
        | an unknown key                                | additionalProperties | {"sessions": [], "port": 1}                        |

    Scenario: Size of the table
      Then the schema of "/feedback/routes" has "/maxItems" with the value 1024
      And the schema of "/feedback/routes" has "/items/properties/sessions/maxItems" with the value 256

  Rule: A slow console is not flooded

    @F-44
    Scenario: Values
      A session gets a value at most every 10 milliseconds, and always the
      latest one.

      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends the values 1 to 2000 of the OSC message /fader to port 9001, 1000 a second
      Then client A gets the value 2000 of /fader last
      And client A got 60 to 101 values a second

    @F-44
    Scenario: Events
      A session gets all of them in order.

      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When a device sends the OSC cues 1 to 300 to port 9001, 1000 a second
      Then client A gets the OSC cues 1 to 300 as feedback, in this order

    @F-44 @D-48
    Scenario: A console does not keep up
      Its feedback waits in the server, up to "/limits/feedback_events" events.
      Further ones are dropped and counted. Other sessions are not delayed.

      Given the setting "/inputs/osc/port" is 9001
      And the setting "/limits/feedback_events" is 100
      And client A is connected
      And client B is connected
      When client B stops reading
      And a device sends the OSC cues 1 to 3000 to port 9001, 1000 a second, with a text of 6000 characters
      Then client A gets the OSC cues 1 to 3000 as feedback, in this order
      And "/info/metrics/since_start/feedback/dropped" is at least 1
      When client B reads again
      Then client B gets fewer than 3000 OSC cues as feedback, in order

    @F-44 @D-48
    Scenario: More values than the limit
      The limit counts for each session.

      Given the setting "/inputs/osc/port" is 9001
      And the setting "/limits/feedback_params" is 3
      And client A is connected
      When a device sends to port 9001 an OSC bundle with
        | message                      |
        | /mixer/1/fader with int32 1  |
        | /mixer/2/fader with int32 2  |
        | /mixer/3/fader with int32 3  |
        | /mixer/4/fader with int32 4  |
      Then client A gets feedback 3 times
      And "/info/metrics/since_start/feedback/dropped" is at least 1

    @F-44 @D-48 @unit
    Scenario: Too much feedback at once
      Given "/limits/feedback_queue" messages wait to be handed to the sessions
      Then further ones are dropped and "/feedback/dropped" counts them
