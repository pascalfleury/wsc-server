# Sources: FUNCTIONAL.org F-70, F-83, CONFIG.org "Node map", "Metrics";
# src/app/info.cc, src/metrics/metrics.cc
Feature: Watch the running server
  The tree "info" says what the server is and does.

  Rule: Information

    @F-70
    Scenario: Parts of the tree
      Then "/info" has the keys ["artnet", "config", "dmx512", "interfaces", "metrics", "midi", "osc", "peers", "placement", "rdm", "sacn", "server", "sessions", "usb_dmx"]

    @F-70
    Scenario Outline: Contents of "<path>": <what>
      The lists of devices are in the folder 09, "placement" and "peers" in the
      folder 10, "config" in the folder 11.

      Then "<path>" has the keys <keys>

      Examples:
        | path          | what                                              | keys                                                                                             |
        | /info/server  | the program                                       | ["api_port", "generation", "id", "last_restart", "name", "port", "started", "version"]           |
        | /info/config  | what waits for a restart                          | ["api_restart", "pending_restart"]                                                               |
        | /info/usb_dmx | interfaces, and warnings about their identity     | ["devices", "warnings"]                                                                          |
        | /info/midi    | the devices, and the ports with their numbers     | ["devices", "inputs", "outputs"]                                                                 |
        | /info/artnet  | the nodes and the broadcast addresses             | ["broadcast", "devices"]                                                                         |
        | /info/rdm     | the server's UID, the Broker and the devices      | ["devices", "rdmnet_broker", "uid"]                                                              |

    @F-70
    Scenario: Network interfaces
      Given the setting "/server/interfaces" is ["net0"]
      Then "/info/interfaces" is [{"name": "net0", "address": "10.0.0.1", "netmask": "255.255.255.0", "used": true}, {"name": "net1", "address": "10.1.0.1", "netmask": "255.255.255.0", "used": false}]
      And "/info/artnet/broadcast" is ["10.0.0.255"]

    @F-70
    Scenario: Sessions
      The times are in UTC.

      Given client A is connected
      Then "/info/sessions" has a session over websocket from 10.0.0.9 that began now
      When client A disconnects
      Then "/info/sessions" is []

    @F-70 @unit
    Scenario: A session over WebRTC
      Then its entry has "transport": "webrtc"

    @F-70 @unit
    Scenario Outline: <thing> can have the state "<state>"
      Then <thing> can have the state "<state>"

      Examples:
        | thing             | state      |
        | a USB interface   | present    |
        | a USB interface   | probing    |
        | a USB interface   | gone       |
        | a USB interface   | no_access  |
        | a port of it      | unassigned |
        | a port of it      | ready      |
        | a port of it      | offline    |
        | a port of it      | error      |

  Rule: Counters

    @F-83
    Scenario: Counters since the start and since the last restart
      A restart sets only the second to 0.

      Given client A sends sACN universe 5 by multicast with level 100
      And "/info/metrics/since_start/outputs/sacn/applied" is 1
      And "/info/metrics/since_restart/outputs/sacn/applied" is 1
      When a client restarts the server
      Then "/info/metrics/since_start/outputs/sacn/applied" is 1
      And "/info/metrics/since_restart/outputs/sacn/applied" is 0

    @F-83
    Scenario: Counters of a stream
      "updates" counts what came for it, "sent" the frames that went out, with
      the repeats. Between two frames newer levels replace older ones, which
      "coalesced" counts.

      When client A sends sACN universe 5 by multicast with a new level each 0.005 seconds, for 2 seconds
      And nothing changes for 3 seconds
      Then in "/info/metrics/since_start/outputs/sacn/streams/239.255.0.5:5568/5" "sent" is "updates" less "coalesced", with the "repeats" added
      And "/info/metrics/since_start/outputs/sacn/streams/239.255.0.5:5568/5/coalesced" is at least 100
      And "/info/metrics/since_start/outputs/sacn/streams/239.255.0.5:5568/5/repeats" is at least 2
      And "/info/metrics/since_start/outputs/sacn/streams/239.255.0.5:5568/5/sent" is the number of packets that sACN universe 5 by multicast got

    @F-83
    Scenario Outline: "<counter>" counts <what>
      More counters are in the folders 07 (feedback), 08 (RDM) and 10 (next hop).

      When client A sends <packet>
      Then "/info/metrics/since_start/outputs/<counter>" is 1

      Examples:
        | counter              | what                                      | packet                                                                      |
        | sacn/applied         | what the output took                      | STREAM_CHANNELS(universe 5, level 100) for SACN over UDP with MC = 1        |
        | sacn/rejected        | what the output answered with an error    | STREAM_CHANNELS(universe 0, level 100) for SACN over UDP with MC = 1        |
        | osc/cues/sent        | OSC cues                                  | CONTROL_CUE(lighting.cue.1 START) for OSC over UDP at 10.0.0.9:8000         |
        | osc/params/sent      | OSC parameters, all together              | CONTROL_PARAM(audio.level = U8 1) for OSC over UDP at 10.0.0.9:8000         |
        | artnet/timecode/sent | Art-Net timecode                          | STREAM_TIMECODE(01:02:03:04 at 25) for ARTNET over UDP at 10.0.0.9:6454     |

    @F-83 @unit
    Scenario Outline: "<counter>" in the C++ tests counts <what>
      Then "<counter>" counts <what>

      Examples:
        | counter                    | what                                         |
        | frame_pool/exhausted       | packets that were refused for lack of memory |
        | outputs/midi/params        | MIDI parameters, all together                |
        | outputs/midi/cues/sent     | MIDI cues                                    |
        | outputs/midi/timecode/sent | MIDI timecode messages                       |

    @F-83 @D-48
    Scenario: Many streams
      Given the setting "/limits/stream_counters" is 2
      When client A sends sACN universe 1 by multicast with level 100
      And client A sends sACN universe 2 by multicast with level 100
      And client A sends sACN universe 3 by multicast with level 100
      And client A sends sACN universe 4 by multicast with level 100
      Then "/info/metrics/since_start/outputs/sacn/streams" counts the updates of 2 streams, and 2 updates under "other"

    @F-83
    Scenario: A stream that ended keeps its counters
      Given the setting "/outputs/sacn/loss_action" is "release"
      And client A sends sACN universe 5 by multicast with level 100
      When client A disconnects
      And nothing changes for 1 seconds
      Then "/info/metrics/since_start/outputs/sacn/streams/239.255.0.5:5568/5/updates" is 1
