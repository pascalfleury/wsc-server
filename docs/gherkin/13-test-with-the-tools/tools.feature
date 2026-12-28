# Sources: PLAN.org phases 3, 5 and 12, USB_DMX.org; tools/wsc_send/*,
# tools/wsc_load/main.cc, tools/usb_dmx_list/main.cc
Feature: Tools for tests and for setting up
  Three small programs come with the source. They are not in the packages. The
  scenarios call them on the computer of the server.

  Rule: wsc-send sends one packet and checks the reply

    Scenario Outline: Send levels: <flags>
      Given the server runs
      When the user calls "wsc-send <flags>"
      Then the call ends with the code 0 and prints "ok"
      And <output> gets <levels>

      Examples:
        | flags                                                       | output                              | levels                          |
        | --universe=1 --values=255*512                               | sACN universe 1 by multicast        | level 255                       |
        | --universe=1 --start=10 --values=7,7,7 --dest=10.0.0.9      | sACN universe 1 to 10.0.0.9:5568    | level 7 in the channels 10 to 12 |
        | --protocol=artnet --universe=0 --values=9*512               | Art-Net Port-Address 0 by broadcast | level 9                         |
        | --protocol=artnet --universe=3 --values=9*512 --dest=10.0.0.9:7000 | Art-Net Port-Address 3 to 10.0.0.9:7000 | level 9              |

    Scenario Outline: Send levels to USB DMX ports: <flags>
      Given a WSC server at 10.0.0.9 that replies STATE_ANSWER(SUCCESS)
      When the user calls "wsc-send --url=ws://10.0.0.9:4515/ws --protocol=dmx512 --universe=5 <flags>"
      Then the call ends with the code 0 and prints "ok"
      And this server gets the transport descriptor <bytes>

      Examples:
        | flags                    | bytes                      |
        |                          | 01 04 00 01 01 01 64       |
        | --dest=0403:6001         | 01 04 04 0403 6001 01 01 01 64 |
        | --iface=serial --dest=2  | 01 03 03 02 01 01 01 64    |

    Scenario: Keepalive
      Given the server runs
      When the user calls "wsc-send --keepalive"
      Then the call ends with the code 0 and prints "ok"

    Scenario Outline: The server replies <reply>
      Given a WSC server at 10.0.0.9 that replies <reply>
      When the user calls "wsc-send --url=ws://10.0.0.9:4515/ws"
      Then the call fails and prints "<text>"

      Examples:
        | reply                                                | text          |
        | STATE_ERROR(NO_ROUTE) with the text "no such device" | no such device |
        | STATE_ANSWER(BUSY)                                   | status 5      |

    Scenario: No reply
      It waits for "--timeout", 3 seconds without it.

      Given a WSC server at 10.0.0.9 that does not reply
      When the user calls "wsc-send --url=ws://10.0.0.9:4515/ws"
      Then the call fails and prints "no reply"
      And the call took 2.9 to 4 seconds

    Scenario: No server
      When the user calls "wsc-send --url=ws://10.0.0.9:4515/ws"
      Then the call fails and prints "cannot connect"

    Scenario: Feedback before the reply is skipped
      Given a WSC server at 10.0.0.9 that sends feedback, and then replies STATE_ANSWER(SUCCESS)
      When the user calls "wsc-send --url=ws://10.0.0.9:4515/ws"
      Then the call ends with the code 0 and prints "ok"

    Scenario Outline: Wrong flags: <flags>
      Given a WSC server at 10.0.0.9 that replies STATE_ANSWER(SUCCESS)
      When the user calls "wsc-send --url=ws://10.0.0.9:4515/ws <flags>"
      Then the call fails and prints "INVALID_ARGUMENT"
      And this server gets nothing

      Examples:
        | flags                         |
        | --protocol=osc                |
        | --values=256                  |
        | --values=1*2*3                |
        | --values=1*513                |
        | --priority=256                |
        | --protocol=dmx512 --iface=udp |

  Rule: wsc-load measures many universes

    @N-03
    Scenario: A load test
      It sends full universes at 44 Hz and receives the sACN that comes back. It
      prints the worst share of packets of a universe, and the delays.

      Given the server runs
      When the user calls "wsc-load --universes=50 --duration=3s --min_rate=0.5 --max_delay=1s"
      Then the call ends with the code 0 and prints "worst universe:"
      And the call prints "delay in ms: median"

    @N-03
    Scenario Outline: The result is not good enough: <flag>
      Given the server runs
      When the user calls "wsc-load --universes=5 --duration=2s <flag>"
      Then the call fails and prints "<text>"

      Examples:
        | flag                          | text            |
        | --min_rate=3 --max_delay=1s   | universe        |
        | --min_rate=0 --max_delay=1us  | delay           |

    @N-03
    Scenario: Nothing comes back
      Given a WSC server at 10.0.0.9 that does not reply
      When the user calls "wsc-load --url=ws://10.0.0.9:4515/ws --universes=5 --duration=2s"
      Then the call fails and prints "no "

  Rule: usb_dmx_list shows the USB interfaces

    Scenario: No interface
      When the user calls "usb_dmx_list"
      Then the call ends with the code 0 and prints "No USB serial ports found."

    @unit
    Scenario: List
      When the user calls "usb_dmx_list"
      Then it prints each USB serial port with its USB ID, product, serial number, key, kind and ports
      And warns when an interface has no serial number of its own
      And writes to no interface

    @unit
    Scenario: Ask the interfaces
      When the user calls "usb_dmx_list --probe"
      Then it also asks interfaces with "DMX USB PRO" or "ultraDMX" in the name what they are

    @unit
    Scenario: Try an assignment
      When the user calls "usb_dmx_list --usb_dmx=EN123456=auto:1"
      Then it shows which port would play which universe
