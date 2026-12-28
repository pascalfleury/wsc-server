# Sources: FUNCTIONAL.org F-80..F-82, PLATFORM.org, D-41, D-42; packaging/*,
# cmake/Packaging.cmake, src/service/service_*.cc
@checked_elsewhere
Feature: Packages and the service
  The packages install the server as a service of the operating system. It
  stays off until the user turns it on.

  Rule: Packages

    @F-80 @D-41
    Scenario Outline: Package formats
      Then there is a <package> for <system>

      Examples:
        | package | system                                 |
        | deb     | Linux on x86-64 and arm64              |
        | rpm     | Linux on x86-64 and arm64              |
        | pkg     | macOS                                  |
        | MSI     | Windows                                |

    @D-42
    Scenario: Licences
      Then each package has the licence GPL-3.0-or-later and the licences of the libraries

  Rule: The service is off after the installation

    @F-82
    Scenario Outline: Turn it on
      Given the package was installed for the first time on <system>
      Then the service does not run and does not start with the computer
      When the user <action>
      Then it runs, now and after each start of the computer

      Examples:
        | system  | action                                                           |
        | Linux   | runs "systemctl enable --now wsc-server"                         |
        | macOS   | chooses "Start at boot" in the installer                         |
        | Windows | ticks "Start the server" in the installer                        |
        | Windows | installs with "msiexec /i wsc-server.msi AUTOSTART=1"            |

  Rule: How the service runs

    @F-81
    Scenario Outline: Account and folders
      Given the service on <system>
      Then it runs as <account>, keeps its state in <state> and logs to <log>

      Examples:
        | system  | account      | state                                   | log                                       |
        | Linux   | stage        | /var/lib/wsc-server                     | the journal                               |
        | macOS   | _wscserver   | /Library/Application Support/wsc-server | /Library/Logs/wsc-server/wsc-server.log   |
        | Windows | LocalService | %ProgramData%\wsc-server                | %ProgramData%\wsc-server\wsc-server.log   |

    @F-81
    Scenario Outline: The service crashes
      Given the service on <system>
      When the server ends with a failure
      Then <system> starts it again

      Examples:
        | system  |
        | Linux   |
        | macOS   |
        | Windows |

    @F-81
    Scenario: The Windows service
      When Windows stops the service or shuts down
      Then the server stops cleanly
      And the same program runs in the foreground when it is started from a console

    Scenario: Rights on Linux
      Then the account "stage" is in the groups dialout, for USB DMX, and audio, for MIDI
      And a udev rule gives the logged-in user and the group dialout access to known USB DMX interfaces
      And the service cannot write outside of its state folder

    Scenario: Rights on Windows
      Then only SYSTEM, administrators and LocalService can change the state folder

  Rule: Upgrade and removal

    @F-82
    Scenario Outline: Upgrade
      Given the service on <system> is <before>
      When a newer package is installed
      Then the service is <after>

      Examples:
        | system  | before                    | after                                         |
        | Linux   | running                   | restarted with the new version                |
        | Linux   | off                       | off                                           |
        | macOS   | enabled                   | enabled and running with the new version      |
        | macOS   | disabled                  | disabled                                      |
        | Windows | set to start at boot      | set to start at boot, unless the box is cleared |

    @F-82
    Scenario Outline: Removal
      When the user <action>
      Then the service is stopped and removed
      And the settings and the ID <fate>

      Examples:
        | action                              | fate       |
        | removes the deb or rpm package      | are kept   |
        | purges the deb package              | are deleted |

    Scenario: The account stays
      When the package is removed on Linux
      Then the account "stage" stays, so that nobody else gets its number
