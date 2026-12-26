# Sources: FUNCTIONAL.org F-70, F-71, CONFIG.org, D-39, D-48;
# src/config/*, src/app/settings.cc, settings.h
Feature: Settings
  All settings are one JSON tree, "cfg". The operator changes it through the
  API, and the server keeps it across restarts.

  Rule: Three trees

    @F-70 @D-39
    Scenario Outline: What each tree holds
      Then the tree "<tree>" holds <content> and is written by <writer>

      Examples:
        | tree  | content                                             | writer                           |
        | cfg   | the settings that the operator chose                | the API and the command line     |
        | state | values of the running server that a client may change | the API and the server         |
        | info  | facts that can only be read                         | the server                       |

    @D-39
    Scenario: The server does not change the settings by itself
      Then "cfg" changes only when the operator asks for it

  Rule: Each value comes from a layer

    @F-71 @D-39
    Scenario Outline: The first layer that has the value counts
      Given a value with the default 1, <flag> on the command line and <stored>
      Then the server uses <used>

      Examples:
        | flag   | stored    | used |
        | none   | none      | 1    |
        | 2      | none      | 2    |
        | 2      | 3 stored  | 3    |
        | none   | 3 stored  | 3    |

    @D-39
    Scenario: A flag that is set to its default
      When the server starts with "--sacn_merge=htp"
      Then the flags layer has no value for it

    @D-39
    Scenario: Remove a stored value
      When a client patches a setting with null
      Then the stored value is gone, and the flag or the default counts again

  Rule: A change is checked, saved and then applied

    @F-71
    Scenario: All or nothing
      When a client sends a patch with one good and one bad value
      Then nothing changes, and the answer lists every value that was refused

    @F-71
    Scenario: Saved before applied
      When a client changes a setting
      Then it is written to "config.json" in the state directory, and only then the server uses it

    @F-71
    Scenario: The disk is full
      Given "config.json" cannot be written
      When a client changes a setting
      Then the answer has the code internal and the setting does not change

    Scenario: A crash while saving
      Then "config.json" is always the old or the new file, never a part

    Scenario: Nothing changed
      When a client sends a value that is already stored
      Then the revision stays the same and nothing is written

    @F-71
    Scenario Outline: Codes of refused values
      When a client sends a value that <fault>
      Then the change is refused with the code <code>

      Examples:
        | fault                             | code                 |
        | has the wrong JSON type           | type                 |
        | is none of the allowed ones       | enum                 |
        | is too small                      | minimum              |
        | is too large                      | maximum              |
        | is too short a text               | minLength            |
        | is too long a text                | maxLength            |
        | does not have the needed form     | pattern              |
        | misses a key that must be there   | required             |
        | has a key that nobody knows       | additionalProperties |
        | is a list with too many items     | maxItems             |
        | is an object with too many keys   | maxProperties        |

    Scenario: Every setting has limits
      Then each text, number, list and table of the settings has a largest size in its schema

  Rule: Most settings wait for a restart

    @F-71 @D-48
    Scenario Outline: When a setting applies
      When a client changes "<path>"
      Then it applies <when>

      Examples:
        | path                                | when                                |
        | /server/name                        | at once                             |
        | /server/keepalive_id                | at once                             |
        | /server/interfaces                  | at once, within 5 seconds           |
        | /outputs/artnet/poll_ms             | at once                             |
        | /outputs/sacn/max_rate_hz           | at once                             |
        | /outputs/artnet/partial_dmx         | at once                             |
        | /outputs/artnet/universes           | at once                             |
        | /discovery/osc_refresh_s            | at once                             |
        | /discovery/osc_timeout_ms           | at once                             |
        | /limits/streams                     | at once                             |
        | /server/port                        | at the next restart                 |
        | /server/api_port                    | at the next restart, with the API   |
        | /server/bind_address                | at the next restart, with the API   |
        | /server/api_hosts                   | at the next restart, with the API   |
        | /server/max_event_streams           | at the next restart, with the API   |
        | /outputs/sacn/merge                 | at the next restart                 |
        | /outputs/osc/map                    | at the next restart                 |
        | /inputs/sacn/routes                 | at the next restart                 |
        | /usb_dmx/devices                    | at the next restart                 |

    @F-71 @D-39
    Scenario: What waits for a restart
      Given a client changed "/server/port" from 4515 to 4600
      When a client reads "/api/v1/info/config"
      Then "pending_restart" has the path, the saved value 4600, the running value 4515 and "api": false

  Rule: The settings and their values

    @F-70
    Scenario Outline: Server, outputs, inputs and discovery
      Then "<path>" is <values> and starts as <default>

      Examples:
        | path                          | values                                   | default       |
        | /server/name                  | 1 to 63 characters                       | the host name |
        | /server/keepalive_id          | true or false                            | true          |
        | /server/port                  | 0 to 65535, 0 for any free port          | 4515          |
        | /server/api_port              | 0 to 65535, 0 for any free port          | 4516          |
        | /server/bind_address          | an IP address, or empty for all          | empty         |
        | /server/api_hosts             | up to 16 host names                      | empty         |
        | /server/max_event_streams     | 0 to 64                                  | 4             |
        | /server/interfaces            | up to 64 names, empty for all            | empty         |
        | /outputs/sacn/merge           | "htp" or "ltp"                           | "htp"         |
        | /outputs/sacn/loss_action     | "hold" or "release"                      | "hold"        |
        | /outputs/sacn/max_rate_hz     | 1 to 44                                  | 44            |
        | /outputs/sacn/min_rate_hz     | 1 to 44, not above max_rate_hz           | 1             |
        | /outputs/sacn/partial_dmx     | true or false                            | false         |
        | /outputs/artnet/enabled       | true or false                            | true          |
        | /outputs/artnet/merge         | "htp" or "ltp"                           | "htp"         |
        | /outputs/artnet/loss_action   | "hold" or "release"                      | "hold"        |
        | /outputs/artnet/sync          | true or false                            | false         |
        | /outputs/artnet/strict        | true or false                            | false         |
        | /outputs/artnet/poll_ms       | 1000 to 10000                            | 2500          |
        | /outputs/artnet/max_rate_hz   | 1 to 44                                  | 44            |
        | /outputs/artnet/min_rate_hz   | 1 to 44, not above max_rate_hz           | 1             |
        | /outputs/artnet/partial_dmx   | true or false                            | false         |
        | /outputs/dmx512/max_rate_hz   | 1 to 44                                  | 44            |
        | /outputs/dmx512/min_rate_hz   | 1 to 44, not above max_rate_hz           | 1             |
        | /outputs/dmx512/partial_dmx   | true or false                            | false         |
        | /outputs/osc/max_rate_hz      | 0 to 1000, 0: no limit                   | 250           |
        | /outputs/osc/min_rate_hz      | 0 to 1000, not above max_rate_hz         | 0             |
        | /outputs/midi/max_rate_hz     | 0 to 1000, 0: no limit                   | 250           |
        | /outputs/midi/min_rate_hz     | 0 to 1000, not above max_rate_hz         | 0             |
        | /outputs/rdm/enabled          | true or false                            | false         |
        | /outputs/rdm/exclude          | Port-Addresses, 0 to 32767               | empty         |
        | /outputs/rdm/rdmnet_scope     | 1 to 62 bytes                            | "default"     |
        | /outputs/rdm/rdmnet_broker    | host:port, or empty to search            | empty         |
        | /outputs/wsc/next             | ws://host:port, or empty                 | empty         |
        | /outputs/wsc/peers            | up to 64 host:port                       | empty         |
        | /outputs/wsc/find_peers       | true or false                            | true          |
        | /inputs/osc/port              | 0 to 65535, 0 for none                   | 0             |
        | /discovery/enabled            | true or false                            | true          |
        | /discovery/osc_refresh_s      | 5 to 86400                               | 60            |
        | /discovery/osc_timeout_ms     | 100 to 30000                             | 2000          |

    @F-70 @D-34
    Scenario Outline: A USB DMX interface
      Then an entry of "/usb_dmx/devices" has "<key>" with <values>

      Examples:
        | key            | values                                          |
        | kind           | "auto" or one of the kinds of interfaces        |
        | universes      | up to 32 universes, 0 to 65535                  |
        | rdm            | true or false, at first true                    |
        | rdm_timeout_ms | 5 to 1000, at first 100                         |

    Scenario Outline: Form of host:port
      When a client saves the peer "<text>"
      Then the change is <result>

      Examples:
        | text                | result                            |
        | 10.0.0.2:4516       | accepted                          |
        | stage-b.lan:4516    | accepted                          |
        | [fd00::2]:4516      | accepted                          |
        | stage-b.lan         | refused with the code bad_address |
        | stage-b.lan:0       | refused with the code bad_address |
        | stage_b!:4516       | refused with the code bad_address |
        | 10.0.0.300:4516     | refused with the code bad_address |

  Rule: A damaged or old file does not lose settings silently

    @F-71
    Scenario: The file is no JSON object
      Given "config.json" is not a JSON object
      When the server starts
      Then the start fails with a message that says to fix or remove it

    @F-71
    Scenario: Some values no longer fit
      Given "config.json" was changed by hand and has a bad value in "/outputs/sacn"
      When the server starts
      Then the log says why, and the stored values of "/outputs/sacn" are not used
      And all other stored values are used
      And the file keeps the bad values until the next change
      And before that change is saved, the file is copied to "config.json.bak"

    Scenario: A setting that no longer exists
      Given "config.json" has the old key "interface" of "/inputs/sacn"
      Then it is left out with a warning, and the rest is used

    @D-26 @doc_differs
    Scenario Outline: Settings that the documents name but do not exist
      When a client reads the schema of "cfg"
      Then it finds no setting for <what>

      Examples:
        | what                                                  |
        | the network interface of one protocol (F-52)          |
        | the sizes and times of the frame pool (D-26)          |
