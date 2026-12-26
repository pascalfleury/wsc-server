# Sources: FUNCTIONAL.org F-40, F-41, F-44, DATAPATH.org "Feedback",
# CONFIG.org, D-05, D-13; src/feedback/feedback_router.cc,
# libwsc_server/session.cc, src/app/app.cc
Feature: Feedback reaches the consoles
  What devices say is translated to JSON and sent to the WSC sessions without
  being asked for.

  Rule: Form of a feedback message

    @F-41 @D-13
    Scenario: An unsolicited STATE_ANSWER
      When the server sends feedback to a session
      Then it is a STATE_ANSWER with the query id 0, the status SUCCESS and the format JSON
      And its data is one JSON object with the key "source"

    @F-40 @F-41
    Scenario Outline: Sources
      Then feedback with the source "<source>" tells <what>

      Examples:
        | source | what                                                             |
        | midi   | a MIDI message, or a change in the list of MIDI devices          |
        | osc    | an OSC message, or a change in the list of OSC devices           |
        | rdm    | a changed parameter, or a change in the list of RDM devices      |
        | artnet | a change in the list of Art-Net nodes                            |
        | sacn   | a change in the list of sACN sources                             |
        | dmx512 | a change in the list of USB DMX interfaces                       |

    @F-41 @F-53
    Scenario: A device was added or has changed
      When a device appears in a list or its entry changes
      Then the message has the source, the "id" of the device and its whole entry as "value"

    @F-41 @F-53
    Scenario: A device is gone
      When a device leaves a list
      Then the message has the source, the "id" and the "value" null

  Rule: Who gets it

    @F-41
    Scenario: Everybody, unless a route says otherwise
      Given "/feedback/routes" is empty
      Then every connected session gets all feedback

    @F-41
    Scenario Outline: The first route that matches decides
      Given the routes
        """
        [{"source": "midi", "address": "lighting.cue.INDEX", "sessions": ["10.0.0.5"]},
         {"source": "midi", "sessions": []}]
        """
      When <message> arrives
      Then it goes to <receivers>

      Examples:
        | message                                   | receivers                   |
        | MIDI feedback for "lighting.cue.42"       | the sessions from 10.0.0.5  |
        | MIDI feedback for "audio.cue.1"           | nobody                      |
        | MIDI feedback without a WSC address       | nobody                      |
        | OSC feedback                              | every session               |

    @F-41
    Scenario: IPv4 and IPv6
      Given a route for the session "10.0.0.5"
      Then it also matches a client that connects as "::ffff:10.0.0.5"

    @F-41 @F-71
    Scenario Outline: Routes that are refused
      When a client saves a route with <fault>
      Then the change is refused with the code <code>

      Examples:
        | fault                                              | code                 |
        | a source that is no feedback source                | enum                 |
        | an address that does not begin with a domain       | bad_address          |
        | a session that is no IP address                    | bad_session          |
        | no sessions                                        | required             |
        | an unknown key                                     | additionalProperties |

    Scenario: Size of the table
      Then there are at most 1024 routes with at most 256 sessions each

  Rule: A slow console is not flooded

    @F-44
    Scenario: Values
      When a device changes a value 1000 times a second
      Then each session gets it at most every 10 milliseconds
      And always the latest value

    @F-44
    Scenario: Events
      When a device sends events such as cues and notes
      Then each session gets all of them in order

    @F-44
    Scenario: The console does not keep up
      Given a session with 16 KiB or more waiting to be sent
      Then its feedback waits in the server, which looks again every 20 milliseconds
      And other sessions are not delayed

    @F-44 @D-48
    Scenario Outline: Limits
      Given <situation>
      Then further ones are dropped and "/feedback/dropped" counts them

      Examples:
        | situation                                                                    |
        | "/limits/feedback_events" events wait for one session                        |
        | "/limits/feedback_params" different values are kept for one session          |
        | "/limits/feedback_queue" messages wait to be handed to the sessions          |
