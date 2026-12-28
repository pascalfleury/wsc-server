# Sources: ARCHITECTURE.org, ADAPTERS.org "Peers", CONFIG.org, D-46;
# src/peers/*, src/routing/router.cc, src/outputs/local_networks.cc
Feature: Peers share their outputs
  Servers on one network find each other. A client can talk to any of them and
  reach the networks and USB interfaces of all. "The server" is server A, at
  10.0.0.1; server B is at 10.0.0.2 and server C at 10.0.0.3.

  Rule: Servers know each other

    @D-46
    Scenario: Found over mDNS
      Given server B is there too
      And the computers have an mDNS service
      Then "/info/peers" has the placement of server B

    @D-46
    Scenario: Not searched for
      Given the setting "/outputs/wsc/find_peers" is false
      And server B is there too
      And the computers have an mDNS service
      And the server runs
      When nothing changes for 4 seconds
      Then "/info/peers" is []

    @D-46
    Scenario: Listed by hand
      Given the setting "/outputs/wsc/peers" is ["10.0.0.2:4516"]
      And server B is there too
      Then "/info/peers" has the placement of server B

    @D-46
    Scenario: The server reads the placement of a peer every second
      Given a peer that says {"id": "x", "port": 4600}
      And the server runs
      When nothing changes for 4 seconds
      Then the peer was asked every 0.9 to 1.3 seconds

    @D-46
    Scenario: What a placement says
      The enabled outputs, the networks, and the USB DMX interfaces ("dongles")
      with their universes.

      Given the setting "/outputs/artnet/enabled" is false
      Then "/info/placement" has the server's ID and {"port": 4515, "outputs": ["dmx512", "midi", "osc", "sacn"], "networks": [{"address": "10.0.0.1", "netmask": "255.255.255.0"}, {"address": "10.1.0.1", "netmask": "255.255.255.0"}], "dongles": []}

    @D-46
    Scenario Outline: No peer: <who>
      Given <peer>
      And nothing changes for 3 seconds
      Then "/info/peers" is []

      Examples:
        | who                                               | peer                                                          |
        | a server that does not answer                     | a peer that does not answer                                   |
        | a server that needs more than 2 seconds           | a peer that sends 1 byte each 0.5 seconds                     |
        | an answer of more than 1 MiB                      | a peer that says a placement of 1100000 bytes                 |
        | an answer that is no placement                    | a peer that says {"port": 4600}                               |
        | the server itself                                 | the setting "/outputs/wsc/peers" is ["10.0.0.1:4516"]         |
        | nobody                                            | the setting "/outputs/wsc/peers" is ["10.0.0.8:4516"]         |

    Scenario: The same server at several addresses is one peer
      Given the setting "/outputs/wsc/peers" is ["10.0.0.2:4516", "10.1.0.2:4516"]
      And server B is there too
      Then "/info/peers" has the placement of server B
      And "/info/peers" has 1 entries

    @D-46
    Scenario: A peer refuses the name
      Given a peer that answers with the status 403
      When the server runs
      Then the log says "add it to its /server/api_hosts"

    Scenario: Slow peers do not delay the others
      All are asked at the same time. One that does not answer costs 1 second.

      Given a peer that does not answer
      And a peer that does not answer
      And a peer that says {"id": "x", "port": 4600}
      And the server runs
      When nothing changes for 6 seconds
      Then the peer was asked every 1.9 to 2.4 seconds

    @D-46
    Scenario: mDNS stops on the server's computer
      The names that mDNS gave end in .local, and without it the computer does
      not find their addresses. The server goes on with the address where the
      peer answered last.

      Given the setting "/outputs/artnet/enabled" is false
      And server B is there too
      And the computers have an mDNS service
      And "/info/peers" has the placement of server B
      When the mDNS service of the server's computer stops
      And nothing changes for 4 seconds
      Then "/info/peers" has the placement of server B
      When client A sends Art-Net Port-Address 5 by broadcast with level 100
      Then Art-Net Port-Address 5 by broadcast gets level 100 from server B
      When server B stops
      Then "/info/peers" is []

    Scenario: A peer stops
      Given the setting "/outputs/wsc/peers" is ["10.0.0.2:4516"]
      And server B is there too
      And "/info/peers" has the placement of server B
      When server B stops
      Then "/info/peers" is []

  Rule: Which server outputs a packet

    @D-46
    Scenario: An address in a network of the server
      Given the setting "/outputs/wsc/peers" is ["10.0.0.2:4516"]
      And server B is there too
      And "/info/peers" has the placement of server B
      When client A sends sACN universe 5 to 10.0.0.9:5568 with level 100
      Then sACN universe 5 to 10.0.0.9:5568 gets level 100 from server A
      And server B sends nothing to sACN universe 5 to 10.0.0.9:5568

    @D-46
    Scenario Outline: An address in a network of the peers only: <output>
      If several peers have it, the one with the lowest ID sends.

      Given the adapter net1 of the server's computer is missing
      And the setting "/outputs/wsc/peers" is ["10.0.0.2:4516", "10.0.0.3:4516"]
      And server B has the ID 11111111-1111-4111-8111-111111111111
      And server C has the ID 22222222-2222-4222-8222-222222222222
      And "/info/peers" has 2 entries
      When client A sends <output> with level 100
      Then <output> gets level 100 from server B
      And server C sends nothing to <output>
      And server A sends nothing to <output>

      Examples:
        | output                                  |
        | sACN universe 5 to 10.1.0.9:5568        |
        | Art-Net Port-Address 5 to 10.1.0.9:6454 |

    @D-46
    Scenario: An address in the network of nobody goes to the next hop
      Given the server has a next hop
      And the setting "/outputs/wsc/peers" is ["10.0.0.2:4516"]
      And server B is there too
      And "/info/peers" has the placement of server B
      When client A sends CONTROL_CUE(lighting.cue.1 START) for OSC over UDP at 10.2.0.9:8000
      Then the next hop gets CONTROL_CUE

    @D-46
    Scenario Outline: The server sends it itself: <output>
      Also with a peer that has the same network.

      Given the setting "/outputs/wsc/peers" is ["10.0.0.2:4516"]
      And server B is there too
      And "/info/peers" has the placement of server B
      When client A sends <output> with level 100
      Then <output> gets level 100 from server A
      And server B sends nothing to <output>

      Examples:
        | output                              |
        | sACN universe 5 by multicast        |
        | Art-Net Port-Address 5 by broadcast |
        | sACN universe 5 to 239.1.2.3:5568   |

    @D-46 @unit
    Scenario Outline: The server sends to <address> itself
      Then the server sends to <address> itself

      Examples:
        | address         |
        | 127.0.0.1       |
        | 255.255.255.255 |

    @D-46
    Scenario: USB DMX universes go to every peer that plays them
      Given a peer with the USB DMX interface 0403:6001 that plays the universes 5, 6
      And a peer with the USB DMX interface 16c0:0483 that plays the universes 5
      And a peer with the USB DMX interface 0403:6001 that plays the universes 7
      And "/info/peers" has 3 entries
      When client A sends STREAM_CHANNELS(universe 5, level 100) for DMX512 over USB
      Then peer 1 gets STREAM_CHANNELS
      And peer 2 gets STREAM_CHANNELS
      And peer 3 gets nothing

    @D-46
    Scenario: A certain USB ID
      Given a peer with the USB DMX interface 0403:6001 that plays the universes 5, 6
      And a peer with the USB DMX interface 16c0:0483 that plays the universes 5
      And "/info/peers" has 2 entries
      When client A sends STREAM_CHANNELS(universe 5, level 100) for DMX512 over USB at 16c0:0483
      Then peer 2 gets STREAM_CHANNELS
      And peer 1 gets nothing

    @D-46
    Scenario: A port number means this server
      Given a peer with the USB DMX interface 0403:6001 that plays the universes 5, 6
      And "/info/peers" has 1 entries
      When client A sends STREAM_CHANNELS(universe 5, level 100) for DMX512 over SERIAL at port 0 with ACK = 1
      Then client A gets STATE_ERROR(NO_ROUTE)
      And peer 1 gets nothing

    @D-46
    Scenario: Peers come before the next hop
      Given the server has a next hop
      And a peer with the USB DMX interface 0403:6001 that plays the universes 5, 6
      And "/info/peers" has 1 entries
      When client A sends STREAM_CHANNELS(universe 5, level 100) for DMX512 over USB
      Then peer 1 gets STREAM_CHANNELS
      And the next hop gets nothing

    @D-46
    Scenario: One hop between peers
      What comes from a peer, the server outputs or refuses. It passes it to
      nobody.

      Given the server has a next hop
      And a peer with the USB DMX interface 0403:6001 that plays the universes 5, 6
      And client A is a peer of the server
      And "/info/peers" has 1 entries
      When client A sends STREAM_CHANNELS(universe 5, level 100) for DMX512 over USB with ACK = 1
      Then client A gets STATE_ERROR(NO_ROUTE)
      And peer 1 gets nothing
      And the next hop gets nothing

    @D-46
    Scenario Outline: One reply for a packet that goes to several servers: <first>, <second>
      It is the first error, if there is one.

      Given a peer with the USB DMX interface 0403:6001 that plays the universes 5, 6
      And a peer with the USB DMX interface 16c0:0483 that plays the universes 5
      And peer 1 replies <first>
      And peer 2 replies <second>
      And "/info/peers" has 2 entries
      When client A sends STREAM_CHANNELS(universe 5, level 100) for DMX512 over USB with ACK = 1
      Then client A gets <answer>
      And client A gets no answer

      Examples:
        | first                     | second                    | answer                    |
        | STATE_ANSWER(SUCCESS)     | STATE_ANSWER(SUCCESS)     | STATE_ANSWER(SUCCESS)     |
        | STATE_ANSWER(SUCCESS)     | STATE_ERROR(CONFIG_ERROR) | STATE_ERROR(CONFIG_ERROR) |
        | STATE_ERROR(CONFIG_ERROR) | STATE_ANSWER(SUCCESS)     | STATE_ERROR(CONFIG_ERROR) |

    @D-46 @not_built
    Scenario Outline: Devices that peers do not share: <device>
      PLAN.org has it in phase 11.

      When a client sends to <device> of a peer
      Then no peer gets it

      Examples:
        | device        |
        | an RDM device |
        | a MIDI port   |
