# Sources: FUNCTIONAL.org F-71, CONFIG.org "Restart", D-40, D-49;
# src/app/app.cc, app.h, tests/app_restart_test.cc
Feature: Restart with new settings
  The server restarts inside of its process, and a bad setting cannot lock the
  operator out.

  Rule: The restart

    @F-71 @D-40
    Scenario: Restart through the API
      When a client sends POST /api/v1/restart
      Then it gets 202 with the number of the next generation and whether the API restarts too
      And then all outputs, inputs and sessions are ended and built again from the saved settings

    @D-40
    Scenario: What stays
      When the server restarts
      Then its ID, its settings, its locks and the counters since the start stay
      And the API and its change streams stay, unless one of the API's own settings changed

    @D-40
    Scenario: What does not stay
      When the server restarts
      Then WSC clients lose their connection and have to connect again
      And levels start again from nothing, except in locked ranges

    @D-40 @D-49
    Scenario: A restart locks nothing
      Given a source owns an exclusive range
      When the server restarts
      Then the range is not locked because of the restart

    @D-40
    Scenario: A client sees the restart
      Then "/info/server" has "generation", one more after each restart, and "started"

  Rule: Settings that cannot start

    @D-40
    Scenario: Back to the last settings that worked
      Given the server runs
      When it restarts with a port that is in use
      Then it runs again with the last settings that worked
      And "/info/server/last_restart" has the error and the time
      And the saved settings are not changed

    @D-40
    Scenario: The next restart works
      Given "/info/server/last_restart" has an error
      When a restart starts what was asked for
      Then "/info/server/last_restart" is null

    @D-40
    Scenario: Not even the old settings start
      Given the last settings that worked cannot start either
      Then the server tries every second, first the settings that were asked for, until one starts
      And POST /api/v1/restart makes it take the saved settings

    @D-40
    Scenario: The computer has just started
      Given the program starts and its saved settings cannot start yet
      Then it tries them every second for 30 seconds
      And then it starts with the defaults and the command line, without the saved settings
      But if these cannot start either, the program ends with an error

    @D-40 @D-47
    Scenario: The network comes back
      Given the server runs with older settings since the new ones could not start
      When the network interfaces change
      Then it restarts and tries the settings that were asked for

    Scenario: Stop while waiting
      Given the server waits for settings that can start
      When it is asked to stop
      Then it stops at once
