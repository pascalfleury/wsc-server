# Sources: FUNCTIONAL.org F-50, F-56, F-17, ADAPTERS.org "Target mapping",
# CONFIG.org, D-24; src/outputs/osc/*, src/osc/osc.cc, src/app/settings.cc
Feature: OSC output
  Cues and parameters become OSC messages over UDP. A map can give each WSC
  address the path that the device expects.

  Rule: Destination

    @F-14 @F-50
    Scenario Outline: Address of the device
      When a client sends a cue to OSC over UDP with <address>
      Then the result is <result>

      Examples:
        | address                        | result                         |
        | the IPv4 address 10.0.0.9:9000 | a message to 10.0.0.9:9000     |
        | the IPv4 address 10.0.0.9:0    | a message to 10.0.0.9:8000     |
        | no address                     | STATE_ERROR(VALIDATION_FAILED) |
        | an IPv6 address                | STATE_ERROR(VALIDATION_FAILED) |
        | a HOSTNAME address             | STATE_ERROR(VALIDATION_FAILED) |

    @F-17
    Scenario: Multicast is not possible
      When a client sends a cue with MC = 1 and an IPv4 address
      Then it goes to that address and the log warns "OSC has no multicast"

    @F-11 @F-14
    Scenario Outline: Messages that OSC does not take here
      # The matrix of the WSC specification allows them; OSC has no standard
      # message for them.
      When a client sends <type> to OSC over UDP
      Then the server answers STATE_ERROR(VALIDATION_FAILED)

      Examples:
        | type            |
        | STREAM_CHANNELS |
        | STREAM_TIMECODE |

  Rule: Without a map entry the address is the path

    @F-56 @D-24
    Scenario Outline: Address in dot notation as path
      Given no map entry matches
      When a client sends <message>
      Then the device gets the path "<path>" with <arguments>

      Examples:
        | message                                      | path                     | arguments            |
        | the cue lighting.cue.42 with the action START | /lighting/cue/42/START  | no argument          |
        | the cue lighting.cue.42 with the action STOP  | /lighting/cue/42/STOP   | no argument          |
        | the parameter audio.channel.3.level = F32 0.5 | /audio/channel/3/level  | the float 0.5        |

    Scenario: A custom text that OSC does not allow
      When a client sends an address with a custom segment "main left"
      Then the server answers STATE_ERROR(VALIDATION_FAILED)

  Rule: The map gives other paths

    @F-56 @D-24
    Scenario: A cue with a map entry
      Given the map
        """
        [{"address": "lighting.cue.INDEX", "message": "cue", "action": "start", "path": "/eos/cue/{index}/fire"}]
        """
      When a client sends the cue lighting.cue.42 with the action START
      Then the device gets "/eos/cue/42/fire" without an argument

    @F-56 @D-24
    Scenario: The action in the path
      Given a map entry for "lighting.cue.INDEX" with the path "/cue/{index}/{action}"
      When a client sends the cue lighting.cue.7 with the action RELEASE
      Then the device gets "/cue/7/release"

    @F-56
    Scenario Outline: Which entry is used
      Given a map with several entries
      Then the first one that matches <what> is used

      Examples:
        | what                                                                   |
        | the address, with INDEX for any number and the same number of segments |
        | the kind of message, "cue" or "param"                                  |
        | the action, if the entry has one                                       |
        | the destination, if the entry has one                                  |

  Rule: Values

    @F-56
    Scenario Outline: Without a type, the smallest OSC type that fits
      When a client sends a parameter with <value>
      Then its argument is <argument>

      Examples:
        | value                    | argument          |
        | U8 200                   | int32 200         |
        | I32 -5                   | int32 -5          |
        | U32 4000000000           | int64 4000000000  |
        | F32 0.5                  | float32 0.5       |
        | BOOL true                | int32 1           |
        | BOOL false               | int32 0           |
        | STRING "hello"           | string "hello"    |

    @F-56
    Scenario Outline: With a type
      Given a map entry with the type "<type>"
      When a client sends a parameter with <value>
      Then the result is <result>

      Examples:
        | type    | value          | result                         |
        | int32   | F32 1.6        | int32 2                        |
        | float32 | U8 3           | float32 3                      |
        | bool    | U8 1           | the type tag T                 |
        | bool    | U8 0           | the type tag F                 |
        | int32   | STRING "hello" | STATE_ERROR(VALIDATION_FAILED) |
        | int32   | U64 5000000000 | STATE_ERROR(VALIDATION_FAILED) |

    Scenario: A text with a 0 byte
      When a client sends a STRING that holds a 0 byte
      Then the server answers STATE_ERROR(VALIDATION_FAILED)

    @F-50
    Scenario: Form of a message
      Then a message is the path, the type tags and the argument, each filled with 0 bytes to a multiple of 4
      And a message without an argument has the empty type tags ","

  Rule: Machines

    @F-29
    Scenario: A motion or env parameter needs a loss action
      Given no map entry with on_loss for "env.hvac.1.level"
      When a client sends a value for it
      Then the server answers STATE_ERROR(CONFIG_ERROR) with "a motion or env parameter needs an entry with on_loss"

    @F-28 @F-29
    Scenario: The safe value is sent when the owner is lost
      Given a map entry for "motion.axis.INDEX.speed" with the type "float32", on_loss "safe_value" and safe_value 0
      And a client that has sent the speed 0.8 for axis 1
      When the session of the client ends
      Then the device gets the float 0 on the path of axis 1

  Rule: The map is checked before it is saved

    @F-56 @F-71
    Scenario Outline: Entries that are refused
      When a client saves a map entry <fault>
      Then the change is refused with the code <code>

      Examples:
        | fault                                                                   | code            |
        | whose address does not begin with a domain                              | bad_address     |
        | whose destination is not "a.b.c.d[:port]"                               | bad_destination |
        | whose path does not begin with "/"                                      | bad_path        |
        | whose path has a space or one of the characters # * , ? [ ]             | bad_path        |
        | whose path has more "{index}" than the address has INDEX                | bad_path        |
        | for a parameter with "{action}" in the path                             | bad_path        |
        | for a cue with type, on_loss or safe_value                              | wrong_message   |
        | for a parameter with action                                             | wrong_message   |
        | for a motion or env parameter without on_loss                           | no_loss_action  |
        | with on_loss "safe_value" and no safe_value, or one of another type     | bad_safe_value  |

    Scenario: Size of the map
      Then the map has at most 1024 entries
