# Sources: FUNCTIONAL.org F-70..F-74, CONFIG.org "HTTP API", D-11, D-39;
# src/api/api_server.cc, src/config/*
Feature: JSON API over HTTP
  Any client can read and change the server through "/api/v1" on port 4516.

  Rule: Reading

    @F-70
    Scenario Outline: Requests
      Given the command line has "--artnet_merge=ltp"
      And the setting "/outputs/sacn/merge" is "ltp"
      When a client sends GET <path>
      Then the answer has the status 200
      And the answer has "<key>" with the value <value>

      Examples: the settings as they are used
        | path                                        | key                       | value         |
        | /api/v1/cfg                                 | /outputs/sacn/merge       | "ltp"         |
        | /api/v1/cfg                                 | /outputs/artnet/merge     | "ltp"         |
        | /api/v1/cfg/outputs/sacn                    | /merge                    | "ltp"         |
        | /api/v1/cfg/outputs/sacn/merge              |                           | "ltp"         |

      Examples: one layer of the settings
        | path                                        | key                       | value         |
        | /api/v1/cfg/outputs?layer=stored            |                           | {"sacn": {"merge": "ltp"}}   |
        | /api/v1/cfg/outputs?layer=flags             |                           | {"artnet": {"merge": "ltp"}} |
        | /api/v1/cfg/outputs?layer=defaults          | /sacn/merge               | "htp"         |

      Examples: the other trees and the schema
        | path                                        | key                       | value         |
        | /api/v1/state                               | /outputs/sacn/locks       | {}            |
        | /api/v1/info/sessions                       |                           | []            |
        | /api/v1/schema/cfg/outputs/sacn             | /properties/merge/enum    | ["htp", "ltp"] |

    @F-74
    Scenario Outline: A schema describes a value in the language of the client
      When a client sends GET /api/v1/schema/cfg/outputs/artnet/poll_interval<query> with the header Accept-Language: <languages>
      Then the answer has the status 200
      And the answer has "/title" with the value <title>
      And the answer has "/x-unit" with the value "ms"
      And the answer has a text in "/description"

      Examples:
        | query    | languages            | title             |
        |          | en                   | "Poll interval"   |
        |          | de-CH,de;q=0.9,en    | "Abfrageabstand"  |
        |          | en,de;q=0.8          | "Poll interval"   |
        | ?lang=de | en                   | "Abfrageabstand"  |
        | ?lang=en | de                   | "Poll interval"   |
        |          | tlh                  | "Poll interval"   |

    @F-70
    Scenario: A path is a JSON Pointer
      In a path, "~1" stands for "/" and "~0" for "~".

      When a client sets "/usb_dmx/devices/a~1b~0c" to {"universes": [7]}
      Then the change is accepted
      When a client sends GET /api/v1/cfg/usb_dmx/devices/a~1b~0c/universes
      Then the answer has "" with the value [7]

    Scenario Outline: A value that a layer does not have
      When a client sends GET /api/v1/cfg/outputs/sacn/merge?layer=<layer>
      Then the answer has the status 200
      And the answer has "" with the value null

      Examples:
        | layer  |
        | stored |
        | flags  |

  Rule: Writing

    @F-70 @F-71
    Scenario: A merge patch
      Given the setting "/outputs/artnet/sync" is true
      When a client sends PATCH /api/v1/cfg/outputs/artnet with the body {"strict": true, "sync": null}
      Then the answer has "/strict" with the value true
      And the answer has "/sync" with the value false
      And the stored layer has "/outputs/artnet" with the value {"strict": true}

    Scenario: Lists are replaced
      Given the setting "/server/api_hosts" is ["a.example", "b.example"]
      When a client sets "/server/api_hosts" to ["c.example"]
      Then "/server/api_hosts" is ["c.example"]

    @F-70
    Scenario: The info tree cannot be written
      When a client sends PATCH /api/v1/info/server with the body {"name": "x"}
      Then the answer has the status 405 and the code read_only

    Scenario: A patch of the state is checked as a whole
      Given universe 5 of the sACN output has the exclusive range 1 to 10 with on_loss "hold"
      And the sACN range 1 to 10 of universe 5 by multicast is locked
      And a client notes "/state/outputs/sacn/locks"
      When a client sends PATCH /api/v1/state/outputs/sacn/locks with the body {"5:1-10@239.255.0.5:5568": null, "6:1-10@239.255.0.6:5568": 1}
      Then the answer has the status 400 and the code validation_failed
      And "/state/outputs/sacn/locks" is as noted

  Rule: Two clients at once

    @F-70
    Scenario: Revisions
      Each answer with settings has their revision in the header ETag.

      Given a client notes the revision of the settings
      When a client sets "/server/name" to "one"
      Then the revision is 1 higher
      When a client sets "/server/name" to "two"
      Then the revision is 2 higher

    @F-70
    Scenario: A write that is out of date
      Given a client notes the revision of the settings
      And a client sets "/server/name" to "one"
      When a client sends PATCH /api/v1/cfg with If-Match the noted revision and the body {"server": {"name": "two"}}
      Then the answer has the status 412 and the code stale_revision
      And the answer has the noted revision as "expected" and the present one as "actual"
      And "/server/name" is "one"

    @F-70
    Scenario: A write that is up to date
      Given a client notes the revision of the settings
      When a client sends PATCH /api/v1/cfg with If-Match the noted revision and the body {"server": {"name": "two"}}
      Then the answer has the status 200
      And "/server/name" is "two"

    @F-70
    Scenario: A revision of an earlier process
      Given a client notes the revision of the settings
      When the server program starts again
      And a client sends PATCH /api/v1/cfg with If-Match the noted revision and the body {"server": {"name": "two"}}
      Then the answer has the status 412 and the code stale_revision

    @F-70
    Scenario Outline: State and info have no revision
      When a client sends GET /api/v1/<tree>
      Then the answer has no header ETag

      Examples:
        | tree  |
        | state |
        | info  |

    @F-70
    Scenario: If-Match on the state
      Given universe 5 of the sACN output has the exclusive range 1 to 10 with on_loss "hold"
      And the sACN range 1 to 10 of universe 5 by multicast is locked
      And a client notes "/state/outputs/sacn/locks"
      When a client sends PATCH /api/v1/state/outputs/sacn/locks with If-Match "5" and the body {"5:1-10@239.255.0.5:5568": null}
      Then the answer has the status 412 and the code no_revision
      And "/state/outputs/sacn/locks" is as noted
      When a client sends PATCH /api/v1/state/outputs/sacn/locks with If-Match * and the body {"5:1-10@239.255.0.5:5568": null}
      Then the answer has the status 200
      And "/state/outputs/sacn/locks" is {}

    @F-70
    Scenario: The state last changed with a restart
      Given the server runs
      When a client restarts the server
      Then "/state/last_updated" is the time of this event
      When the server program starts again
      Then "/state/last_updated" is the time of this event

    @F-70
    Scenario: The state last changed with a lock or a held universe
      Given universe 5 of the sACN output has the exclusive range 1 to 10 with on_loss "hold"
      When client A sends sACN universe 5 by multicast with level 100
      And client A disconnects
      Then "/state/last_updated" is the time of this event
      When a client removes the entry "/outputs/sacn/locks/5:1-10@239.255.0.5:5568" of the state
      Then "/state/last_updated" is the time of this event
      When client B sends sACN universe 5 by multicast with level 100
      Then "/state/last_updated" is the time of this event

  Rule: Errors

    @F-70
    Scenario Outline: The body cannot be used
      When a client sends PATCH /api/v1/cfg with the body <body>
      Then the answer has the status 400 and the code <code>

      Examples:
        | body                          | code              |
        | {"server":                    | bad_json          |
        | {"server": {"port": "x"}}     | validation_failed |

    @F-70
    Scenario: A body that is nested too deep
      When a client sends PATCH /api/v1/cfg with a body of 34 objects inside each other
      Then the answer has the status 400 and the code bad_json

    @F-70
    Scenario Outline: The request cannot be answered
      When a client sends GET <path>
      Then the answer has the status <status> and the code <code>

      Examples:
        | path                      | status | code      |
        | /api/v1/cfg?layer=other   | 400    | bad_query |
        | /api/v1/cfg/nothing       | 404    | not_found |
        | /api/v1/nothing           | 404    | not_found |

    @F-70 @F-71
    Scenario: The settings cannot be saved
      Given nothing can be written to the state directory
      When a client sets "/server/name" to "stage"
      Then the answer has the status 500 and the code internal

    @F-70
    Scenario: Form of an error
      "code" and "params" are for programs, "message" is English text.

      When a client sends PATCH /api/v1/cfg with the body {"server": {"port": 70000}, "outputs": {"sacn": {"merge": "xtp"}}}
      Then the answer has "/error/code" with the value "validation_failed"
      And the answer has "/error/params" with the value {"count": 2}
      And the answer has a text in "/error/message"
      And the answer has "/error/details/0/path" with the value "/server/port"
      And the answer has "/error/details/0/code" with the value "maximum"
      And the answer has "/error/details/0/params" with the value {"value": 70000, "limit": 65535}
      And the answer has a text in "/error/details/0/message"
      And the answer has "/error/details/1/path" with the value "/outputs/sacn/merge"
      And the answer has "/error/details/1/params" with the value {"value": "xtp", "allowed": ["htp", "ltp"]}

    Scenario: A text that is no UTF-8
      When a client sends GET /api/v1/cfg/%FF%FE
      Then the answer has the status 404 and the code not_found

    Scenario: A large body
      When a client sends PATCH /api/v1/cfg with a body of 1048577 bytes
      Then the answer has the status 413

  Rule: Who may use the API

    @F-72
    Scenario: Limit it to one address
      Given the server runs
      And port 4516 of 10.0.0.1 accepts connections from another computer
      When a client sets "/server/bind_address" to "127.0.0.1"
      And a client sends POST /api/v1/restart
      Then port 4515 of 10.0.0.1 accepts nothing from another computer
      And port 4516 of 10.0.0.1 accepts nothing from another computer
      And port 4515 of 127.0.0.1 accepts connections from the server's computer
      And port 4516 of 127.0.0.1 accepts connections from the server's computer

    @F-72
    Scenario Outline: Names of the server
      When a client sends GET /api/v1/info/server with the header Host: <host>
      Then the answer has the status <status>

      Examples:
        | host                                  | status |
        | 10.0.0.5:4516                         | 200    |
        | [fd00::5]:4516                        | 200    |
        | localhost:4516                        | 200    |
        | stage-pc:4516                         | 200    |
        | stage-pc.local:4516                   | 200    |
        | stage-pc.lan:4516                     | 200    |
        | stage-pc.internal:4516                | 200    |
        | stage-pc.home.arpa:4516               | 200    |
        | stage.example.org:4516                | 403    |

    @F-72
    Scenario: Further names
      Given the setting "/server/api_hosts" is ["stage.example.org"]
      When a client sends GET /api/v1/info/server with the header Host: stage.example.org:4516
      Then the answer has the status 200

    @F-72
    Scenario Outline: A web page in a browser
      When a client sends GET /api/v1/info/server with the header Origin: <origin>
      Then the answer has the status <status>

      Examples: a page of the server itself, and one of another site
        | origin                   | status |
        | http://10.0.0.1:4516     | 200    |
        | http://evil.example.org  | 403    |

    @F-72 @not_built
    Scenario: Access rules
      # PLAN.org phase 12: still to be decided.
      Then the server has no users, passwords or rights

  Rule: The web app

    @F-73
    Scenario: The start page
      The server serves its web app at the port of the API. The app uses the
      API as any other client does.

      When a browser opens the page / of the server
      Then it gets the web app

  Rule: The server itself

    @F-02
    Scenario Outline: Every answer names the server
      When a client sends GET <path>
      Then the answer has the server's ID in the header X-WSC-Server-Id

      Examples:
        | path                 |
        | /api/v1/cfg          |
        | /api/v1/nothing      |

    Scenario: The port is in use
      Given the server runs
      And another program has TCP port 4600 of the server's computer
      When a client sets "/server/api_port" to 4600
      And a client restarts the server
      Then "/info/server/last_restart" has an error with "cannot listen for the API on"
