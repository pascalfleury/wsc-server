# Sources: FUNCTIONAL.org F-42, F-43, F-53, ADAPTERS.org "RDM module",
# USB_DMX.org "RDM", D-18, D-20; src/outputs/rdm/rdm_devices.cc,
# rdm_transactions.cc, src/rdm/discovery.cc, src/usb_dmx/widget_rdm.cc
Feature: RDM devices are found and watched

  Rule: The list of devices

    @F-42 @F-53
    Scenario: DISCOVER
      Given an Art-Net gateway with the RDM device 6574:00000001
      When client A sends STATE_QUERY(DISCOVER) for RDM over UDP
      Then client A gets STATE_ANSWER(SUCCESS) with the data [{"protocol": "rdm", "id": "6574:00000001", "address": {"ip": "10.0.0.9", "port_address": 5}}]

    @unit
    Scenario Outline: Address of an entry behind <way>
      Then a device behind <way> has the address keys <keys>

      Examples:
        | way                   | keys                 |
        | a USB DMX interface   | usb_id, port_id      |
        | an RDMnet gateway     | gateway, endpoint    |

    @F-41 @F-53
    Scenario: Changes are feedback
      Given an Art-Net gateway with the RDM device 6574:00000001
      And client A is connected
      When the gateway gets the RDM device 6574:00000002
      Then client A gets the feedback {"source": "rdm", "id": "6574:00000002", "value": {"protocol": "rdm", "id": "6574:00000002", "address": {"ip": "10.0.0.9", "port_address": 5}}}
      When the gateway loses the RDM device 6574:00000002
      Then client A gets the feedback {"source": "rdm", "id": "6574:00000002", "value": null}

  Rule: Art-Net gateways

    @F-43 @F-53
    Scenario: The server asks for the tables
      It asks each output port of a node whose ArtPollReply says that it does
      RDM.

      Given an Art-Net gateway with the RDM device 6574:00000001
      Then the gateway is asked for the table of Port-Address 5 every 10 seconds

    @F-43
    Scenario: A node that does no RDM
      Given the setting "/outputs/rdm/enabled" is true
      And an Art-Net node that plays the Port-Addresses 5
      And "/info/artnet/devices" has 1 entries
      When nothing changes for 1 seconds
      Then the node is asked for no table

    @F-53
    Scenario: A table that comes without being asked counts as well
      The gateway in this scenario does not answer the server's questions.

      Given an Art-Net gateway with the RDM device 6574:00000001 that sends no tables
      When the gateway sends its table
      Then "/info/rdm/devices" has 1 entries

    @F-53
    Scenario: A port that sent no table for 35 seconds
      Given an Art-Net gateway with the RDM device 6574:00000001
      When the gateway sends no tables any more
      And nothing changes for 24 seconds
      Then "/info/rdm/devices" has 1 entries
      When nothing changes for 12 seconds
      Then "/info/rdm/devices" is []

    @F-43
    Scenario: Lines without RDM
      Given the setting "/outputs/rdm/exclude" is [5]
      And the setting "/outputs/rdm/enabled" is true
      And an Art-Net gateway at the Port-Addresses 5 and 6 with one RDM device each
      Then "/info/rdm/devices" has 1 entries
      And the gateway is asked for no table of Port-Address 5

    @F-43
    Scenario: Art-Net that is switched off has no RDM
      Given the setting "/outputs/artnet/enabled" is false
      And the setting "/outputs/rdm/enabled" is true
      And an Art-Net gateway at the Port-Addresses 5 and 6 with one RDM device each
      When nothing changes for 3 seconds
      Then the node is asked for no table

    @F-43
    Scenario: Art-Net without RDM
      Given the setting "/outputs/artnet/rdm" is false
      And the setting "/outputs/rdm/enabled" is true
      And an Art-Net gateway at the Port-Addresses 5 and 6 with one RDM device each
      And "/info/artnet/devices" has 1 entries
      When nothing changes for 1 seconds
      Then the node is asked for no table

    @D-48
    Scenario: Too many devices
      A table that would make more is dropped.

      Given the setting "/limits/rdm_devices" is 1
      And the setting "/outputs/rdm/enabled" is true
      And an Art-Net gateway at the Port-Addresses 5 and 6 with one RDM device each
      Then "/info/rdm/devices" has 1 entries
      And the log says "(/limits/rdm_devices)"

    @D-48 @unit
    Scenario Outline: Limits against wrong tables: <limit>
      Then the server keeps at most <limit>

      Examples:
        | limit                                         |
        | 1024 ports                                    |
        | 16 tables for one Port-Address                |
        | 512 devices in one table                      |

  @unit
  Rule: USB DMX interfaces

    @F-43
    Scenario Outline: Interfaces that do RDM
      Given <interface>
      Then RDM on it is <result>

      Examples:
        | interface                                                | result                   |
        | an Enttec Pro with the firmware 2.4 or later             | possible                 |
        | an Enttec Pro with an older firmware                     | not possible             |
        | an Enttec Pro Mk2 with the firmware 2.4 or later         | possible on both outputs |
        | a DMXKing ultraDMX RDM Pro                               | possible                 |
        | a DMXKing ultraDMX Pro or MAX                            | not possible             |
        | an Enttec Open DMX                                       | not possible             |
        | an interface with "rdm": false in the configuration      | switched off             |

    @F-43 @F-53
    Scenario: The search
      When the server looks for devices on a line
      Then it un-mutes all of them and asks for ranges of UIDs
      And halves a range when answers collide
      And mutes each device that it finds, with up to 3 tries

    @F-53
    Scenario: The line is watched
      Given the search has ended
      Then the server asks one question every 2 seconds: in turns whether a new device is there and whether a known one still is

    @F-53
    Scenario Outline: Lines and devices with faults
      Given <fault>
      Then <result>

      Examples:
        | fault                                               | result                                                       |
        | a device that answers although it is muted          | the other devices are still found                            |
        | a UID whose answer can never be read                | this UID is skipped                                          |
        | 8 such answers in one search                        | the search ends, since the line is noisy                     |
        | a search that found nothing new                     | the next one waits ten times as long as this one took        |
        | more than 512 devices on a line                     | 512 are kept                                                 |

    @F-43
    Scenario: DMX and RDM share the line
      When the server sends an RDM message through an interface
      Then the last DMX frame is sent again right after it
      And DMX then has the line for 50 milliseconds
      And DMX pauses at most for "rdm_timeout", 100 milliseconds at first

  Rule: Changes at the devices

    @F-40 @F-41
    Scenario: Somebody changes a device at its front panel
      The server learns it by asking for QUEUED_MESSAGE.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And client A is connected
      When the device then has 00 0A for GET 00F0 in its queue
      Then client A gets the feedback {"source": "rdm", "id": "6574:00000001", "sub_device": 0, "parameter": "00f0", "value": "000a"}

    @F-40
    Scenario: The queues are asked in turns
      Each line without waiting requests asks one of its devices each second.

      Given an Art-Net gateway with the RDM devices 6574:00000001 and 6574:00000002
      When nothing changes for 7 seconds
      Then the queue of the device 6574:00000001 was asked every 1.9 to 2.3 seconds
      And the queue of the device 6574:00000002 was asked every 1.9 to 2.3 seconds

    @F-40
    Scenario: A device that has more is asked again at once
      Given an Art-Net gateway with the RDM device 6574:00000001
      And client A is connected
      When messages about 5 parameters are in the queue of the device
      Then client A gets the values of 5 parameters within 0.5 seconds

    @F-40
    Scenario: A device that refuses QUEUED_MESSAGE is not asked again
      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device has no queue
      When nothing changes for 5 seconds
      Then the queue of the device 6574:00000001 was asked once
