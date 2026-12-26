# Sources: FUNCTIONAL.org F-53..F-55, ADAPTERS.org "Downstream discovery",
# CODEC.org, D-20; src/outputs/device_table.cc, src/outputs/sacn/sacn_sources.cc,
# src/outputs/osc/osc_devices.cc, osc_query.cc, src/midi_ports/*
Feature: Lists of the devices behind the server
  The server finds devices with the means of each protocol, and shows them to
  consoles and in the config API.

  Rule: One question for every protocol

    @F-53 @D-20
    Scenario Outline: DISCOVER
      When a client sends STATE_QUERY(DISCOVER) with GW = 1 for the protocol <protocol>
      Then it gets at once a STATE_ANSWER with the format JSON and the list of <devices>

      Examples:
        | protocol             | devices                                    |
        | ARTNET over UDP      | nodes that answered an ArtPoll             |
        | SACN over UDP        | sources that send universe discovery       |
        | OSC over UDP         | services found over mDNS                   |
        | MIDI over USB        | MIDI devices of the computer               |
        | DMX512 over USB      | USB DMX interfaces, also configured ones that were unplugged since the start |
        | RDM                  | RDM devices of the chosen way              |

    @F-53
    Scenario: Form of an entry
      Then each entry has "protocol", "id" and "address"
      And "name" and "details" if they are known

    @F-53
    Scenario Outline: Ask for one device
      When a client sends DISCOVER for <protocol> with <address>
      Then the result is <result>

      Examples:
        | protocol | address               | result                                      |
        | ARTNET   | an IPv4 address       | only entries with this IP address           |
        | SACN     | an IPv4 address       | only entries with this IP address           |
        | DMX512   | a USB address         | only interfaces with this USB ID            |
        | DMX512   | a SERIAL address      | only the interface with this port number    |
        | MIDI     | a SERIAL address      | only the device with this port number       |
        | OSC      | an IPv4 address       | STATE_ERROR(VALIDATION_FAILED)              |
        | ARTNET   | a USB address         | STATE_ERROR(VALIDATION_FAILED)              |

    @F-53
    Scenario: The list is too long for one answer
      Given a list of more than 65527 bytes
      When a client asks for it
      Then the answer has the status PARTIAL
      And entries that do not fit are sent without details, and the last ones are left out

    @F-54
    Scenario Outline: The same lists in the config API
      When a client reads "/api/v1/info/<name>/devices"
      Then it gets the same entries as from DISCOVER

      Examples:
        | name   |
        | artnet |
        | sacn   |
        | osc    |
        | midi   |
        | dmx512 |
        | rdm    |

    @F-41 @F-53
    Scenario: Changes
      When an entry is added, changes or goes
      Then the sessions get it as feedback, once

  Rule: The search can be switched off

    @F-53
    Scenario Outline: Discovery is off
      Given "/discovery/enabled" is false
      Then <effect>

      Examples:
        | effect                                                                     |
        | the server lists no sACN sources                                           |
        | the server searches for no OSC services                                    |
        | the server sends no MIDI Identity Request                                  |
        | the server polls Art-Net nodes only while the output or RDM needs them     |
        | the server still lists USB DMX interfaces                                  |

  Rule: Art-Net nodes

    @F-55
    Scenario: Entry
      Then the "id" is the IP address and the bind index, such as "10.0.0.9/1"
      And the "name" is the long name, or the short name if that is empty
      And the details are short_name, ports with their Port-Addresses, rdm, firmware, oem, esta and mac if it is given

    @F-55
    Scenario: Gone
      Then a node is gone when it was silent for two polls and half a second

  Rule: sACN sources

    @F-55
    Scenario: Entry
      Then the "id" is the CID of the source
      And the details list the universes that it sends

    @F-55
    Scenario: Only complete lists
      Given a source whose list has several pages
      Then it appears once all pages have come

    @F-55 @D-48
    Scenario Outline: Limits
      Given <situation>
      Then <result>

      Examples:
        | situation                                       | result                                           |
        | a source is silent for 25 seconds               | it is gone                                       |
        | a source sends more than 2048 universes         | 2048 are listed and "more_universes" is true     |
        | "/limits/sacn_discovered" sources are known     | one more is left out                             |
        | the source is this server                       | it is not listed                                 |

    @F-55
    Scenario: The socket for the search cannot be opened
      Then the log warns and the rest of the server runs

  Rule: OSC devices

    @F-55
    Scenario Outline: Services
      Then the server looks for the service "<type>"

      Examples:
        | type           |
        | _osc._udp      |
        | _osc._tcp      |
        | _oscjson._tcp  |

    @F-55
    Scenario: Methods of an OSCQuery device
      Given a device with the service "_oscjson._tcp"
      Then the server reads its list of methods over HTTP
      And the details have the address, type, access, range and description of each
      And the server reads it again every "/discovery/osc_refresh_s" seconds

    @F-55
    Scenario Outline: Devices with much or no answer
      When <event>
      Then <result>

      Examples:
        | event                                                          | result                                              |
        | the methods take more than 32 KiB                              | the rest is only counted in "methods_left_out"      |
        | the answer is larger than 1 MiB                                | it is not used                                      |
        | the device does not answer within "/discovery/osc_timeout_ms"  | the methods it told before are kept                 |

    @D-48
    Scenario: Too many services
      Given "/limits/mdns_services" services are known
      Then one more is left out until another goes, and the log says so

  Rule: MIDI devices

    @F-55
    Scenario: Entry
      Then each device has one entry for both directions
      And the address has "port_index" and "input_index": its numbers in the configuration

    @F-55
    Scenario: Who are you
      Given a device that is configured as an output and as an input
      When it is plugged in
      Then the server sends it one Identity Request
      And the details then have manufacturer, family, model and version

    @F-55
    Scenario: A device that is not configured in both directions
      Then it is listed without these details, since the server opens no other port

    @F-55 @not_built
    Scenario Outline: Searches that are missing
      Then the server does not find devices through <means>

      Examples:
        | means    |
        | MIDI-CI  |
        | KiNET    |
        | AES70    |
        | NDI      |
        | Dante    |
