# Sources: FUNCTIONAL.org F-60, F-61, F-03; D-10, D-29; PLATFORM.org;
# src/discovery/mdns_announcer.cc, mdns_announcer_dns_sd.cc, src/app/app.cc
Feature: Announcement over mDNS
  A client on the local network finds the server without typing an address.
  The server uses the DNS-SD service of the operating system.

  Background:
    Given a running server with the name "Stage left"

  Rule: Two services are announced

    @F-60
    Scenario Outline: Service types
      Then the service "<type>" is announced as "Stage left" with the port of <port>

      Examples:
        | type          | port                |
        | _wsc._tcp     | the WSC WebSocket   |
        | _wsc-api._tcp | the config API      |

    @F-60 @F-02 @F-03
    Scenario Outline: TXT record of both services
      Then the TXT record has the key "<key>" with <value>

      Examples:
        | key     | value                                              |
        | id      | the server's ID                                    |
        | name    | the display name                                   |
        | ver     | the protocol version                               |
        | outputs | the enabled outputs, sorted and joined with commas |
        | api     | the port of the config API                         |

    @F-60
    Scenario Outline: Outputs that are listed
      Then "outputs" holds "<output>" <when>

      Examples:
        | output | when                                 |
        | artnet | if "/outputs/artnet/enabled" is true |
        | dmx512 | always                               |
        | midi   | always                               |
        | osc    | always                               |
        | rdm    | if "/outputs/rdm/enabled" is true    |
        | sacn   | always                               |

    @F-60
    Scenario: Long values are cut
      Then the instance name has at most 63 bytes
      And each entry of the TXT record has at most 255 bytes
      And a text is never cut inside a character

    @F-60
    Scenario: The server listens on one address only
      Given "/server/bind_address" is an address of one interface
      Then the server is announced on that interface only

  Rule: Changes and conflicts

    @F-03 @F-60
    Scenario: A new name is announced at once
      When the display name changes
      Then the old name is withdrawn and the new one announced without a restart

    @F-60
    Scenario Outline: Another program has the name already
      Given <taken>
      When the server announces itself as "Stage left"
      Then it uses the name "<used>"

      Examples:
        | taken                                       | used           |
        | "Stage left" is taken                       | Stage left (2) |
        | "Stage left" and "Stage left (2)" are taken | Stage left (3) |

    @F-60
    Scenario: Too many names are taken
      # On Linux and macOS the server tries the numbers itself.
      Given the first 20 names are taken
      Then the server is not announced, and tries again after 10 seconds

  Rule: The server works without mDNS

    @F-61
    Scenario: The mDNS service is missing
      Given the operating system's mDNS service does not run
      When the server starts
      Then it runs without being announced
      And the log warns once with "Not announced over mDNS as"
      And the server tries again every 10 seconds

    @F-61
    Scenario: The mDNS service stops later
      Given the server is announced
      When the mDNS service stops
      Then the server goes on and announces itself again once the service is back

    @F-61
    Scenario Outline: Service that is used
      Given the operating system <os>
      Then the server announces itself through <service>

      Examples:
        | os      | service                       |
        | Linux   | Avahi, by its dns_sd library  |
        | macOS   | Bonjour (mDNSResponder)       |
        | Windows | the DNS-SD service of Windows |
