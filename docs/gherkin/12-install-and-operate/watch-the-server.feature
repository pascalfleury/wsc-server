# Sources: FUNCTIONAL.org F-70, F-83, CONFIG.org "Node map", "Metrics";
# src/app/info.cc, src/metrics/metrics.cc
Feature: Watch the running server
  The tree "info" says what the server is and does.

  Rule: Information

    @F-70
    Scenario Outline: Parts of the tree
      When a client reads "/api/v1/info/<path>"
      Then it gets <content>

      Examples:
        | path       | content                                                                                     |
        | server     | id, name, version, port, api_port, generation, started and last_restart                     |
        | config     | pending_restart and api_restart                                                             |
        | interfaces | each network interface with name, address, netmask and whether it is used                   |
        | sessions   | each session with transport, peer and since                                                 |
        | usb_dmx    | the USB interfaces with their kind, state and ports, and warnings about their identity      |
        | midi       | the devices, and the ports of both directions with the configured numbers                   |
        | artnet     | the nodes and the broadcast addresses                                                       |
        | dmx512     | the USB DMX interfaces in the common form                                                   |
        | osc        | the OSC devices                                                                             |
        | sacn       | the sACN sources                                                                            |
        | rdm        | the server's UID, the Broker, and the RDM devices with last_seen                            |
        | placement  | what this server reaches                                                                    |
        | peers      | what its peers reach                                                                        |
        | metrics    | the counters                                                                                |

    @F-70
    Scenario: Sessions
      Given a client is connected over WebRTC since 20:15 UTC
      Then its entry has "transport": "webrtc", its address as "peer" and the time in UTC as "since"

    Scenario Outline: States of a USB interface and of its ports
      Then <thing> can have the state "<state>"

      Examples:
        | thing        | state      |
        | an interface | present    |
        | an interface | probing    |
        | an interface | gone       |
        | an interface | no_access  |
        | a port       | unassigned |
        | a port       | ready      |
        | a port       | offline    |
        | a port       | error      |

  Rule: Counters

    @F-83
    Scenario: Two counts
      Then "/info/metrics" has each counter under "since_start" and under "since_restart"
      And a restart sets only the second to 0

    @F-83
    Scenario Outline: What is counted
      Then "<path>" counts <what>

      Examples:
        | path                                             | what                                                    |
        | frame_pool/exhausted                             | packets that were refused for lack of memory            |
        | outputs/{output}/applied                         | packets that the output took                            |
        | outputs/{output}/rejected                        | packets that it answered with an error                  |
        | outputs/{output}/send_errors                     | messages that could not be sent                         |
        | outputs/{output}/streams/{to}/{universe}/updates | updates of a stream                                     |
        | outputs/{output}/streams/{to}/{universe}/sent    | frames that were sent, repeats included                 |
        | outputs/{output}/streams/{to}/{universe}/repeats | frames that were sent again to keep the stream alive    |
        | outputs/{output}/streams/{to}/{universe}/coalesced | updates that a newer one replaced before it was sent  |
        | outputs/osc/params                               | OSC parameters, all together                            |
        | outputs/osc/cues/sent                            | OSC cues                                                |
        | outputs/midi/params                              | MIDI parameters, all together                           |
        | outputs/midi/cues/sent                           | MIDI cues                                               |
        | outputs/midi/timecode/sent                       | MIDI timecode messages                                  |
        | outputs/artnet/timecode/sent                     | Art-Net timecode messages                               |
        | outputs/rdm/sent                                 | RDM requests                                            |
        | outputs/rdm/retries                              | RDM requests that were sent again                       |
        | outputs/rdm/no_answer                            | RDM requests without an answer                          |
        | outputs/rdm/busy                                 | RDM requests that ended with BUSY                       |
        | outputs/wsc/sent                                 | packets for the next hop and peers                      |
        | outputs/wsc/replies                              | their replies                                           |
        | outputs/wsc/dropped                              | packets that could not be passed on                     |
        | feedback/received                                | messages from devices                                   |
        | feedback/events/sent                             | events that went to sessions                            |
        | feedback/params                                  | values that went to sessions                            |
        | feedback/dropped                                 | feedback that a slow session did not get                |

    @F-83 @D-48
    Scenario: Many streams
      Given "/limits/stream_counters" streams have counters of their own
      Then further streams are counted together under "other"

    @F-83
    Scenario: A stream that ended
      Then its counters stay until the program ends
