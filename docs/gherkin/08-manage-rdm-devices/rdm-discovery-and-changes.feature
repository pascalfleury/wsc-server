# Sources: FUNCTIONAL.org F-42, F-43, F-53, ADAPTERS.org "RDM module",
# USB_DMX.org "RDM", D-18, D-20; src/outputs/rdm/rdm_devices.cc,
# rdm_transactions.cc, src/rdm/discovery.cc, src/usb_dmx/widget_rdm.cc
Feature: RDM devices are found and watched

  Background:
    Given "/outputs/rdm/enabled" is true

  Rule: The list of devices

    @F-42 @F-53
    Scenario: DISCOVER
      When a client sends STATE_QUERY(DISCOVER) with the protocol RDM
      Then it gets at once the known devices of that way as a JSON list
      And each entry has "protocol": "rdm", the UID as "id" and an "address"

    Scenario Outline: Address of an entry
      Then a device behind <way> has the address keys <keys>

      Examples:
        | way                   | keys                 |
        | an Art-Net gateway    | ip, port_address     |
        | a USB DMX interface   | usb_id, port_id      |
        | an RDMnet gateway     | gateway, endpoint    |

    @F-41 @F-53
    Scenario: Changes are feedback
      When a device appears, moves to another port or disappears
      Then the sessions get feedback with the source "rdm" and its UID

  Rule: Art-Net gateways

    @F-43 @F-53
    Scenario: Tables of devices
      Given a node whose ArtPollReply says that it does RDM
      Then the server asks each of its output ports for its table every 10 seconds
      And a table that the node sends without being asked counts as well

    @F-53
    Scenario Outline: A device leaves the list
      When <event>
      Then the device is gone

      Examples:
        | event                                              |
        | its port sends a complete table without it         |
        | its port sent no table for 35 seconds              |

    @F-43
    Scenario: Lines without RDM
      Given "/outputs/rdm/exclude" has the Port-Address 3
      Then the server sends no RDM to the Port-Address 3

    @D-48
    Scenario Outline: Limits against wrong tables
      Then the server keeps at most <limit>

      Examples:
        | limit                                         |
        | 1024 ports                                    |
        | 16 tables for one Port-Address                |
        | 512 devices in one table                      |
        | "/limits/rdm_devices" devices in all          |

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
      And DMX pauses at most for "rdm_timeout_ms", 100 milliseconds at first

  Rule: Changes at the devices

    @F-40 @F-41
    Scenario: Somebody changes a device at its front panel
      Given a device on an Art-Net or USB line
      When its parameter changes
      Then the server learns it by asking for QUEUED_MESSAGE
      And the sessions get {"source": "rdm", "id": "<uid>", "sub_device": 0, "parameter": "00f0", "value": "000a"}

    @F-40
    Scenario: The queues are asked in turns
      Then each line without waiting requests asks one of its devices each second
      And a device that says that it has more is asked again at once
      And a device that refuses QUEUED_MESSAGE is not asked any more
