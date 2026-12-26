# Sources: FUNCTIONAL.org F-50, F-14, USB_DMX.org, D-33..D-36;
# src/usb_dmx/*, src/outputs/dmx512/dmx512_streams.cc
Feature: DMX512 through USB interfaces
  The server finds USB DMX interfaces when they are plugged in, says what they
  are, and plays the universes that the operator gave them.

  Rule: Interfaces are found by themselves

    @F-53 @D-35
    Scenario: Plug in
      When a USB serial interface is plugged in
      Then the server lists it within about a second, without a restart

    @F-50 @D-35
    Scenario: Unplug and plug in again
      Given a configured interface that plays universe 1
      When it is unplugged
      Then its ports are "offline" and other outputs go on
      When it is plugged in again
      Then the latest levels are sent at once

    @F-50
    Scenario: Levels that change while the interface is unplugged
      Given a configured interface for universe 1 that was unplugged while the server runs
      When a client sends levels for universe 1
      Then the server answers STATE_ERROR(NO_ROUTE) with "are unplugged"
      And the levels are kept and sent when the interface comes back

  Rule: What an interface is

    @F-50
    Scenario Outline: Detection, in this order; the first match counts
      Given an interface with <property>
      Then its kind is "<kind>" with the confidence "<confidence>"

      Examples:
        | property                                                       | kind           | confidence   |
        | a kind in the configuration                                    | that kind      | identified   |
        | a product name with "PRO MK2"                                  | enttec-pro-mk2 | identified   |
        | the USB ID 1fc9:0094                                           | dmxking-ultra  | probed       |
        | a product name with "DMX USB PRO" that answers as ultraDMX Pro | dmxking-ultra  | probed       |
        | a product name with "ULTRADMX" that answers as ultraDMX Pro    | dmxking-ultra  | probed       |
        | a product name with "DMX USB PRO" that does not answer so      | enttec-pro     | probed       |
        | a product name with "DMXIS"                                    | dmxis          | identified   |
        | a product name with "USB-DMX512 CONVERTER"                     | vince          | identified   |
        | the USB ID 0403:c850                                           | dmx4all        | identified   |
        | the USB ID 03eb:2018                                           | nano-dmx       | identified   |
        | the USB ID 04d8:fa63                                           | eurolite-pro   | identified   |
        | the USB ID 0403:6001, 0403:6010 or 0403:6011                   | open-dmx       | candidate    |

    Scenario: The case of the product name does not matter
      Given an interface with the product name "dmx usb pro"
      Then it is found as "DMX USB PRO" is

    @F-50
    Scenario: A USB serial port that is not known
      Given a USB serial port that matches no rule
      Then it is listed with an empty kind, the confidence "unrecognised" and no ports
      And the server never opens it
      But the operator can give it a kind

    @F-51 @not_built
    Scenario: Interfaces without a serial port
      # USB_DMX.org: uDMX and Peperoni need libusb.
      Given an Anyma uDMX or a Peperoni interface
      Then the server does not list it

    @F-50
    Scenario Outline: Kinds that can play
      Then the kind "<kind>" has <outputs> outputs and is <support>

      Examples:
        | kind           | outputs                    | support       |
        | open-dmx       | 1                          | supported     |
        | enttec-pro     | 1                          | supported     |
        | enttec-pro-mk2 | 2                          | supported     |
        | dmxking-ultra  | the reported number of     | supported     |
        | dmxis          | 1                          | supported     |
        | vince          | 1                          | not supported |
        | dmx4all        | 1                          | not supported |
        | eurolite-pro   | 1                          | not supported |
        | nano-dmx       | 1                          | not supported |
        | usbdmx-legacy  | 1                          | not supported |
        | udmx           | 1                          | not supported |
        | peperoni       | 1                          | not supported |

    @F-51 @not_built
    Scenario: A kind without a driver
      Given an interface of a kind that is not supported, with a universe
      Then its ports have the state "error" with "no driver for" and the name of the kind

    Scenario: The server writes to an interface only when it may
      Then the server writes to an interface that has a universe in the configuration
      And it asks an interface what it is only if its name or USB ID says that it is a DMX interface
      And it writes to no other interface

  Rule: Which interface is which

    @D-36
    Scenario: By serial number
      Given an interface with a serial number that no other has
      Then its key has the USB ID, the serial number and the interface, such as "0403:6001:EN123456:0"
      And it keeps its universes in any USB socket

    @D-36
    Scenario Outline: By USB socket
      Given <interfaces>
      Then each key has the USB socket instead, such as "0403:6001@1-1.2:0"
      And the log warns that moving it to another socket needs a new mapping

      Examples:
        | interfaces                                    |
        | an interface without a serial number          |
        | two interfaces with the same serial number    |

    @D-36
    Scenario Outline: Names in the configuration
      Then "/usb_dmx/devices" takes "<name>" for <device>

      Examples:
        | name                | device                                                   |
        | EN123456            | the interface with this serial number                    |
        | @1-1.2              | the interface in this USB socket                         |
        | 0403:6010:ABC:1     | one of the ports of a chip with several, by its full key |

    @D-36
    Scenario Outline: Warnings about identity
      Given <situation>
      Then "/info/usb_dmx/warnings" has a warning of the kind "<kind>"

      Examples:
        | situation                                                                                | kind          |
        | a present interface is configured by its socket                                          | socket_keyed  |
        | an interface configured by socket is gone and one of its type is in a socket without one | maybe_moved   |
        | two present interfaces have the serial number that is configured                         | serial_shared |

    @D-36
    Scenario: The shared serial number is not guessed
      Given two interfaces with the configured serial number
      Then neither of them plays

  Rule: Universes of the ports

    @D-36
    Scenario: The n-th universe goes to the n-th output
      Given an Enttec Pro Mk2 with the universes 3 and 4
      Then its first output plays universe 3 and its second universe 4

    Scenario: A port without a universe
      Given an interface without universes in the configuration
      Then its ports are "unassigned" and never written to

    @F-14
    Scenario Outline: Which ports get a packet
      When a client sends levels for universe 5 to DMX512 with <address>
      Then they go to <ports>

      Examples:
        | address                              | ports                                                         |
        | no address                           | all ports that play universe 5                                |
        | the USB address 0403:6001            | the ports of interfaces with this USB ID that play universe 5 |
        | the SERIAL address 2                 | port number 2, if it plays universe 5                         |

    @F-14
    Scenario: Another kind of address
      When a client sends levels to DMX512 with an IPv4 address
      Then the server answers STATE_ERROR(VALIDATION_FAILED)

    @F-14
    Scenario: No port plays the universe
      Given no next hop and no peers
      When a client sends levels for a universe that no port plays
      Then the server answers STATE_ERROR(NO_ROUTE) with "no USB DMX port plays universe"

    Scenario: Numbers of the ports
      Then the ports with a universe are numbered from 0 in the order of the configuration, also while unplugged
      And the other ports follow after them

    Scenario: Several ports play the same universe
      Given two interfaces that both play universe 5
      When a client sends levels for universe 5
      Then both get them, and each merges its sources on its own

  Rule: What goes over the line

    @F-24
    Scenario: Enttec Open DMX, timed by the server
      Given an "open-dmx" port with levels
      Then each frame is a break of 110 microseconds, a mark of 16 microseconds, the START code 0 and 512 slots, or fewer with "partial_dmx"
      And the line runs at 250000 baud with 8 data bits, no parity and 2 stop bits
      And frames follow each other at 30 a second at most, also when nothing changes
      And the next break never cuts the end of a frame

    Scenario: Before the first levels
      Given an "open-dmx" port that got no levels yet
      Then its line stays quiet

    Scenario Outline: Interfaces with a processor
      Given a port of the kind "<kind>"
      Then levels are sent as a message with the label <label> and the START code 0

      Examples:
        | kind                          | label                         |
        | enttec-pro                    | 0x06                          |
        | dmxis                         | 0x06                          |
        | enttec-pro-mk2, first output  | 0x06                          |
        | enttec-pro-mk2, second output | 0xA9                          |
        | dmxking-ultra, port n         | 0x64 + n, with n from 0       |

    Scenario: The second output of a Pro Mk2
      When the server opens an "enttec-pro-mk2"
      Then it first sends the API key and switches both ports to DMX

  Rule: Faults

    Scenario: No permission
      Given the server may not open the serial port
      Then the interface has the state "no_access" and an error text that says what to do
      And the server tries again at each scan

    Scenario Outline: An interface that fails
      When <fault>
      Then its ports have the state "error" with the reason
      And the server opens it again at one of the next scans and sends the latest levels

      Examples:
        | fault                                             |
        | writing to an open interface fails                |
        | another program has the serial port               |

    Scenario: The same fault again and again
      Given an interface that cannot be opened for the same reason at each scan
      Then the log has one warning, not one for each scan

    @doc_differs
    Scenario: A configured interface that was never plugged in
      # USB_DMX.org says that the log names it once.
      Given an interface in the configuration that was not plugged in since the start
      Then nothing in the log says so, and it is in no list of devices
      And its universes get STATE_ERROR(NO_ROUTE) with "no USB DMX port plays universe"

    @not_built
    Scenario: DMX input
      Then the server does not read DMX from an interface, and no MIDI from a Pro Mk2
