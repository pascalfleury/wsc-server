# Sources: CONFIG.org "Limits", D-48; src/app/settings.h
@D-48
Feature: Limits that the operator can change
  Anybody on the network can send to the server. Limits keep it from holding
  more than it should.

  Scenario Outline: Limits
    Then "/limits/<limit>" starts as <default> and can be <range>
    And it caps <what>

    Examples:
      | limit              | default | range        | what                                                                       |
      | connections        | 256     | 1 to 4096    | WebSockets and peer connections at once                                    |
      | idle_s             | 10      | 1 to 3600    | the seconds that a connection without a session stays open                 |
      | next_hop_silence_s | 5       | 1 to 600     | the seconds that the next hop or a peer may be silent                      |
      | osc_path_bytes     | 256     | 16 to 8192   | the longest OSC path that is taken as feedback                             |
      | streams            | 1024    | 1 to 65536   | the streams of the sACN and Art-Net outputs, and the OSC parameters, each  |
      | rdm_devices        | 4096    | 1 to 65536   | the RDM devices from Art-Net gateways, and those from RDMnet               |
      | stream_counters    | 4096    | 1 to 1048576 | the streams with counters of their own                                     |
      | artnet_nodes       | 1024    | 1 to 65536   | the Art-Net nodes that are remembered                                      |
      | mdns_services      | 64      | 1 to 4096    | the services that each mDNS search remembers                               |
      | universe_sources   | 8       | 1 to 256     | the sources of each universe of the sACN, Art-Net and USB DMX outputs      |
      | sacn_sources       | 16      | 1 to 1024    | the sACN sources of each input universe                                    |
      | sacn_discovered    | 256     | 1 to 4096    | the sACN sources in the device list                                        |
      | feedback_events    | 1024    | 1 to 65536   | the events that wait for each session                                      |
      | feedback_params    | 4096    | 1 to 65536   | the values that are kept for each session                                  |
      | feedback_queue     | 4096    | 1 to 65536   | the feedback messages that wait to be handed out                           |
      | rdmnet_commands    | 4096    | 1 to 65536   | the RDMnet requests that wait for an answer                                |

  Scenario: A limit applies at once
    When a client changes a limit
    Then it counts from now on, without a restart

  Scenario: A lower limit throws nothing out
    Given 100 connections are open
    When a client sets "/limits/connections" to 50
    Then the 100 connections stay open
    But no new one is accepted until fewer than 50 are open
