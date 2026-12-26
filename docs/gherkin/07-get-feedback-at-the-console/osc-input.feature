# Sources: FUNCTIONAL.org F-40, F-41, ADAPTERS.org "OscToWsc", CONFIG.org;
# src/translators/osc/*, src/osc/osc.cc
Feature: OSC input as feedback

  Background:
    Given "/inputs/osc/port" is 9001

  Rule: Receiving

    @F-40
    Scenario: Off until configured
      Given "/inputs/osc/port" is 0
      Then the server listens for no OSC

    @F-40
    Scenario: Messages and bundles
      When a bundle with several messages arrives
      Then each message becomes one feedback message, and the time of the bundle is ignored
      And bundles inside of bundles are read down to 8 levels

    @F-40
    Scenario: From any sender on any interface
      When a device sends an OSC message to port 9001
      Then the sessions get it with the IP address of the device as "from"

    Scenario: The port is in use
      Given the port cannot be opened
      Then the start with these settings fails, and the rules of a failed start apply

  Rule: The WSC address

    @F-40 @F-56
    Scenario: The map of the output is read backwards
      Given a map entry for the parameter "audio.channel.INDEX.level" with the path "/ch/{index}/fader"
      When a device sends "/ch/3/fader" with 0.5
      Then the sessions get {"source": "osc", "from": "10.0.0.9", "address": "audio.channel.3.level", "value": 0.5}

    @F-56
    Scenario: The entry has a destination
      Given a map entry with the destination "10.0.0.9:8000"
      Then it matches messages from 10.0.0.9 with any port, and from no other address

    @F-40
    Scenario Outline: Without a map entry
      When a device sends "<path>" without an argument
      Then the sessions get <keys>

      Examples:
        | path                    | keys                                               |
        | /lighting/cue/42/START  | "address": "lighting.cue.42", "action": "start"    |
        | /audio/channel/3/level  | "address": "audio.channel.3.level"                 |
        | /mixer/3/fader          | "path": "/mixer/3/fader"                           |
        | /lighting               | "path": "/lighting"                                |

  Rule: Arguments

    @F-40
    Scenario Outline: Value
      When a message with <arguments> arrives
      Then "value" is <value>

      Examples:
        | arguments                      | value                  |
        | no argument                    | missing                |
        | the int32 5                    | 5                      |
        | the float32 0.5                | 0.5                    |
        | the string "on"                | "on"                   |
        | the type tag T                 | true                   |
        | a blob, a time tag, N or I     | null                   |
        | the int32 1 and the string "a" | [1, "a"]               |

    @F-44
    Scenario Outline: Events and values
      Then <message> is <kind>

      Examples:
        | message                                     | kind     |
        | a message without an argument               | an event |
        | a message for a cue                         | an event |
        | a message with an argument, not for a cue   | a value  |

  Rule: What is dropped

    @D-48
    Scenario Outline: Messages that are dropped
      When <message> arrives
      Then no session gets it

      Examples:
        | message                                                   |
        | a datagram that is no OSC                                 |
        | a message with an unknown argument type                   |
        | a datagram that is too large for the receive buffer       |
        | a path of more bytes than "/limits/osc_path_bytes"        |
