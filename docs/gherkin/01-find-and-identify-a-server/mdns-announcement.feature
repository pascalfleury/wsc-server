# Sources: FUNCTIONAL.org F-60, F-61, F-03; D-10, D-29; PLATFORM.org;
# src/discovery/mdns_announcer.cc, mdns_announcer_dns_sd.cc, src/app/app.cc
Feature: Announcement over mDNS
  A client on the local network finds the server without typing an address.
  The server uses the DNS-SD service of the operating system.

  Rule: Two services are announced

    Background:
      Given the setting "/server/name" is "Stage left"
      And the computers have an mDNS service

    @F-60
    Scenario Outline: The <port of> is announced
      Then a client finds "Stage left" as <type> with the port <port>

      Examples:
        | type          | port of           | port |
        | _wsc._tcp     | WSC WebSocket     | 4515 |
        | _wsc-api._tcp | config API        | 4516 |

    @F-60 @F-02 @F-03
    Scenario Outline: The TXT record of <type>
      It has the server's ID, its name, the version of the protocol, the
      enabled outputs and the port of the config API.

      Then a client finds "Stage left" as <type> with "id" being "/info/server/id"
      And a client finds "Stage left" as <type> with "name" being "Stage left"
      And a client finds "Stage left" as <type> with "ver" being "1.1.0"
      And a client finds "Stage left" as <type> with "outputs" being "artnet,dmx512,midi,osc,sacn"
      And a client finds "Stage left" as <type> with "api" being "4516"

      Examples:
        | type          |
        | _wsc._tcp     |
        | _wsc-api._tcp |

    @F-60
    Scenario Outline: The outputs with Art-Net <artnet> and RDM <rdm>
      Given the setting "/outputs/artnet/enabled" is <artnet>
      And the setting "/outputs/rdm/enabled" is <rdm>
      Then a client finds "Stage left" as _wsc._tcp with "outputs" being "<outputs>"

      Examples:
        | artnet | rdm   | outputs                         |
        | false  | false | dmx512,midi,osc,sacn            |
        | true   | true  | artnet,dmx512,midi,osc,rdm,sacn |

    @F-60
    Scenario: The outputs without sACN
      Given the setting "/outputs/sacn/enabled" is false
      Then a client finds "Stage left" as _wsc._tcp with "outputs" being "artnet,dmx512,midi,osc"

    @F-60
    Scenario: Long values are cut
      An instance name has at most 63 bytes, and is never cut inside a
      character. This name has 40 characters of 2 bytes each.

      Given the setting "/server/name" is "öööööööööööööööööööööööööööööööööööööööö"
      Then a client finds "ööööööööööööööööööööööööööööööö" as _wsc._tcp with the port 4515

    @F-60
    Scenario: The server listens on one address only
      Given the setting "/server/bind_address" is "10.0.0.1"
      Then a client finds "Stage left" as _wsc._tcp only on the network 10.0.0.0/24

    @F-03 @F-60
    Scenario: A new name is announced at once
      Given a client finds "Stage left" as _wsc._tcp with the port 4515
      When a client sets "/server/name" to "Stage right"
      Then a client finds "Stage right" as _wsc._tcp with the port 4515
      And a client no longer finds "Stage left" as _wsc._tcp
      And "/info/server/generation" is 1

    @F-60
    Scenario: Another program on this computer has the name already
      Given another program on the server's computer announces "Stage left" as _wsc._tcp
      Then a client finds "Stage left (2)" as _wsc._tcp with the port 4515
      And a client finds "Stage left (2)" as _wsc-api._tcp with the port 4516

    @F-60
    Scenario: Another program on this computer has the next name too
      Given another program on the server's computer announces "Stage left" as _wsc._tcp
      And another program on the server's computer announces "Stage left (2)" as _wsc._tcp
      Then a client finds "Stage left (3)" as _wsc._tcp with the port 4515

    @F-60 @F-02
    Scenario: Another computer has the name already
      The mDNS services agree on who is renamed, and to what. A client knows the
      server by its ID.

      Given another computer announces "Stage left" as _wsc._tcp
      Then a client finds the server's ID as _wsc._tcp with the port 4515

    @F-60 @unit
    Scenario: Too many names are taken
      On Linux and macOS the server tries the numbers itself.

      Given the first 20 names are taken
      Then the server is not announced, and tries again after 10 seconds

    @F-61
    Scenario: The mDNS service stops later
      Given a client finds "Stage left" as _wsc._tcp with the port 4515
      When the mDNS service of the server's computer stops
      Then the log says "Not announced over mDNS as"
      And client A can send sACN universe 5 by multicast with level 100
      When the mDNS service of the server's computer starts again
      Then a client finds "Stage left" as _wsc._tcp with the port 4515

  Rule: The server works without mDNS

    @F-61
    Scenario: The mDNS service is missing
      The server tries again every 10 seconds, but it warns only once.

      Given the server runs
      Then the log says "Not announced over mDNS as"
      And client A can send sACN universe 5 by multicast with level 100
      When nothing changes for 11 seconds
      Then the log says "Not announced over mDNS as" 1 times

    @F-61 @unit
    Scenario Outline: Service that is used
      Given the operating system <os>
      Then the server announces itself through <service>

      Examples:
        | os      | service                       |
        | Linux   | Avahi, by its dns_sd library  |
        | macOS   | Bonjour (mDNSResponder)       |
        | Windows | the DNS-SD service of Windows |
