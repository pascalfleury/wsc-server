# Sources: FUNCTIONAL.org F-70, CONFIG.org "Change stream", D-39;
# src/api/api_server.cc, src/api/*
Feature: Stream of changes
  A client that shows the server's state follows "/api/v1/events" instead of
  asking again and again. The stream uses server-sent events.

  @F-70
  Scenario: A changed setting
    Given a client follows the stream of changes
    When a client sets "/outputs/artnet/strict" to true
    Then the client gets an event of cfg at /outputs/artnet with the patch {"strict": true}
    And the event has the revision of the settings
    And the event came 0 to 0.1 seconds after the change

  @F-70
  Scenario: The state and the facts
    Events of "state" and "info" have no revision.

    Given a client follows the stream of changes
    When client A sends sACN universe 5 by multicast with level 100
    And client A disconnects
    Then the client gets an event of state at /outputs/sacn/held with the patch {"5@239.255.0.5:5568": {"universe": 5, "where": "239.255.0.5:5568", "locked": false}}
    And the event has no revision
    And the event came 0 to 0.4 seconds after the change
    When a client sets "/server/name" to "stage"
    Then the client gets an event of info at /server with the patch {"name": "stage"}
    And the event has no revision
    And the event came 0 to 0.4 seconds after the change

  @F-70
  Scenario: The counters come once a second
    Given a client follows the stream of changes
    When client A sends sACN universe 5 by multicast with a new level each 0.1 seconds, for 5 seconds
    Then the client got 4 to 6 events of info at /metrics

  Scenario: The patch can be applied
    A null inside a value shows as a missing key.

    Given a client follows the stream of changes, and loads all trees
    When client A sends sACN universe 5 by multicast with level 100
    And a client sets "/outputs/artnet/universes" to {"3": {"max_rate_hz": 20}, "4": {"max_rate_hz": 10}}
    And a client sets "/outputs/artnet/universes/3" to null
    And client A disconnects
    Then the client has the present trees after it applied the patch of each event

  @unit
  Scenario: Nobody listens
    Given no client follows the stream of changes
    Then the server does not read "state" and "info" for it

  Scenario: The line is kept open
    Given a client follows the stream of changes
    When nothing changes for 32 seconds
    Then the client got a comment each 15 seconds

  Scenario: A client that is too slow
    It is more than 256 events behind, and has to load the trees again.

    Given a client follows the stream of changes, but does not read it
    When a client changes "/outputs/osc/map" 400 times, with lists of 1000 entries
    And the client reads the stream again
    Then its stream ends

  @D-48
  Scenario: Too many clients
    Given the setting "/server/max_event_streams" is 4
    And 4 clients follow the stream of changes
    When one more client asks for the stream of changes
    Then the answer has the status 503 and the code too_many_streams
    When a client sends GET /api/v1/info/server
    Then the answer has the status 200
