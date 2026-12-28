# Sources: FUNCTIONAL.org F-80, F-81, PLATFORM.org, D-39; src/main.cc,
# src/service/*, src/platform/paths.cc, src/app/app.cc
Feature: Start and stop the program

  Rule: Command line

    @F-81
    Scenario Outline: The flag --<flag> sets "<path>"
      How flags and stored settings go together is in the folder 11.

      Given the command line has "--<flag>=<text>"
      Then the flags layer has "<path>" with the value <value>

      Examples:
        | flag               | text                 | path                        | value                                               |
        | bind_address       | 10.0.0.1             | /server/bind_address        | "10.0.0.1"                                          |
        | sacn_merge         | ltp                  | /outputs/sacn/merge         | "ltp"                                               |
        | sacn_loss_action   | release              | /outputs/sacn/loss_action   | "release"                                           |
        | artnet_enabled     | false                | /outputs/artnet/enabled     | false                                               |
        | artnet_merge       | ltp                  | /outputs/artnet/merge       | "ltp"                                               |
        | artnet_loss_action | release              | /outputs/artnet/loss_action | "release"                                           |
        | artnet_sync        | true                 | /outputs/artnet/sync        | true                                                |
        | artnet_strict      | true                 | /outputs/artnet/strict      | true                                                |
        | sacn_input         | 1:5,2:artnet/0       | /inputs/sacn/routes         | ["1:5", "2:artnet/0"]                               |
        | usb_dmx            | EN123456=auto:3+4    | /usb_dmx/devices            | {"EN123456": {"kind": "auto", "universes": [3, 4]}} |
        | wsc_next           | ws://10.0.0.2:4515   | /outputs/wsc/next           | "ws://10.0.0.2:4515"                                |
        | wsc_peers          | 10.0.0.2:4516        | /outputs/wsc/peers          | ["10.0.0.2:4516"]                                   |
        | wsc_find_peers     | false                | /outputs/wsc/find_peers     | false                                               |

    @F-81
    Scenario Outline: The flag --<flag>
      Given the command line has "--<flag>=4600"
      When the server program is started
      Then port 4600 of 10.0.0.1 accepts connections 0 to 10 seconds later

      Examples:
        | flag     |
        | port     |
        | api_port |

    Scenario: Version
      When the user calls "wsc-server --version"
      Then the call ends with the code 0 and prints the version of the project and of the source

    Scenario: A bad value on the command line
      Given the command line has "--sacn_merge=xtp"
      Then the server program ends at once with an error that says "rejected command line"
      And the error names "xtp"

    Scenario: A flag of an old version is accepted and does nothing
      Given the command line has "--sacn_input_interface=eth0"
      Then client A can send sACN universe 5 by multicast with level 100

    Scenario Outline: The USB DMX assignment "<text>" is refused
      Given the command line has "--usb_dmx=<text>"
      Then the server program ends at once with an error that says "USB DMX assignment"
      And the error names "serial|@location|key"

      Examples:
        | text                 |
        | EN123456             |
        | =auto:1              |
        | @=auto:1             |
        | EN123456=nokind:1    |
        | EN123456=auto:70000  |

  Rule: State directory

    @F-80
    Scenario Outline: Without --state_dir, on Linux, with HOME = "<home>" and XDG_CONFIG_HOME = "<config>"
      It is $XDG_CONFIG_HOME/wsc-server, or ~/.config/wsc-server without an
      absolute path there.

      When the server program is started without a state directory, with HOME = "<home>" and XDG_CONFIG_HOME = "<config>"
      Then the ID of the server is in the file "<file>"

      Examples:
        | home  | config  | file                               |
        | /home | /config | /config/wsc-server/server-id       |
        | /home |         | /home/.config/wsc-server/server-id |
        | /home | config  | /home/.config/wsc-server/server-id |

    @F-80 @unit
    Scenario Outline: Without --state_dir on <os>
      Then the state directory is <folder>

      Examples:
        | os      | folder                                   |
        | macOS   | ~/Library/Application Support/wsc-server |
        | Windows | %APPDATA%\wsc-server                     |

    Scenario: Files in it
      Also "config.json.bak", the settings before damaged ones were removed:
      see the folder 11.

      Given universe 5 of the sACN output has the exclusive range 1 to 10 with on_loss "hold"
      When a client sets "/server/name" to "Stage left"
      And the sACN range 1 to 10 of universe 5 by multicast is locked
      Then the file "server-id" is "/info/server/id" and a line break
      And the file "config.json" soon has "/server/name" with the value "Stage left"
      And the state directory has the files config.json, locks.json, server-id

    Scenario: The state directory cannot be used
      Given the state directory is a file
      Then the server program ends at once with an error that says "Not a directory"

  Rule: Foreground

    @F-81
    Scenario Outline: <signal> stops the server
      Given the server runs
      When the server program gets <signal>
      Then the server program ends within 5 seconds with the code 0
      And the log says "wsc-server stopped"

      Examples:
        | signal  |
        | SIGINT  |
        | SIGTERM |

    @F-81 @unit
    Scenario: Ctrl-Break stops the server on Windows
      Then Ctrl-Break stops the server on Windows

    Scenario: A connection breaks while the server writes to it
      Given the setting "/inputs/osc/port" is 9001
      And client A is connected
      When client A stops reading
      And a device sends the OSC cues 1 to 500 to port 9001, 1000 a second, with a text of 6000 characters
      And client A disconnects
      Then client B can send sACN universe 5 by multicast with level 100
      And "/info/sessions" has 1 entries

  Rule: Log

    @F-81
    Scenario: The log goes to stderr
      When the server runs
      Then stderr has "running, WebSocket on port 4515 /ws"
      And stdout has nothing

    @F-81
    Scenario: The log file grows
      Before it becomes larger than 10 MB (10485760 bytes) it is renamed to "<file>.1", in place of
      an older one, and a new file begins.

      Given the server logs to a file that has 10485750 bytes already, beside a "<file>.1"
      When the server runs
      Then the log file has less than 100000 bytes and says "running, WebSocket on port 4515 /ws"
      And the "<file>.1" has the 10485750 bytes

    Scenario: The log file cannot be written
      A missing folder is made. Without the file the server runs all the same.

      Given the server logs to a file in a folder that cannot be made
      Then the log says "cannot write the log to"
      And client A can send sACN universe 5 by multicast with level 100

    @unit
    Scenario: The disk was full
      Then the server goes on writing the log file once there is room again
