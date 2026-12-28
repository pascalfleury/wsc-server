# Sources: ARCHITECTURE.org, ADAPTERS.org "Next hop and peer links",
# CONFIG.org, D-46; src/outputs/wsc/wsc_link.cc, src/routing/router.cc,
# src/app/app.cc
Feature: A next hop for what this server cannot output
  Servers can be chained. What a server has no output for goes on to another
  server, over normal WSC sessions. "The server" is server A, at 10.0.0.1.

  Rule: What goes to the next hop

    @D-46
    Scenario Outline: To an address in a network of the server: <output>
      Given the setting "/outputs/wsc/next" is "ws://10.0.0.2:4515"
      And server B is there too
      When client A sends <output> with level 100
      Then <output> gets level 100 from server A
      And server B sends nothing to <output>

      Examples:
        | output                                  |
        | sACN universe 5 by multicast            |
        | sACN universe 5 to 10.0.0.9:5568        |
        | Art-Net Port-Address 5 by broadcast     |

    @D-46
    Scenario Outline: To an address outside of the networks of the server: <output>
      Given the setting "/outputs/wsc/next" is "ws://10.0.0.2:4515"
      And server B is there too
      And the adapter net1 of the server's computer is missing
      When client A sends <output> with level 100
      Then <output> gets level 100 from server B
      And server A sends nothing to <output>

      Examples:
        | output                                  |
        | sACN universe 5 to 10.1.0.9:5568        |
        | Art-Net Port-Address 5 to 10.1.0.9:6454 |

    @D-46
    Scenario: An output that is off
      Given the setting "/outputs/wsc/next" is "ws://10.0.0.2:4515"
      And the setting "/outputs/artnet/enabled" is false
      And server B is there too
      When client A sends Art-Net Port-Address 5 by broadcast with level 100
      Then Art-Net Port-Address 5 by broadcast gets level 100 from server B

    @D-46
    Scenario Outline: What the server has no output for: <what>
      Given the server has a next hop
      When client A sends <packet>
      Then the next hop gets <type>

      Examples:
        | what                                  | packet                                                                  | type            |
        | a protocol without an output          | CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000       | CONTROL_CUE     |
        | a universe that no USB port plays     | STREAM_CHANNELS(universe 5, level 100) for DMX512 over USB              | STREAM_CHANNELS |
        | a MIDI port that is not configured    | CONTROL_CUE(audio.cue.1 START) for MIDI over SERIAL at port 3           | CONTROL_CUE     |

    @D-46
    Scenario: No next hop
      The server sends it itself, by the routes of the operating system.

      Given the adapter net1 of the server's computer is missing
      When client A sends STREAM_CHANNELS(universe 5, level 100) for SACN over UDP at 10.1.0.9:5568 with ACK = 1
      Then client A gets STATE_ANSWER(SUCCESS)
      And "/info/metrics/since_start/outputs/sacn/send_errors" is at least 1

    @D-46
    Scenario: Queries go on too
      Given the setting "/outputs/wsc/next" is "ws://10.0.0.2:4515"
      And the setting "/outputs/artnet/enabled" is false
      And server B is there too
      And an Art-Net node that plays the Port-Addresses 5
      And "/info/artnet/devices" of server B has 1 entries
      When client A sends STATE_QUERY(DISCOVER) for ARTNET over UDP
      Then client A gets STATE_ANSWER(SUCCESS) with 1 entries

  Rule: Sources stay apart

    @D-46 @F-26
    Scenario: One session for each source
      Server B merges them as two sources with their priorities.

      Given the setting "/outputs/wsc/next" is "ws://10.0.0.2:4515"
      And the setting "/outputs/artnet/enabled" is false
      And server B is there too
      When client A sends Art-Net Port-Address 5 by broadcast with level 100 and the priority 150
      Then Art-Net Port-Address 5 by broadcast gets level 100 from server B
      When client B sends Art-Net Port-Address 5 by broadcast with level 200 and the priority 100
      Then "/info/sessions" of server B has 2 entries
      And Art-Net Port-Address 5 by broadcast stays at level 100

    @D-46 @F-28
    Scenario: A client leaves
      Its session with server B closes. Server B applies its rules for lost
      sources.

      Given the setting "/outputs/wsc/next" is "ws://10.0.0.2:4515"
      And the setting "/outputs/artnet/enabled" is false
      And server B has the setting "/outputs/artnet/loss_action" with the value "release"
      When client A sends Art-Net Port-Address 5 by broadcast with level 100
      Then Art-Net Port-Address 5 by broadcast gets level 100 from server B
      When client A disconnects
      Then "/info/sessions" of server B has 0 entries
      And nothing more is sent to Art-Net Port-Address 5 by broadcast

  Rule: Replies come back

    @D-46 @F-16
    Scenario Outline: The next hop replies <reply>
      Given the server has a next hop
      And the next hop replies <reply>
      When client A sends <packet>
      Then client A gets <reply> for the id 77

      Examples:
        | reply                                     | packet                                                                                      |
        | STATE_ANSWER(SUCCESS)                     | CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1 and ID = 77 |
        | STATE_ANSWER(NOT_FOUND) with the data [7] | STATE_QUERY(DISCOVER) for OSC over TCP with ID = 77                                        |
        | STATE_ERROR(CONFIG_ERROR) with the text "no such device" | CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1 and ID = 77 |

    @D-46 @F-15
    Scenario Outline: The next hop is not there: <packet>
      Without ACK the packet is dropped without an answer.

      Given the setting "/outputs/wsc/next" is "ws://10.0.0.8:4515"
      When client A sends <packet>
      Then client A gets <answer>

      Examples:
        | packet                                                                                 | answer                |
        | CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1      | STATE_ERROR(NO_ROUTE) |
        | STATE_QUERY(DISCOVER) for OSC over TCP                                                | STATE_ERROR(NO_ROUTE) |
        | CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000                   | no answer             |

    @D-46 @F-15
    Scenario: The next hop is silent
      Its keepalives are not answered for "/limits/next_hop_silence_s".

      Given the setting "/limits/next_hop_silence_s" is 2
      And the server has a next hop
      And the next hop answers nothing
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1
      Then client A gets STATE_ERROR(NO_ROUTE) with the text "the next hop went silent"

    @D-46 @F-15
    Scenario: The next hop reads too slowly
      Given the setting "/limits/next_hop_silence_s" is 60
      And the server has a next hop
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000
      Then the next hop gets CONTROL_CUE
      When the next hop stops reading
      And client A sends 20000 times STREAM_CHANNELS(universe 5, 512 channels from 1) for DMX512 over USB
      And client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1
      Then client A gets STATE_ERROR(NO_ROUTE) with the text "next hop too slow"

    @D-46 @F-15
    Scenario: Too many packets wait for the connection
      At most 256 wait.

      Given the server has a next hop
      And the next hop takes connections, but does not open the WebSocket
      When client A sends 256 times CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000
      And client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1
      Then client A gets STATE_ERROR(NO_ROUTE) with the text "next hop not connected"

    @D-46
    Scenario: No reply in time
      Given the server has a next hop
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1
      Then client A gets STATE_ERROR(NO_ROUTE) with the text "no reply from the next hop" 5 to 6.5 seconds later

    @D-46 @F-41
    Scenario: Feedback of the next hop goes nowhere
      Given the server has a next hop
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000
      Then the next hop gets CONTROL_CUE
      When the next hop sends feedback
      Then client A gets no feedback

  Rule: The connection

    @D-46
    Scenario: It opens with the first packet
      Given the server has a next hop
      And the server runs
      And nothing changes for 2 seconds
      Then the next hop has had 0 connections
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000
      Then the next hop gets CONTROL_CUE
      And the next hop has had 1 connections
      And the path of the connection to the next hop is "/ws?via=" and the server's ID

    @D-46
    Scenario: Keepalive
      A session that sent nothing for 1 second sends STATE_QUERY(KEEPALIVE).

      Given the server has a next hop
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000
      And nothing changes for 6 seconds
      Then the next hop got a keepalive every 1 to 2 seconds

    @D-46
    Scenario: The next hop is away
      A packet opens the connection again, after 1 second at the earliest.
      After each failure the pause doubles, up to 30 seconds.

      Given the server has a next hop
      And the next hop refuses all connections
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 again and again, for 9 seconds
      Then the server tried to connect to the next hop with pauses of 1, 2, 4 seconds

    @F-83
    Scenario: Counters
      Given the server has a next hop
      And the next hop replies STATE_ANSWER(SUCCESS)
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1
      Then client A gets STATE_ANSWER(SUCCESS)
      And "/info/metrics/since_start/outputs/wsc/sent" is at least 1
      And "/info/metrics/since_start/outputs/wsc/replies" is at least 1
      When the next hop refuses all connections
      And nothing changes for 1 seconds
      And client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000
      Then "/info/metrics/since_start/outputs/wsc/dropped" is at least 1

  Rule: No packet goes in circles

    @D-46
    Scenario: Two servers that are each other's next hop
      Given the setting "/outputs/wsc/next" is "ws://10.0.0.2:4515"
      And server B has the setting "/outputs/wsc/next" with the value "ws://10.0.0.1:4515"
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1
      Then client A gets STATE_ERROR(NO_ROUTE) with the text "loop"

    @D-46
    Scenario Outline: A packet that has passed <count> servers
      Given the server has a next hop
      And the next hop replies STATE_ANSWER(SUCCESS)
      And client A is a server whose packets have passed <count> servers
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over TCP at 10.0.0.9:8000 with ACK = 1
      Then client A gets <answer>

      Examples:
        | count | answer                                       |
        | 16    | STATE_ANSWER(SUCCESS)                        |
        | 17    | STATE_ERROR(NO_ROUTE) with the text "loop"   |

  Rule: Settings

    @D-46 @F-71
    Scenario Outline: The next hop "<next>" is accepted
      When a client sets "/outputs/wsc/next" to "<next>"
      Then the change is accepted

      Examples:
        | next               |
        |                    |
        | ws://b:4515        |
        | ws://10.0.0.2:4515 |

    @D-46 @F-71
    Scenario Outline: The next hop "<next>" is refused
      When a client sets "/outputs/wsc/next" to "<next>"
      Then the change is refused with the code <code>

      Examples:
        | next          | code        |
        | http://b:4515 | pattern     |
        | ws://b        | bad_address |

    Scenario: Many sACN input routes
      Each route needs a session with the next hop.

      Given the setting "/outputs/wsc/next" is "ws://10.0.0.2:4515"
      And the setting "/limits/connections" is 2
      And the setting "/inputs/sacn/routes" is ["1:5", "2:6"]
      When the server runs
      Then the log says "2 sACN input routes can need as many connections to the next hop"
