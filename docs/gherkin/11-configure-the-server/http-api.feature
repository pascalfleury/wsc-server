# Sources: FUNCTIONAL.org F-70..F-72, CONFIG.org "HTTP API", D-11, D-39;
# src/api/api_server.cc, src/config/*
Feature: JSON API over HTTP
  Any client can read and change the server through "/api/v1".

  Background:
    Given a running server whose API port is 4516

  Rule: Reading

    @F-70
    Scenario Outline: Requests
      When a client sends <request>
      Then it gets <answer>

      Examples:
        | request                                        | answer                                      |
        | GET /api/v1/cfg                                | all settings as they are used               |
        | GET /api/v1/cfg/outputs/sacn                   | the settings of the sACN output             |
        | GET /api/v1/cfg/outputs/sacn/merge             | one value                                   |
        | GET /api/v1/cfg?layer=stored                   | only the values that are stored             |
        | GET /api/v1/cfg?layer=flags                    | only the values from the command line       |
        | GET /api/v1/cfg?layer=defaults                 | only the default values                     |
        | GET /api/v1/state                              | the state tree                              |
        | GET /api/v1/info/sessions                      | the open sessions                           |
        | GET /api/v1/schema/cfg/outputs/sacn            | the JSON Schema of the sACN settings        |
        | GET /api/v1/events                             | the stream of changes                       |

    @F-70
    Scenario: A path is a JSON Pointer
      Then "~1" in a path stands for "/" and "~0" for "~"

    Scenario Outline: A value that a layer does not have
      When a client reads a setting that is not set in the layer "<layer>"
      Then it gets null

      Examples:
        | layer  |
        | stored |
        | flags  |

  Rule: Writing

    @F-70 @F-71
    Scenario: A merge patch
      When a client sends PATCH /api/v1/cfg/outputs/artnet with {"strict": true, "sync": null}
      Then "strict" is stored as true and the stored value of "sync" is removed
      And the answer is the new value at this path

    Scenario: Lists are replaced
      When a client patches a list
      Then the new list takes the place of the old one as a whole

    @F-70
    Scenario Outline: What can be written
      When a client sends PATCH to the tree "<tree>"
      Then the result is <result>

      Examples:
        | tree   | result                                       |
        | cfg    | the change, if the values are good           |
        | state  | the change, for entries that can be released |
        | info   | 405 with the code read_only                  |

    Scenario: A patch of the state is checked as a whole
      When a client patches several entries of "state" and one of them is refused
      Then none is applied

  Rule: Two clients at once

    @F-70
    Scenario: Revisions
      When a client reads "/api/v1/cfg"
      Then the header ETag has the revision of the settings
      And each change raises the revision by 1

    @F-70
    Scenario: A write that is out of date
      Given client A read the settings with the revision 5
      And client B has changed them since
      When client A sends PATCH with If-Match "5"
      Then it gets 412 with the code stale_revision and the expected and the actual revision

    @F-70
    Scenario: A revision of an earlier process
      Given client A read the settings, and the server program was started again since
      When client A sends PATCH with that revision in If-Match
      Then it gets 412 with the code stale_revision, however many changes there were

    @F-70
    Scenario: State and info have no revision
      When a client reads "/api/v1/state" or "/api/v1/info"
      Then the answer has no ETag

    @F-70
    Scenario Outline: If-Match on the state
      When a client patches "/api/v1/state/outputs/sacn/locks" with If-Match <value>
      Then <result>

      Examples:
        | value | result                                                     |
        | "5"   | it gets 412 with the code no_revision, and nothing changes |
        | *     | the change is made                                         |

    @F-70
    Scenario Outline: When the state last changed
      When <event>
      Then "/api/v1/state/last_updated" is the time of that event in UTC

      Examples:
        | event                                   |
        | the server starts or restarts           |
        | a range is locked or released           |
        | a universe is held, fed again, or ended |

  Rule: Errors

    @F-70
    Scenario Outline: Codes and HTTP status
      When <event>
      Then the answer has the status <status> and the code <code>

      Examples:
        | event                                                  | status | code              |
        | the body is not JSON                                   | 400    | bad_json          |
        | the body is nested deeper than 32 levels               | 400    | bad_json          |
        | the parameter "layer" has an unknown value             | 400    | bad_query         |
        | a value is refused                                     | 400    | validation_failed |
        | the request comes from a foreign web page              | 403    | forbidden         |
        | the path does not exist                                | 404    | not_found         |
        | the path cannot be written                             | 405    | read_only         |
        | If-Match has an old revision                           | 412    | stale_revision    |
        | If-Match on a tree without one                         | 412    | no_revision       |
        | too many clients read the stream of changes            | 503    | too_many_streams  |
        | the settings cannot be saved                           | 500    | internal          |

    @F-70
    Scenario: Form of an error
      Then the body is {"error": {"code", "message", "params", "details"}}
      And "code" and "params" are for programs, and "message" is English text
      And for validation_failed each detail has the path, the code, the message and the params of one value

    Scenario: A text that is no UTF-8
      When a client asks for a path with bytes that are no UTF-8
      Then the answer is still valid JSON

    Scenario: A large body
      When a client sends a body of more than 1 MiB
      Then it is refused

  Rule: Who may use the API

    @F-72
    Scenario: No password
      Then any program that reaches the API port can use the API

    @F-72
    Scenario: Limit it to one address
      Given "/server/bind_address" is "127.0.0.1"
      Then the API and the WebSocket can only be reached from this computer

    @F-72
    Scenario Outline: Names of the server
      When a request has the Host "<host>"
      Then it is <result>

      Examples:
        | host                                  | result                 |
        | 10.0.0.5:4516                         | accepted               |
        | [fd00::5]:4516                        | accepted               |
        | localhost:4516                        | accepted               |
        | stage-pc:4516                         | accepted               |
        | stage-pc.local:4516                   | accepted               |
        | stage-pc.lan:4516                     | accepted               |
        | stage-pc.internal:4516                | accepted               |
        | stage-pc.home.arpa:4516               | accepted               |
        | stage.example.org:4516                | refused with forbidden |

    @F-72
    Scenario: Further names
      Given "/server/api_hosts" has "stage.example.org"
      Then requests with the Host "stage.example.org:4516" are accepted

    @F-72
    Scenario: A page of another site
      When a browser sends a request whose Origin is not the server's own Host
      Then it is refused with the code forbidden

    @F-72 @not_built
    Scenario: Access rules
      # PLAN.org phase 12: still to be decided.
      Then the server has no users, passwords or rights

  Rule: The server itself

    @F-02
    Scenario: Every answer names the server
      Then each answer has the header X-WSC-Server-Id with the server's ID

    Scenario: The port is in use
      Given another program listens on the API port
      Then the start with these settings fails with "cannot listen for the API on"
