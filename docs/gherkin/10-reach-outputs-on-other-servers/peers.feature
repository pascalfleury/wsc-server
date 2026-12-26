# Sources: ARCHITECTURE.org, ADAPTERS.org "Peers", CONFIG.org, D-46;
# src/peers/*, src/routing/router.cc, src/outputs/local_networks.cc
Feature: Peers share their outputs
  Servers on one network find each other. A client can talk to any of them and
  reach the networks and USB interfaces of all.

  Rule: Servers know each other

    @D-46
    Scenario: Found over mDNS
      Given "/outputs/wsc/find_peers" is true
      When another server is announced as "_wsc._tcp"
      Then this server reads its "/api/v1/info/placement" every second

    @D-46
    Scenario: Listed by hand
      Given "/outputs/wsc/peers" has "b.lan:4516"
      Then this server reads the placement of that server too, also without mDNS

    @D-46
    Scenario: What a placement says
      When a client reads "/api/v1/info/placement"
      Then it has the ID, the WSC port, the enabled outputs, the networks, and the USB DMX interfaces with their universes

    @D-46
    Scenario Outline: Servers that do not become peers
      When <answer>
      Then it is no peer

      Examples:
        | answer                                                                 |
        | a server does not connect in 0.5 seconds                               |
        | a server does not answer in 1 second, or not completely in 2           |
        | a server answers with more than 1 MiB                                  |
        | a server answers with something that is no placement                   |
        | the server finds itself                                                |

    Scenario: The same server at several addresses
      Then it is one peer

    @D-46
    Scenario: A peer refuses the name
      When a peer answers with the status 403
      Then the log says to add the name to its "/server/api_hosts"

    Scenario: A slow peer
      Then all peers are asked at the same time, so that one does not delay the others

    Scenario: mDNS stops
      Given peers that were found over mDNS
      When the mDNS service stops
      Then they stay peers as long as they answer

    Scenario: The list
      When a client reads "/api/v1/info/peers"
      Then it has the placement of each peer that answered the last time

  Rule: Which server outputs a packet

    @D-46
    Scenario Outline: Network targets
      Given peers B and C, where the ID of B is lower
      When a client sends <protocol> to an address that <who>
      Then <result>

      Examples:
        | protocol | who                                      | result                                     |
        | sACN     | this server's networks have              | this server sends it                       |
        | sACN     | only the networks of B have              | B sends it                                 |
        | Art-Net  | the networks of B and C have             | B sends it, and C does not                 |
        | OSC      | the networks of nobody have              | the next hop gets it, or this server sends it |

    @D-46
    Scenario Outline: Multicast and broadcast stay here
      When a client sends to <target>
      Then this server sends it itself

      Examples:
        | target                                  |
        | a universe with MC = 1                  |
        | 127.0.0.1                               |
        | 255.255.255.255                         |
        | a multicast address                     |

    @D-46
    Scenario: USB DMX universes go to every interface that plays them
      Given this server and peer B both have an interface that plays universe 5
      When a client sends levels for universe 5 to DMX512
      Then both interfaces get them

    @D-46
    Scenario: A certain USB ID
      When a client sends levels for universe 5 with a USB address
      Then only peers with such an interface for universe 5 get them

    @D-46
    Scenario: A port number means this server
      When a client sends levels to DMX512 with a SERIAL address
      Then no peer gets them

    @D-46
    Scenario: Peers come before the next hop
      Given a next hop and a peer that can output the packet
      Then the peer gets it and the next hop does not

    @D-46
    Scenario: One hop between peers
      Given a packet that came from a peer
      Then this server outputs it or refuses it, and passes it to nobody

    @D-46
    Scenario: One reply
      Given a packet with ACK = 1 that goes to several servers
      Then the client gets one reply, with the first error if there is one

    @D-46 @not_built
    Scenario Outline: Devices that peers do not share
      # PLAN.org phase 11.
      When a client sends to <device> of a peer
      Then no peer gets it

      Examples:
        | device        |
        | an RDM device |
        | a MIDI port   |
