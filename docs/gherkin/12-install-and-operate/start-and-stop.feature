# Sources: FUNCTIONAL.org F-80, F-81, PLATFORM.org, D-39; src/main.cc,
# src/service/*, src/platform/paths.cc, src/app/app.cc
Feature: Start and stop the program

  Rule: Command line

    @F-81
    Scenario Outline: Flags of wsc-server
      When the server starts with "--<flag>=<value>"
      Then <effect>

      Examples:
        | flag               | value                 | effect                                                       |
        | state_dir          | /srv/wsc              | the ID, the settings and the locks are kept in this folder   |
        | log_file           | /var/log/wsc.log      | the log is also written to this file                         |
        | port               | 4600                  | "/server/port" is 4600 unless another value is stored        |
        | api_port           | 4601                  | "/server/api_port" is 4601 unless another value is stored    |
        | bind_address       | 127.0.0.1             | "/server/bind_address" is set in the flags layer             |
        | sacn_merge         | ltp                   | "/outputs/sacn/merge" is set in the flags layer              |
        | sacn_loss_action   | release               | "/outputs/sacn/loss_action" is set in the flags layer        |
        | artnet_enabled     | false                 | "/outputs/artnet/enabled" is set in the flags layer          |
        | artnet_merge       | ltp                   | "/outputs/artnet/merge" is set in the flags layer            |
        | artnet_loss_action | release               | "/outputs/artnet/loss_action" is set in the flags layer      |
        | artnet_sync        | true                  | "/outputs/artnet/sync" is set in the flags layer             |
        | artnet_strict      | true                  | "/outputs/artnet/strict" is set in the flags layer           |
        | sacn_input         | 1:5,2:artnet/0        | "/inputs/sacn/routes" has two routes in the flags layer      |
        | usb_dmx            | EN123456=auto:3+4     | "/usb_dmx/devices" has this interface in the flags layer     |
        | wsc_next           | ws://b:4515           | "/outputs/wsc/next" is set in the flags layer                |
        | wsc_peers          | b.lan:4516            | "/outputs/wsc/peers" is set in the flags layer               |
        | wsc_find_peers     | false                 | "/outputs/wsc/find_peers" is set in the flags layer          |

    Scenario: Version
      When the program is called with "--version"
      Then it prints the version of the project and of the source, and ends

    Scenario: A bad value on the command line
      When the server starts with "--sacn_merge=xtp"
      Then it ends with an error that begins with "rejected command line" and names the value and the reason

    Scenario: A flag of an old version
      When the server starts with "--sacn_input_interface=eth0"
      Then the flag is accepted and does nothing

    Scenario Outline: Wrong USB DMX assignments
      When the server starts with "--usb_dmx=<text>"
      Then it ends with an error that shows the expected form

      Examples:
        | text                 |
        | EN123456             |
        | =auto:1              |
        | @=auto:1             |
        | EN123456=nokind:1    |
        | EN123456=auto:70000  |

  Rule: State directory

    @F-80
    Scenario Outline: Where it is without a flag
      Given the operating system <os>
      Then the state directory is <folder>

      Examples:
        | os      | folder                                                                             |
        | Linux   | $XDG_CONFIG_HOME/wsc-server, or ~/.config/wsc-server without an absolute path in it |
        | macOS   | ~/Library/Application Support/wsc-server                                           |
        | Windows | %APPDATA%\wsc-server                                                               |

    Scenario Outline: Files in it
      Then the file "<file>" holds <content>

      Examples:
        | file            | content                                          |
        | server-id       | the server's ID                                  |
        | config.json     | the stored settings                              |
        | config.json.bak | the settings before damaged ones were removed    |
        | locks.json      | the locked channel ranges                        |

    Scenario: The state directory cannot be used
      When the server cannot create or read the state directory
      Then it ends with an error

  Rule: Foreground

    @F-81
    Scenario Outline: Stop
      Given the server runs in a console
      When it gets <signal>
      Then it stops cleanly and ends with the exit code 0

      Examples:
        | signal                    |
        | Ctrl-C                    |
        | SIGTERM                   |
        | Ctrl-Break, on Windows    |

    Scenario: A failure
      When the server cannot run
      Then the log has the reason and the exit code is not 0

    Scenario: A connection breaks
      When a client disappears while the server writes to it
      Then the server goes on

  Rule: Log

    @F-81
    Scenario: Where the log goes
      Then the log goes to stderr, from the level INFO on

    @F-81
    Scenario: The log file grows
      Given "--log_file" is set
      When the file would become larger than 10 MB
      Then it is renamed to "<file>.1", in place of an older one, and a new file begins

    Scenario: The log file cannot be written
      Then the server says so on stderr and runs without the file
      And after a full disk has room again, it goes on writing
