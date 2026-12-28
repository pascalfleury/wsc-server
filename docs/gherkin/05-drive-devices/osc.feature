# Sources: FUNCTIONAL.org F-50, F-56, F-17, ADAPTERS.org "Target mapping",
# CONFIG.org, D-24; src/outputs/osc/*, src/osc/osc.cc, src/app/settings.cc
Feature: OSC output
  Cues and parameters become OSC messages over UDP. A map can give each WSC
  address the path that the device expects.

  Rule: Destination

    @F-14 @F-50
    Scenario Outline: The IPv4 address <address> gets messages at <to>
      When client A sends CONTROL_CUE(lighting.cue.42 START) for OSC over UDP at <address>
      Then <to> gets the OSC message /lighting/cue/42/START

      Examples:
        | address       | to            |
        | 10.0.0.9:9000 | 10.0.0.9:9000 |
        | 10.0.0.9:0    | 10.0.0.9:8000 |

    @F-14 @F-50
    Scenario Outline: Other addresses are refused: <packet>
      OSC has no multicast. MC is in the folder 02, "Routing".

      When client A sends CONTROL_CUE(lighting.cue.42 START) for OSC over UDP <address>
      Then client A gets STATE_ERROR(VALIDATION_FAILED) with the text "OSC needs an IPv4 address"

      Examples:
        | packet     | address             |
        | IPv6       | at [fe80::1]:8000   |
        | HOSTNAME   | at host stage:8000  |

    @F-14 @F-50
    Scenario: No address is refused
      When client A sends CONTROL_CUE(lighting.cue.42 START) for OSC over UDP
      Then client A gets STATE_ERROR(VALIDATION_FAILED) with the text "OSC needs an IPv4 address"

    @F-11 @F-14
    Scenario Outline: OSC does not take <packet>
      The matrix of the WSC specification allows it, but OSC has no standard
      message for it.

      When client A sends <packet> for OSC over UDP at 10.0.0.9:8000
      Then client A gets STATE_ERROR(VALIDATION_FAILED)

      Examples:
        | packet          |
        | STREAM_CHANNELS |
        | STREAM_TIMECODE |

  Rule: Without a map entry the address is the path

    @F-56 @D-24
    Scenario Outline: Address in dot notation as path: <packet>
      When client A sends <packet> for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message <message>

      Examples:
        | packet                                      | message                                 |
        | CONTROL_CUE(lighting.cue.42 START)          | /lighting/cue/42/START                  |
        | CONTROL_CUE(lighting.cue.42 STOP)           | /lighting/cue/42/STOP                   |
        | CONTROL_PARAM(audio.channel.3.level = F32 0.5) | /audio/channel/3/level with float32 0.5 |

    Scenario: A custom text that OSC does not allow
      When client A sends the bytes 57534321 010100 2000 C000 00000007 0010 000A 000D 02 FE 09 6D61696E206C656674 00 01 15 01 01 0A000009 1F40 00
      Then client A gets STATE_ERROR(VALIDATION_FAILED) with the text "characters that OSC does not allow"

  Rule: The map gives other paths

    @F-56 @D-24
    Scenario: A cue with a map entry
      Given the setting "/outputs/osc/map" is [{"address": "lighting.cue.INDEX", "message": "cue", "action": "start", "path": "/eos/cue/{index}/fire"}]
      When client A sends CONTROL_CUE(lighting.cue.42 START) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /eos/cue/42/fire

    @F-56 @D-24
    Scenario: The action in the path
      Given the setting "/outputs/osc/map" is [{"address": "lighting.cue.INDEX", "message": "cue", "path": "/cue/{index}/{action}"}]
      When client A sends CONTROL_CUE(lighting.cue.7 RELEASE) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /cue/7/release

    @F-56
    Scenario Outline: The first entry that matches is used: <what>
      INDEX stands for any number. An entry can be for one action, and for one
      destination.

      Given the setting "/outputs/osc/map" is [{"address": "audio.cue.INDEX", "message": "cue", "path": "/other"}, {"address": "audio.level", "message": "cue", "path": "/cue"}, {"address": "audio.level", "message": "param", "destination": "10.0.0.9:9000", "path": "/to9000"}, {"address": "audio.level", "message": "param", "path": "/param"}, {"address": "video.cue.INDEX", "message": "cue", "action": "stop", "path": "/halt"}, {"address": "video.cue.INDEX", "message": "cue", "path": "/video"}, {"address": "video.cue.7", "message": "cue", "path": "/late"}]
      When client A sends <packet> for OSC over UDP at 10.0.0.9:<port>
      Then 10.0.0.9:<port> gets the OSC message <message>

      Examples:
        | what                    | packet                           | port | message                      |
        | the number of segments  | CONTROL_CUE(audio.cue.1.level START) | 8000 | /audio/cue/1/level/START     |
        | any number              | CONTROL_CUE(audio.cue.300 START) | 8000 | /other                       |
        | the kind: a cue         | CONTROL_CUE(audio.level START)   | 8000 | /cue                         |
        | the kind: a parameter   | CONTROL_PARAM(audio.level = U8 1) | 8000 | /param with int32 1         |
        | the destination         | CONTROL_PARAM(audio.level = U8 1) | 9000 | /to9000 with int32 1        |
        | the action              | CONTROL_CUE(video.cue.7 STOP)    | 8000 | /halt                        |
        | any other action        | CONTROL_CUE(video.cue.7 START)   | 8000 | /video                       |

  Rule: Values

    @F-56
    Scenario Outline: Without a type, the smallest OSC type that fits: <value>
      When client A sends CONTROL_PARAM(audio.level = <value>) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /audio/level with <argument>

      Examples:
        | value          | argument         |
        | U8 200         | int32 200        |
        | I32 -5         | int32 -5         |
        | U32 4000000000 | int64 4000000000 |
        | F32 0.5        | float32 0.5      |
        | BOOL true      | int32 1          |
        | BOOL false     | int32 0          |
        | STRING "hello" | string "hello"   |

    @F-56
    Scenario Outline: With the type <type>: <value>
      Given the setting "/outputs/osc/map" is [{"address": "audio.level", "message": "param", "path": "/level", "type": "<type>"}]
      When client A sends CONTROL_PARAM(audio.level = <value>) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /level with <argument>

      Examples:
        | type    | value   | argument       |
        | int32   | F32 1.6 | int32 2        |
        | float32 | U8 3    | float32 3      |
        | bool    | U8 1    | the type tag T |
        | bool    | U8 0    | the type tag F |

    @F-56
    Scenario Outline: A value that is not an int32: <value>
      Given the setting "/outputs/osc/map" is [{"address": "audio.level", "message": "param", "path": "/level", "type": "int32"}]
      When client A sends CONTROL_PARAM(audio.level = <value>) for OSC over UDP at 10.0.0.9:8000
      Then client A gets STATE_ERROR(VALIDATION_FAILED)

      Examples:
        | value          |
        | STRING "hello" |
        | U64 5000000000 |

    Scenario: A text with a 0 byte
      When client A sends CONTROL_PARAM(audio.level = STRING "a\0b") for OSC over UDP at 10.0.0.9:8000
      Then client A gets STATE_ERROR(VALIDATION_FAILED) with the text "0 byte"

    @F-50
    Scenario Outline: Form of a message: <what>
      It is the path, the type tags and the argument, each filled with 0 bytes to
      a multiple of 4.

      When client A sends <packet> for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the bytes <bytes>

      Examples:
        | what                | packet                            | bytes                                                          |
        | an argument         | CONTROL_PARAM(audio.level = F32 0.5) | 2F617564 696F2F6C 6576656C 00000000 2C660000 3F000000       |
        | a text              | CONTROL_PARAM(audio.level = STRING "on") | 2F617564 696F2F6C 6576656C 00000000 2C730000 6F6E0000   |
        | no argument         | CONTROL_CUE(audio.cue START)      | 2F617564 696F2F63 75652F53 54415254 00000000 2C000000          |

  Rule: The map is checked before it is saved
    What happens to machines when their source is lost is in the folder 04.

    @F-56 @F-71
    Scenario Outline: An entry is refused: <fault>
      When a client sets "/outputs/osc/map" to [<entry>]
      Then the change is refused with the code <code>

      Examples:
        | fault                                        | code            | entry                                                                                                                             |
        | the address does not begin with a domain     | bad_address     | {"address": "cue.INDEX", "message": "cue", "path": "/a"}                                                                          |
        | the destination is no IPv4 address           | bad_destination | {"address": "audio.cue", "message": "cue", "path": "/a", "destination": "desk:8000"}                                              |
        | the path does not begin with "/"             | bad_path        | {"address": "audio.cue", "message": "cue", "path": "a"}                                                                           |
        | the path has a space                         | bad_path        | {"address": "audio.cue", "message": "cue", "path": "/a b"}                                                                        |
        | the path has one of # * , ? [ ]              | bad_path        | {"address": "audio.cue", "message": "cue", "path": "/a*"}                                                                         |
        | more "{index}" than INDEX                    | bad_path        | {"address": "audio.cue.INDEX", "message": "cue", "path": "/{index}/{index}"}                                                      |
        | a parameter with "{action}" in the path      | bad_path        | {"address": "audio.level", "message": "param", "path": "/{action}"}                                                               |
        | a cue with a type                            | wrong_message   | {"address": "audio.cue", "message": "cue", "path": "/a", "type": "int32"}                                                         |
        | a cue with on_loss                           | wrong_message   | {"address": "audio.cue", "message": "cue", "path": "/a", "on_loss": "hold"}                                                       |
        | a parameter with an action                   | wrong_message   | {"address": "audio.level", "message": "param", "path": "/a", "action": "start"}                                                   |
        | a motion or env parameter without on_loss    | no_loss_action  | {"address": "env.level", "message": "param", "path": "/a"}                                                                        |
        | on_loss "safe_value" without safe_value      | bad_safe_value  | {"address": "env.level", "message": "param", "path": "/a", "type": "int32", "on_loss": "safe_value"}                              |
        | a safe_value of another type                 | bad_safe_value  | {"address": "env.level", "message": "param", "path": "/a", "type": "int32", "on_loss": "safe_value", "safe_value": "x"}           |

    Scenario: Size of the map
      Then the schema of "/outputs/osc/map" has "/maxItems" with the value 1024
