# Sources: FUNCTIONAL.org F-70, F-71, CONFIG.org, D-39, D-48;
# src/config/*, src/app/settings.cc, settings.h
Feature: Settings
  All settings are one JSON tree, "cfg". The operator changes it through the
  API, and the server keeps it across restarts. The tree "state" has the values
  of the running server that a client may change, and "info" has facts.

  @D-39
  Scenario: The server does not change the settings by itself
    Given a client notes the revision of the settings
    When a client restarts the server
    And client A sends sACN universe 5 by multicast with level 100
    Then the revision is 0 higher
    And there is no file "config.json" in the state directory

  Rule: Each value comes from a layer

    @F-71 @D-39
    Scenario: The default
      Then "/outputs/sacn/loss_action" is "hold"

    @F-71 @D-39
    Scenario: The command line counts before the default
      Given the command line has "--sacn_loss_action=release"
      Then "/outputs/sacn/loss_action" is "release"

    @F-71 @D-39
    Scenario: The stored value counts before the command line
      Given the command line has "--sacn_loss_action=release"
      And the setting "/outputs/sacn/loss_action" is "hold"
      Then "/outputs/sacn/loss_action" is "hold"

    @D-39
    Scenario: A flag that is set to its default
      Given the command line has "--sacn_merge=htp"
      Then the flags layer has "/outputs/sacn/merge" with the value null

    @D-39
    Scenario: Remove a stored value
      Given the command line has "--sacn_loss_action=release"
      And the setting "/outputs/sacn/loss_action" is "hold"
      When a client sets "/outputs/sacn/loss_action" to null
      Then the change is accepted
      And the stored layer has "/outputs/sacn/loss_action" with the value null
      And "/outputs/sacn/loss_action" is "release"

  Rule: A change is checked, saved and then applied

    @F-71
    Scenario: All or nothing
      When a client sends PATCH /api/v1/cfg with the body {"server": {"name": "stage", "port": 70000}, "outputs": {"sacn": {"merge": "xtp"}}}
      Then the answer has the status 400 and the code validation_failed
      And the answer has "/error/params/count" with the value 2
      And the stored layer has "/server/name" with the value null

    @F-71
    Scenario: A change is written to the state directory
      When a client sets "/server/name" to "stage"
      Then the file "config.json" has "/server/name" with the value "stage"
      When the server program starts again
      Then "/server/name" is "stage"

    @F-71
    Scenario: The disk is full
      Given a client sets "/server/name" to "stage"
      And nothing can be written to the state directory
      When a client sets "/server/name" to "other"
      Then the answer has the status 500 and the code internal
      And "/server/name" is still "stage"

    @unit
    Scenario: A crash while saving
      Then "config.json" is always the old or the new file, never a part

    Scenario: Nothing changed
      Given a client sets "/server/name" to "stage"
      And a client notes the revision of the settings
      When a client sets "/server/name" to "stage"
      Then the change is accepted
      And the revision is 0 higher

    @F-71
    Scenario Outline: Codes of refused values
      When a client sets "<path>" to <value>
      Then the change is refused with the code <code>

      Examples:
        | path                      | value                                     | code                 |
        | /server/port              | "4515"                                    | type                 |
        | /outputs/sacn/merge       | "xtp"                                     | enum                 |
        | /server/port              | -1                                        | minimum              |
        | /server/port              | 65536                                     | maximum              |
        | /server/name              | ""                                        | minLength            |
        | /outputs/wsc/next         | "http://10.0.0.2"                         | pattern              |
        | /outputs/sacn/ranges      | {"1": [{"first": 1, "last": 2}]}          | required             |
        | /server/colour            | "red"                                     | additionalProperties |

    @F-71
    Scenario: A text that is too long
      When a client sets "/server/name" to a text of 63 characters
      Then the change is accepted
      When a client sets "/server/name" to a text of 64 characters
      Then the change is refused with the code maxLength

    @F-71
    Scenario: A list or a table that is too large
      When a client sets "/server/api_hosts" to a list of 17 times "a.example"
      Then the change is refused with the code maxItems
      When a client sets "/usb_dmx/devices" to a table of 65 keys with {"rdm": false}
      Then the change is refused with the code maxProperties

    Scenario: Every setting has limits
      Then every value of the settings has a largest size in the schema

  Rule: Most settings wait for a restart

    @F-71 @D-48
    Scenario Outline: A setting that applies at once
      When a client sets "<path>" to <value>
      Then the change is accepted
      And "<path>" does not wait for a restart

      Examples:
        | path                          | value                   |
        | /server/name                  | "stage"                 |
        | /server/keepalive_id          | false                   |
        | /server/interfaces            | ["net0"]                |
        | /outputs/artnet/poll_interval | 5000                    |
        | /outputs/sacn/max_rate        | 30                      |
        | /outputs/artnet/partial_dmx   | true                    |
        | /outputs/artnet/universes     | {"3": {"max_rate": 20}} |
        | /discovery/osc_refresh        | 30                      |
        | /discovery/osc_timeout        | 1000                    |
        | /limits/streams               | 2000                    |

    @F-71 @D-48
    Scenario Outline: A setting that applies at the next restart
      "api" says that the API restarts too, and its clients have to reconnect.

      When a client sets "<path>" to <value>
      Then the change is accepted
      And "<path>" waits for a restart, "api" being <api>
      And "/info/config/api_restart" is <api>

      Examples:
        | path                                | value                          | api   |
        | /server/port                        | 4600                           | false |
        | /server/api_port                    | 4601                           | true  |
        | /server/bind_address                | "10.0.0.1"                     | true  |
        | /server/api_hosts                   | ["stage.example.org"]          | true  |
        | /server/max_event_streams           | 2                              | true  |
        | /outputs/sacn/merge                 | "ltp"                          | false |
        | /outputs/osc/map                    | [{"address": "audio.level", "message": "param", "path": "/level"}] | false |
        | /inputs/sacn/routes                 | ["1:5"]                        | false |
        | /usb_dmx/devices                    | {"EN1": {"universes": [1]}}    | false |

    @F-71 @D-39
    Scenario: What waits for a restart
      When a client sets "/server/port" to 4600
      Then "/info/config/pending_restart" is [{"path": "/server/port", "saved": 4600, "running": 4515, "api": false}]
      When a client restarts the server
      Then "/info/config/pending_restart" is []
      And "/info/server/port" is 4600

  Rule: The settings and their values

    @F-70
    Scenario Outline: Numbers
      Then "<path>" is <default>
      When a client sets "<path>" to <least>
      Then the change is accepted
      When a client sets "<path>" to one less than <least>
      Then the change is refused with the code minimum
      When a client sets "<path>" to <most>
      Then the change is accepted
      When a client sets "<path>" to one more than <most>
      Then the change is refused with the code maximum

      Examples: 0 is any free port
        | path                          | default | least | most  |
        | /server/port                  | 4515    | 0     | 65535 |
        | /server/api_port              | 4516    | 0     | 65535 |

      Examples: 0 is no port
        | path                          | default | least | most  |
        | /inputs/osc/port              | 0       | 0     | 65535 |

      Examples: 0 is no limit
        | path                   | default | least | most |
        | /outputs/osc/max_rate  | 250     | 0     | 1000 |
        | /outputs/midi/max_rate | 250     | 0     | 1000 |

      Examples: others
        | path                          | default | least | most  |
        | /server/max_event_streams     | 4       | 0     | 64    |
        | /outputs/sacn/max_rate        | 44      | 1     | 44    |
        | /outputs/sacn/min_rate        | 1       | 1     | 44    |
        | /outputs/artnet/poll_interval | 2500    | 1000  | 10000 |
        | /outputs/artnet/max_rate      | 44      | 1     | 44    |
        | /outputs/artnet/min_rate      | 1       | 1     | 44    |
        | /outputs/dmx512/max_rate      | 44      | 1     | 44    |
        | /outputs/dmx512/min_rate      | 1       | 1     | 44    |
        | /discovery/osc_refresh        | 60      | 5     | 86400 |
        | /discovery/osc_timeout        | 2000    | 100   | 30000 |

    @F-70
    Scenario Outline: The lowest rate of the events is not above the highest
      Then "<path>/min_rate" is 0
      When a client sets "<path>/min_rate" to 250
      Then the change is accepted
      When a client sets "<path>/min_rate" to 251
      Then the change is refused with the code min_above_max
      When a client sets "<path>" to {"max_rate": 1000, "min_rate": 1001}
      Then the change is refused with the code maximum

      Examples:
        | path          |
        | /outputs/osc  |
        | /outputs/midi |

    @F-70
    Scenario Outline: The lowest rate of a universe is not above the highest
      When a client sets "<path>" to {"max_rate": 20, "min_rate": 21}
      Then the change is refused with the code min_above_max

      Examples:
        | path            |
        | /outputs/sacn   |
        | /outputs/artnet |
        | /outputs/dmx512 |

    @F-70
    Scenario Outline: Choices
      Then "<path>" is <default>
      When a client sets "<path>" to <other>
      Then the change is accepted
      And "<path>" is <other>
      When a client sets "<path>" to <bad>
      Then the change is refused with the code <code>

      Examples:
        | path                          | default | other     | bad       | code |
        | /server/keepalive_id          | true    | false     | "no"      | type |
        | /inputs/sacn/enabled          | true    | false     | 0         | type |
        | /outputs/sacn/enabled         | true    | false     | 0         | type |
        | /outputs/sacn/merge           | "htp"   | "ltp"     | "latest"  | enum |
        | /outputs/sacn/loss_action     | "hold"  | "release" | "stop"    | enum |
        | /outputs/sacn/partial_dmx     | false   | true      | 1         | type |
        | /outputs/artnet/enabled       | true    | false     | 0         | type |
        | /outputs/artnet/merge         | "htp"   | "ltp"     | "latest"  | enum |
        | /outputs/artnet/loss_action   | "hold"  | "release" | "stop"    | enum |
        | /outputs/artnet/sync          | false   | true      | 1         | type |
        | /outputs/artnet/strict        | false   | true      | 1         | type |
        | /outputs/artnet/rdm           | true    | false     | 1         | type |
        | /outputs/artnet/partial_dmx   | false   | true      | 1         | type |
        | /outputs/dmx512/partial_dmx   | false   | true      | 1         | type |
        | /outputs/rdm/enabled          | false   | true      | 1         | type |
        | /outputs/wsc/find_peers       | true    | false     | 0         | type |
        | /discovery/enabled            | true    | false     | 0         | type |

    @F-70
    Scenario Outline: Texts and lists
      Then "<path>" is <default>
      When a client sets "<path>" to <good>
      Then the change is accepted
      When a client sets "<path>" to <bad>
      Then the change is refused with the code <code>

      Examples:
        | path                          | default   | good                   | bad                   | code        |
        | /server/api_hosts             | []        | ["stage.example.org"]  | ["stage:80"]          | pattern     |
        | /server/interfaces            | []        | ["net0"]               | [""]                  | minLength   |
        | /outputs/rdm/exclude          | []        | [0, 32767]             | [32768]               | maximum     |
        | /outputs/rdm/rdmnet_scope     | "default" | "stage"                | ""                    | minLength   |
        | /outputs/rdm/rdmnet_broker    | ""        | "10.0.0.2:8888"        | "10.0.0.2"            | bad_address |
        | /outputs/wsc/next             | ""        | "ws://10.0.0.2:4515"   | "10.0.0.2:4515"       | pattern     |
        | /outputs/wsc/peers            | []        | ["10.0.0.2:4516"]      | ["10.0.0.2"]          | pattern     |

    @F-70
    Scenario Outline: The address to listen on: "<text>"
      Empty means all network interfaces.

      Then "/server/bind_address" is ""
      When a client sets "/server/bind_address" to "<text>"
      Then the change is <result>

      Examples:
        | text          | result                            |
        | 10.0.0.1      | accepted                          |
        | fd00::1       | accepted                          |
        | localhost     | accepted                          |
        | stage         | refused with the code bad_address |
        | 10.0.0.300    | refused with the code bad_address |
        | 10.0.0.1:4515 | refused with the code bad_address |

    @F-70
    Scenario: The computer does not have the address to listen on
      When a client sets "/server/bind_address" to "10.0.0.77"
      Then the change is accepted
      When a client restarts the server
      Then "/info/server/last_restart" has an error with "10.0.0.77"

    @F-70
    Scenario: The name of the server is the name of the computer
      Then "/server/name" is the host name of the computer

    @F-70 @D-34
    Scenario Outline: A USB DMX interface
      When a client sets "/usb_dmx/devices/EN1" to <value>
      Then the change is <result>

      Examples:
        | value                                     | result                        |
        | {"kind": "auto", "universes": [0, 65535]} | accepted                      |
        | {"kind": "enttec_pro_2"}                  | refused with the code enum    |
        | {"universes": [65536]}                    | refused with the code maximum |
        | {"rdm": false, "rdm_timeout": 5}          | accepted                      |
        | {"rdm_timeout": 1000}                     | accepted                      |
        | {"rdm_timeout": 4}                        | refused with the code minimum |
        | {"rdm_timeout": 1001}                     | refused with the code maximum |

    @F-70 @D-34
    Scenario Outline: Defaults and sizes of a USB DMX interface
      Then the schema of "/usb_dmx/devices" has "/additionalProperties/properties/<key>" with the value <value>

      Examples:
        | key                 | value |
        | rdm/default         | true  |
        | rdm_timeout/default | 100   |
        | universes/maxItems  | 32    |

    Scenario Outline: Form of host:port
      When a client sets "/outputs/wsc/peers" to ["<text>"]
      Then the change is <result>

      Examples:
        | text                | result                            |
        | 10.0.0.2:4516       | accepted                          |
        | stage-b.lan:4516    | accepted                          |
        | [fd00::2]:4516      | accepted                          |
        | stage-b.lan         | refused with the code pattern     |
        | stage-b.lan:0       | refused with the code bad_address |
        | stage_b!:4516       | refused with the code bad_address |
        | 10.0.0.300:4516     | refused with the code bad_address |

  Rule: A damaged or old file does not lose settings silently

    @F-71
    Scenario: The file is no JSON object
      Given the file "config.json" in the state directory contains [1, 2]
      Then the server program ends at once with an error that says "is not a JSON object; fix or remove it"

    @F-71
    Scenario: Some values no longer fit
      Given the file "config.json" in the state directory contains {"outputs": {"sacn": {"merge": "xtp", "partial_dmx": true}}, "server": {"name": "stage"}}
      When the server runs
      Then the log says "dropping the stored values of /outputs/sacn"
      And "/outputs/sacn/merge" is "htp"
      And "/server/name" is "stage"
      And the file "config.json" has "/outputs/sacn/merge" with the value "xtp"
      And there is no file "config.json.bak" in the state directory
      When a client sets "/server/name" to "other"
      Then the file "config.json.bak" has "/outputs/sacn/merge" with the value "xtp"
      And the file "config.json" has "/server/name" with the value "other"

    Scenario: A setting that no longer exists
      Given the file "config.json" in the state directory contains {"inputs": {"sacn": {"interface": "eth0", "routes": ["1:5"]}}}
      When the server runs
      Then the log says "stored config /inputs/sacn/interface is no longer used"
      And "/inputs/sacn" is {"enabled": true, "routes": ["1:5"]}

    @D-26 @F-52
    Scenario Outline: What has no setting
      Neither the network interface of one protocol (F-52) nor the frame pool
      (D-26) can be chosen.

      When a client sets "<path>" to <value>
      Then the change is refused with the code additionalProperties

      Examples:
        | path                         | value  |
        | /outputs/sacn/interfaces     | ["a"]  |
        | /outputs/artnet/interfaces   | ["a"]  |
        | /inputs/sacn/interface       | "a"    |
        | /limits/max_pool_bytes       | 1000   |
