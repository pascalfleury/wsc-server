# Sources: PLAN.org phases 3, 5 and 12, USB_DMX.org; tools/wsc_send/*,
# tools/wsc_load/main.cc, tools/usb_dmx_list/main.cc
Feature: Tools for tests and for setting up
  Three small programs come with the source. They are not in the packages.

  Rule: wsc-send sends one packet and checks the reply

    Scenario Outline: Send levels
      When the user calls "wsc-send <flags>"
      Then it sends STREAM_CHANNELS with ACK = 1 to <target>

      Examples:
        | flags                                                         | target                                           |
        | --universe=1 --values=255*512                                 | sACN universe 1 by multicast, all channels full  |
        | --universe=1 --start=10 --values=0,128,255 --dest=10.0.0.5    | sACN universe 1 at 10.0.0.5, channels 10 to 12   |
        | --protocol=artnet --universe=0                                | Art-Net Port-Address 0 by broadcast              |
        | --protocol=dmx512 --universe=5                                | every USB DMX port that plays universe 5         |
        | --protocol=dmx512 --dest=0403:6001                            | the ports of interfaces with this USB ID         |
        | --protocol=dmx512 --iface=serial --dest=2                     | the USB DMX port number 2                        |

    Scenario: Keepalive
      When the user calls "wsc-send --keepalive"
      Then it sends STATE_QUERY(KEEPALIVE)

    Scenario Outline: Result
      When <reply>
      Then it prints <output> and ends with <code>

      Examples:
        | reply                                         | output                                   | code      |
        | the server answers SUCCESS                    | "ok"                                     | 0         |
        | the server answers STATE_ERROR                | the error code and its message           | not 0     |
        | the server answers with another status        | the number of the status                 | not 0     |
        | no reply comes within --timeout (3 seconds)   | "no reply"                               | not 0     |
        | the server cannot be reached                  | "cannot connect"                         | not 0     |

    Scenario: Feedback in between
      When feedback arrives before the reply
      Then wsc-send skips it and waits for the reply

    Scenario Outline: Wrong flags
      When the user calls "wsc-send <flag>"
      Then it ends with an error and sends nothing

      Examples:
        | flag                |
        | --protocol=osc      |
        | --values=256        |
        | --values=1*2*3      |
        | --values=1*513      |
        | --priority=256      |
        | --protocol=dmx512 --iface=udp |

  Rule: wsc-load measures many universes

    @N-03
    Scenario: A load test
      When the user calls "wsc-load --universes=1000 --duration=30s" on the computer of the server
      Then it sends 1000 full universes at 44 Hz and receives the sACN that comes back
      And prints the worst share of packets of a universe, and the delays

    @N-03
    Scenario Outline: Result
      Given <measurement>
      Then the program ends with <code>

      Examples:
        | measurement                                                          | code  |
        | each universe got at least 95% and 99% of the packets took at most 45 ms | 0  |
        | a universe got less than "--min_rate"                                | not 0 |
        | the packets were later than "--max_delay"                            | not 0 |
        | nothing came back                                                    | not 0 |

  Rule: usb_dmx_list shows the USB interfaces

    Scenario: List
      When the user calls "usb_dmx_list"
      Then it prints each USB serial port with its USB ID, product, serial number, key, kind and ports
      And warns when an interface has no serial number of its own
      And writes to no interface

    Scenario: Ask the interfaces
      When the user calls "usb_dmx_list --probe"
      Then it also asks interfaces with "DMX USB PRO" or "ultraDMX" in the name what they are

    Scenario: Try an assignment
      When the user calls "usb_dmx_list --usb_dmx=EN123456=auto:1"
      Then it shows which port would play which universe
