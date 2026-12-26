# Sources: FUNCTIONAL.org F-70, CONFIG.org "Change stream", D-39;
# src/api/api_server.cc, src/api/*
Feature: Stream of changes
  A client that shows the server's state follows "/api/v1/events" instead of
  asking again and again. The stream uses server-sent events.

  @F-70
  Scenario: A changed setting
    Given a client follows the stream
    When "/outputs/artnet/strict" is set to true
    Then the client gets
      """
      {"tree": "cfg", "path": "/outputs/artnet", "patch": {"strict": true}, "revision": 42}
      """

  @F-70
  Scenario Outline: How soon a change is sent
    Then a change of <tree> is sent <when>

    Examples:
      | tree             | when                             |
      | cfg              | at once                          |
      | state            | within 100 milliseconds          |
      | info             | within 100 milliseconds          |
      | /info/metrics    | once a second                    |

  Scenario: The patch can be applied
    Given a client loaded a tree
    When it applies the patch of each event at its path
    Then it has the present tree, except that a null inside a value shows as a missing key

  Scenario: Only cfg has a revision
    Then events of "state" and "info" have no "revision"

  Scenario: Nobody listens
    Given no client follows the stream
    Then the server does not read "state" and "info" for it

  Scenario: The line is kept open
    Then the server sends a comment every 15 seconds when nothing else is sent

  Scenario: A client that is too slow
    Given a client is more than 256 events behind
    Then its stream ends, and it has to load the trees again

  @D-48
  Scenario: Too many clients
    Given "/server/max_event_streams" is 4 and 4 clients follow the stream
    When one more asks for it
    Then it gets 503 with the code too_many_streams
    And all other requests are still answered
