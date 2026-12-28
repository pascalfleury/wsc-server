# Sources: FUNCTIONAL.org F-53..F-55, ADAPTERS.org "Downstream discovery",
# CODEC.org, D-20; src/outputs/device_table.cc, src/outputs/sacn/sacn_sources.cc,
# src/outputs/osc/osc_devices.cc, osc_query.cc, src/midi_ports/*
Feature: Lists of the devices behind the server
  The server finds devices with the means of each protocol, and shows them to
  consoles and in the config API. Changes in the lists go to the consoles as
  feedback, see the folder 07. RDM devices are in the folder 08.

  Rule: One question for every protocol

    @F-53 @F-54 @D-20
    Scenario: DISCOVER and the config API have the same list
      The answer comes at once.

      Given an Art-Net node that plays the Port-Addresses 5
      And "/info/artnet/devices" has 1 entries
      When client A sends STATE_QUERY(DISCOVER) for ARTNET over UDP
      Then client A gets STATE_ANSWER(SUCCESS) with the list of "/info/artnet/devices"

    @F-53 @D-20
    Scenario Outline: No devices: <protocol> over <interface>
      When client A sends STATE_QUERY(DISCOVER) for <protocol> over <interface>
      Then client A gets STATE_ANSWER(SUCCESS) with the data []
      And "/info/<name>/devices" is []

      Examples:
        | protocol | interface | name   |
        | ARTNET   | UDP       | artnet |
        | SACN     | UDP       | sacn   |
        | OSC      | UDP       | osc    |
        | MIDI     | USB       | midi   |
        | DMX512   | USB       | dmx512 |

    @F-53
    Scenario Outline: Ask for the devices at <address>
      The port of the address does not matter.

      Given an Art-Net node that plays the Port-Addresses 5
      And "/info/artnet/devices" has 1 entries
      When client A sends STATE_QUERY(DISCOVER) for ARTNET over UDP at <address>
      Then client A gets STATE_ANSWER(SUCCESS) with <count> entries

      Examples:
        | address       | count |
        | 10.0.0.9:6454 | 1     |
        | 10.0.0.9:1    | 1     |
        | 10.0.0.8:6454 | 0     |

    @F-53
    Scenario Outline: A list that cannot be narrowed so: <protocol> at <address>
      When client A sends STATE_QUERY(DISCOVER) for <protocol> over UDP at <address>
      Then client A gets STATE_ERROR(VALIDATION_FAILED) with the text "cannot be narrowed"

      Examples:
        | protocol | address       |
        | OSC      | 10.0.0.9:8000 |
        | ARTNET   | 0403:6001     |

    @F-53 @unit
    Scenario Outline: Ask for one USB device: <protocol> with <address>
      When a client sends DISCOVER for <protocol> with <address>
      Then the result is <result>

      Examples:
        | protocol | address               | result                                      |
        | DMX512   | a USB address         | only interfaces with this USB ID            |
        | DMX512   | a SERIAL address      | only the interface with this port number    |
        | MIDI     | a SERIAL address      | only the device with this port number       |

    @F-53
    Scenario: The list is too long for one answer
      An answer has at most 65527 bytes. Entries that do not fit are sent without
      "details". If even that does not fit, the last ones are left out.

      Given the computers have an mDNS service
      And an OSCQuery device "Mixer 1" with 300 methods of 100 bytes
      And an OSCQuery device "Mixer 2" with 300 methods of 100 bytes
      And an OSCQuery device "Mixer 3" with 300 methods of 100 bytes
      And the server knows the methods of 3 OSCQuery devices
      When client A sends STATE_QUERY(DISCOVER) for OSC over UDP
      Then client A gets STATE_ANSWER(PARTIAL) with 3 entries, of which 1 have no details

  Rule: The search can be switched off

    @F-53
    Scenario: No sACN sources and OSC services without discovery
      What this means for polling Art-Net nodes is in the folder 05.

      Given the setting "/discovery/enabled" is false
      And the computers have an mDNS service
      And the server runs
      When another computer announces "Mixer" as _osc._udp
      And an sACN source with the ID 11111111-2222-4333-8444-555555555555 announces the universes 1, 7
      And nothing changes for 2 seconds
      Then "/info/osc/devices" is []
      And "/info/sacn/devices" is []

    @F-53 @unit
    Scenario Outline: USB and MIDI without discovery: <effect>
      Given "/discovery/enabled" is false
      Then <effect>

      Examples:
        | effect                                      |
        | the server sends no MIDI Identity Request   |
        | the server still lists USB DMX interfaces   |

  Rule: Art-Net nodes

    @F-55
    Scenario: Entry of an Art-Net node
      The "id" is the IP address and the bind index. The "name" is the long
      name. When a node is gone is in the folder 05.

      Given an Art-Net node that plays the Port-Addresses 5, 6
      Then "/info/artnet/devices" is [{"protocol": "artnet", "id": "10.0.0.9/1", "name": "Gherkin node", "address": {"ip": "10.0.0.9", "bind_index": 1}, "details": {"short_name": "node", "ports": [{"port": 1, "output": 5}, {"port": 2, "output": 6}], "rdm": false, "firmware": 258, "oem": "1234", "esta": "6574", "mac": "02:00:00:00:00:01"}}]
      And the schema describes every value of "/info/artnet/devices"

    @F-55
    Scenario: A node without a long name
      Given an Art-Net node that plays the Port-Addresses 5
      When the node has no long name
      Then "/info/artnet/devices" has an entry with the name "node"

  Rule: sACN sources

    @F-55
    Scenario: Entry of an sACN source
      The "id" is the CID of the source.

      Given the server runs
      When an sACN source with the ID 11111111-2222-4333-8444-555555555555 announces the universes 7, 1
      Then "/info/sacn/devices" is [{"protocol": "sacn", "id": "11111111-2222-4333-8444-555555555555", "name": "Gherkin console", "address": {"ip": "10.0.0.9"}, "details": {"universes": [1, 7]}}]
      And the schema describes every value of "/info/sacn/devices"

    @F-55
    Scenario: Only complete lists
      Given the server runs
      When an sACN source with the ID 11111111-2222-4333-8444-555555555555 announces page 1 of 2 with the universes 1 to 512
      And nothing changes for 1 seconds
      Then "/info/sacn/devices" is []
      When an sACN source with the ID 11111111-2222-4333-8444-555555555555 announces page 2 of 2 with the universes 513 to 600
      Then "/info/sacn/devices" has an entry with 600 universes

    @F-55 @D-48
    Scenario: A source with very many universes
      Only 2048 are listed.

      Given the server runs
      When an sACN source with the ID 11111111-2222-4333-8444-555555555555 announces the universes 1 to 2560 on 5 pages
      Then "/info/sacn/devices" has an entry with 2048 universes and "more_universes"
      And the schema describes every value of "/info/sacn/devices"

    @F-55
    Scenario: A source is gone when it is silent for 25 seconds
      Given the server runs
      When an sACN source with the ID 11111111-2222-4333-8444-555555555555 announces the universes 1, 7
      Then "/info/sacn/devices" has 1 entries
      When nothing changes for 24 seconds
      Then "/info/sacn/devices" has 1 entries
      When nothing changes for 2 seconds
      Then "/info/sacn/devices" is []

    @F-55 @D-48
    Scenario: Too many sources
      Given the setting "/limits/sacn_discovered" is 1
      And the server runs
      When an sACN source with the ID 11111111-2222-4333-8444-555555555555 announces the universes 1, 7
      And an sACN source with the ID 99999999-2222-4333-8444-555555555555 announces the universes 2, 3
      And nothing changes for 1 seconds
      Then "/info/sacn/devices" has 1 entries

    @F-55
    Scenario: The server does not list itself
      When client A sends sACN universe 1 by multicast with level 100
      Then the server announces the sACN universes 1 for the first time 9 to 11 seconds later
      And "/info/sacn/devices" is []

    @F-55
    Scenario: The socket for the search cannot be opened
      Given another program has UDP port 5568 of the server's computer
      When the server runs
      Then the log says "sACN sources are not listed"
      And client A can send sACN universe 5 by multicast with level 100

  Rule: OSC devices

    @F-55
    Scenario Outline: The server looks for the service <type>
      Given the computers have an mDNS service
      And the server runs
      When another computer announces "Mixer" as <type>
      Then "/info/osc/devices" has an entry with the name "Mixer"

      Examples:
        | type          |
        | _osc._udp     |
        | _osc._tcp     |
        | _oscjson._tcp |

    @F-55
    Scenario: Methods of an OSCQuery device
      The server reads them over HTTP, and OSC_PORT, OSC_IP and OSC_TRANSPORT
      from HOST_INFO.

      Given the computers have an mDNS service
      And the server runs
      When an OSCQuery device "Mixer" has the method {"FULL_PATH": "/fader", "TYPE": "f", "ACCESS": 3, "RANGE": [{"MIN": 0, "MAX": 1}], "DESCRIPTION": "Main"}
      Then the entry "Mixer" of "/info/osc/devices" has the details {"osc_ip": "10.0.0.9", "osc_port": 8000, "osc_transport": "UDP", "methods": [{"path": "/fader", "type": "f", "access": 3, "range": [{"MIN": 0, "MAX": 1}], "description": "Main"}]}
      And the schema describes every value of "/info/osc/devices"

    @F-55
    Scenario: The methods are read again
      Given the setting "/discovery/osc_refresh_s" is 5
      And the computers have an mDNS service
      And an OSCQuery device "Mixer" with 1 methods of 100 bytes
      And the server knows the methods of 1 OSCQuery devices
      When the OSCQuery device has 2 methods of 100 bytes
      Then the entry "Mixer" of "/info/osc/devices" has 2 methods
      And the OSCQuery device was asked each 5 seconds

    @F-55
    Scenario: Very many methods
      The entry has at most 32 KiB of them. The rest is counted.

      Given the computers have an mDNS service
      When an OSCQuery device "Mixer" with 1000 methods of 100 bytes
      Then the entry "Mixer" of "/info/osc/devices" has 200 to 350 methods, and counts the rest up to 1000 in "methods_left_out"

    @F-55
    Scenario: An answer of more than 1 MiB is not used
      Given the computers have an mDNS service
      When an OSCQuery device "Mixer" with 12000 methods of 100 bytes
      And the server runs
      Then the log says "OSCQuery at"
      And the entry "Mixer" of "/info/osc/devices" has no details

    @F-55
    Scenario: A device that does not answer keeps its methods
      It has "/discovery/osc_timeout_ms" for the answer.

      Given the setting "/discovery/osc_refresh_s" is 5
      And the setting "/discovery/osc_timeout_ms" is 500
      And the computers have an mDNS service
      And an OSCQuery device "Mixer" with 1 methods of 100 bytes
      And the server knows the methods of 1 OSCQuery devices
      When the OSCQuery device no longer answers
      Then the log says "OSCQuery at"
      And the entry "Mixer" of "/info/osc/devices" has 1 methods

    @D-48
    Scenario: Too many services
      Given the setting "/limits/mdns_services" is 1
      And the computers have an mDNS service
      And the server runs
      When another computer announces "Mixer" as _osc._udp
      And "/info/osc/devices" has an entry with the name "Mixer"
      And another computer announces "Lamp" as _osc._udp
      Then the log says "(/limits/mdns_services)"
      And "/info/osc/devices" has 1 entries
      When the other computer no longer announces "Mixer"
      Then "/info/osc/devices" has an entry with the name "Lamp"

  @unit
  Rule: MIDI devices

    @F-55
    Scenario: Entry of a MIDI device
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

  Rule: Searches that are missing

    @F-55 @not_built
    Scenario Outline: The server does not find devices through <means>
      Then the server does not find devices through <means>

      Examples:
        | means    |
        | MIDI-CI  |
        | KiNET    |
        | AES70    |
        | NDI      |
        | Dante    |
