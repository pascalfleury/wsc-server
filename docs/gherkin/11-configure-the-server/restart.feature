# Sources: FUNCTIONAL.org F-71, CONFIG.org "Restart", D-40, D-49;
# src/app/app.cc, app.h, tests/app_restart_test.cc
Feature: Restart with new settings
  The server restarts inside of its process, and a bad setting cannot lock the
  operator out.

  Rule: The restart

    @F-71 @D-40
    Scenario: Restart through the API
      Given a client sets "/inputs/sacn/routes" to ["1:5"]
      When a client sends POST /api/v1/restart
      Then the answer has the status 202
      And the answer has "" with the value {"generation": 2, "api_restart": false}
      And "/info/server/generation" is 2
      When source A sends universe 1 with level 200
      Then sACN universe 5 by multicast gets level 200

    @F-71 @D-40
    Scenario: The API restarts too when its own settings changed
      Given a client sets "/server/max_event_streams" to 1
      When a client sends POST /api/v1/restart
      Then the answer has "" with the value {"generation": 2, "api_restart": true}

    @D-40
    Scenario: What stays
      The API and its change streams stay too, unless one of the API's own
      settings changed.

      Given the setting "/server/name" is "stage"
      And client A sends sACN universe 5 by multicast with level 100
      And a client follows the stream of changes
      And a client notes "/info/server/id"
      When a client restarts the server
      Then "/info/server/id" is as noted
      And "/server/name" is "stage"
      And "/info/metrics/since_start/outputs/sacn/applied" is 1
      And "/info/metrics/since_restart/outputs/sacn/applied" is 0
      When a client sets "/server/name" to "other"
      Then the client gets an event of cfg at /server with the patch {"name": "other"}

    @D-40
    Scenario: What does not stay
      Levels start again from nothing, except in locked ranges.

      Given client A sends sACN universe 5 by multicast with level 100
      When a client restarts the server
      Then the connection of client A is closed
      And nothing more is sent to sACN universe 5 by multicast
      When client B sends sACN universe 5 by multicast with level 50 in the channels 1 to 10
      Then sACN universe 5 by multicast gets level 0 in the channels 11 to 512

    @D-40 @D-49
    Scenario: A restart locks nothing
      Given universe 5 of the sACN output has the exclusive range 1 to 10 with on_loss "hold"
      And client A sends sACN universe 5 by multicast with level 100
      When a client restarts the server
      Then "/state/outputs/sacn/locks" is {}

    @D-40
    Scenario: A client sees the restart
      Given a client notes "/info/server/started"
      And "/info/server/generation" is 1
      When a client restarts the server
      Then "/info/server/generation" is 2
      And "/info/server/started" is no longer as noted

  Rule: Settings that cannot start

    @D-40
    Scenario: Back to the last settings that worked
      Given the server runs
      And another program has TCP port 4600 of the server's computer
      When a client sets "/server/port" to 4600
      And a client restarts the server
      Then "/info/server/last_restart" has an error with "cannot listen for WebSockets on"
      And "/info/server/port" is 4515
      And "/server/port" is 4600
      And client A can send sACN universe 5 by multicast with level 100

    @D-40
    Scenario: The next restart works
      Given the server runs
      And another program has TCP port 4600 of the server's computer
      And a client sets "/server/port" to 4600
      And a client restarts the server
      And "/info/server/last_restart" has an error with "4600"
      When a client sets "/server/port" to 4601
      And a client restarts the server
      Then "/info/server/last_restart" is null
      And "/info/server/port" is 4601

    @D-40
    Scenario: Not even the old settings start
      The server tries every second, first the settings that were asked for.

      Given the server runs
      And another program has TCP port 4600 of the server's computer
      And another program takes TCP port 4515 as soon as the server leaves it
      When a client sets "/server/port" to 4600
      And a client sends POST /api/v1/restart
      Then the log says "starting the last settings that worked" at least 4 times within 10 seconds
      When the other program leaves port 4600
      Then "/info/server/port" is 4600
      And "/info/server/last_restart" is null

    @D-40
    Scenario: A restart while no settings start takes the saved ones
      Given the server runs
      And another program has TCP port 4600 of the server's computer
      And another program takes TCP port 4515 as soon as the server leaves it
      When a client sets "/server/port" to 4600
      And a client sends POST /api/v1/restart
      Then the log says "starting the last settings that worked" at least 2 times within 10 seconds
      When a client sets "/server/port" to 4601
      And a client sends POST /api/v1/restart
      Then "/info/server/port" is 4601

    @D-40
    Scenario: The computer has just started
      The server tries the saved settings every second for 30 seconds, then it
      starts without them.

      Given another program has TCP port 4600 of the server's computer
      And the setting "/server/port" is 4600
      When the server program is started
      Then port 4515 of 10.0.0.1 accepts connections 28 to 36 seconds later
      And "/server/port" is 4600
      And "/info/server/port" is 4515

    @D-40
    Scenario: Not even the defaults start
      Given another program has TCP port 4600 of the server's computer
      And the command line has "--port=4600"
      Then the server program ends at once with an error that says "cannot listen for WebSockets on"

    @D-40 @D-47
    Scenario: The network comes back
      Given the server runs
      And another program has TCP port 4600 of the server's computer
      And a client sets "/server/port" to 4600
      And a client restarts the server
      And "/info/server/port" is 4515
      When the other program leaves port 4600
      And the adapter net1 is unplugged
      Then "/info/server/port" is 4600
      And "/info/server/last_restart" is null

    Scenario: Stop while waiting
      Given another program has TCP port 4600 of the server's computer
      And the setting "/server/port" is 4600
      When the server program is started
      And the log says "cannot listen for WebSockets on" at least 1 times within 10 seconds
      Then the server program stops within 2 seconds when it is asked to
