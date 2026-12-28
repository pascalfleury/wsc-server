# Sources: CONFIG.org "Limits", D-48; src/app/settings.h
@D-48
Feature: Limits that the operator can change
  Anybody on the network can send to the server. Limits keep it from holding
  more than it should.

  Scenario Outline: The limit <limit>: <what>
    Then "/limits/<limit>" is <default>
    When a client sets "/limits/<limit>" to <least>
    Then the change is accepted
    When a client sets "/limits/<limit>" to one less than <least>
    Then the change is refused with the code minimum
    When a client sets "/limits/<limit>" to <most>
    Then the change is accepted
    And "/limits/<limit>" does not wait for a restart
    When a client sets "/limits/<limit>" to one more than <most>
    Then the change is refused with the code maximum

    Examples:
      | limit              | default | least | most    | what                                                                       |
      | connections        | 256     | 1     | 4096    | WebSockets and peer connections at once                                    |
      | idle_s             | 10      | 1     | 3600    | the seconds that a connection without a session stays open                 |
      | next_hop_silence_s | 5       | 1     | 600     | the seconds that the next hop or a peer may be silent                      |
      | osc_path_bytes     | 256     | 16    | 8192    | the longest OSC path that is taken as feedback                             |
      | streams            | 1024    | 1     | 65536   | the streams of the sACN and Art-Net outputs, and the OSC parameters, each  |
      | rdm_devices        | 4096    | 1     | 65536   | the RDM devices from Art-Net gateways, and those from RDMnet               |
      | stream_counters    | 4096    | 1     | 1048576 | the streams with counters of their own                                     |
      | artnet_nodes       | 1024    | 1     | 65536   | the Art-Net nodes that are remembered                                      |
      | mdns_services      | 64      | 1     | 4096    | the services that each mDNS search remembers                               |
      | universe_sources   | 8       | 1     | 256     | the sources of each universe of the sACN, Art-Net and USB DMX outputs      |
      | sacn_sources       | 16      | 1     | 1024    | the sACN sources of each input universe                                    |
      | sacn_discovered    | 256     | 1     | 4096    | the sACN sources in the device list                                        |
      | feedback_events    | 1024    | 1     | 65536   | the events that wait for each session                                      |
      | feedback_params    | 4096    | 1     | 65536   | the values that are kept for each session                                  |
      | feedback_queue     | 4096    | 1     | 65536   | the feedback messages that wait to be handed out                           |
      | rdmnet_commands    | 4096    | 1     | 65536   | the RDMnet requests that wait for an answer                                |

  Scenario: The number of streams of an output
    Given the setting "/limits/streams" is 2
    When client A sends sACN universe 1 by multicast with level 100
    And client A sends sACN universe 2 by multicast with level 100
    Then client A gets STATE_ERROR(CONFIG_ERROR) when it sends sACN universe 3 by multicast with level 100
    When a client sets "/limits/streams" to 3
    And client A sends sACN universe 3 by multicast with level 100
    Then sACN universe 3 by multicast gets level 100

  Scenario: A limit applies at once, and a lower one throws nothing out
    Given 10 more WSC clients are connected
    When a client sets "/limits/connections" to 5
    Then the 10 more WSC clients are still connected
    And no other WSC client can connect
    When 5 of these WSC clients disconnect
    Then no other WSC client can connect
    When 1 of these WSC clients disconnects
    Then one more WSC client can connect
