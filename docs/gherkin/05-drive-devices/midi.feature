# Sources: FUNCTIONAL.org F-50, F-56, ADAPTERS.org, CONFIG.org, D-24, D-43;
# src/outputs/midi/*, src/midi/midi.cc, src/midi_ports/*, src/app/settings.cc
@unit
Feature: MIDI output: notes, controllers, programs and MIDI Show Control
  Cues and parameters become MIDI messages on the computer's MIDI ports.

  Rule: Ports have numbers

    @F-14 @F-50
    Scenario Outline: Port of a packet
      Given "/outputs/midi/ports" is {"0": "UM-ONE"}
      When a client sends a cue to MIDI over USB with <address>
      Then the result is <result>

      Examples:
        | address                   | result                                    |
        | the SERIAL address 0      | the message goes to the port "UM-ONE"     |
        | the SERIAL address 1      | STATE_ERROR(NO_ROUTE)                     |
        | no address                | STATE_ERROR(VALIDATION_FAILED)            |
        | the USB address 0582:0001 | STATE_ERROR(VALIDATION_FAILED)            |

    Scenario: USB and SERIAL are the same
      Then a packet for MIDI over SERIAL is handled as one over USB

    Scenario: Several devices with the same name
      Given two devices "UM-ONE"
      Then the name "UM-ONE" picks the first one
      And an id "name@location" from "/info/midi" picks a certain one

    @D-43
    Scenario: Plug and unplug
      Given a configured port whose device is unplugged
      When a client sends a cue to it
      Then the server answers STATE_ERROR(NO_ROUTE)
      When the device is plugged in
      Then the port is open again within about a second

    @D-43
    Scenario: The computer has no MIDI system
      Then the server runs without MIDI, logs it, and tries again

    Scenario Outline: Port tables that are refused
      When a client saves "/outputs/midi/ports" with <entry>
      Then the change is refused

      Examples:
        | entry                              |
        | the number "256"                   |
        | the number "01"                    |
        | the number "a"                     |
        | an empty name                      |
        | a name of more than 256 characters |

  Rule: The map says which message is sent

    @F-56 @D-24
    Scenario Outline: Cues as channel messages
      Given a map entry <entry>
      When a client sends the cue lighting.cue.5 with the action START
      Then the port gets the bytes <bytes>

      Examples:
        | entry                                                          | bytes    |
        | note, action start, channel 1, number 60                       | 90 3C 7F |
        | note, action start, channel 1, number "{index}", value 100     | 90 05 64 |
        | control_change, action start, channel 2, number 10             | B1 0A 7F |
        | program_change, action start, channel 1, number "{index}"      | C0 05    |

    @F-56 @D-24
    Scenario Outline: Parameters as channel messages
      Given a map entry <entry>
      When a client sends the parameter with <value>
      Then the port gets the bytes <bytes>

      Examples:
        | entry                                  | value       | bytes    |
        | control_change, channel 1, number 7    | F32 1.0     | B0 07 7F |
        | control_change, channel 1, number 7    | F32 0.5     | B0 07 40 |
        | control_change, channel 1, number 7    | U8 100      | B0 07 64 |
        | control_change, channel 1, number 7    | BOOL true   | B0 07 7F |
        | program_change, channel 1              | U8 12       | C0 0C    |

    @F-56
    Scenario Outline: Values that do not fit
      When a client sends a mapped parameter with <value>
      Then the server answers STATE_ERROR(VALIDATION_FAILED)

      Examples:
        | value                          |
        | U8 128                         |
        | I8 -1                          |
        | F32 1.5                        |
        | STRING "on"                    |
        | F32 0.5 for a program_change   |

    @F-56
    Scenario: No map entry
      Given no map entry matches
      When a client sends a cue or a parameter to MIDI
      Then the server answers STATE_ERROR(NO_ROUTE) with "no entry in /outputs/midi/map for this address"

    Scenario: The index is too large
      Given a map entry with the number "{index}"
      When a client sends the cue lighting.cue.200
      Then the server refuses it

  Rule: MIDI Show Control

    @F-50 @F-56
    Scenario Outline: A plain cue needs no map entry
      When a client sends the cue "<address>" with the action <action> to MSC
      Then all devices get an MSC message of the format <format> with the command <command> and the cue "<cue>"

      Examples:
        | address         | action  | format          | command | cue |
        | lighting.cue.42 | START   | lighting        | GO      | 42  |
        | audio.cue.7     | STOP    | sound           | STOP    | 7   |
        | video.cue.1     | PAUSE   | video           | STOP    | 1   |
        | motion.cue.3    | RESUME  | machinery       | RESUME  | 3   |
        | env.cue.2       | LOAD    | process_control | LOAD    | 2   |
        | lighting.cue.42 | RELEASE | lighting        | GO_OFF  | 42  |

    @F-56
    Scenario: A map entry for MSC
      Given the map
        """
        [{"address": "lighting.list.INDEX.cue.INDEX", "message": "cue", "send": "msc", "device_id": 3, "list": "{index}", "cue": "{index}"}]
        """
      When a client sends the cue lighting.list.2.cue.15 with the action START to MSC
      Then the device 3 gets GO for the cue "15" of the list "2"

    Scenario: Form of an MSC message
      Then the message is F0 7F, the device, 02, the format, the command, the cue, and with a list a 0 byte and the list, and F7

    @F-14
    Scenario: MSC takes only cues
      When a client sends a parameter or a timecode to MSC
      Then it is refused

  Rule: A slow line is not overfilled

    @F-22
    Scenario: Parameters wait for the line
      Given a port with more than 5 milliseconds of messages under way, at 320 microseconds for each byte
      When a parameter changes
      Then the server holds its newest value back until the line has caught up

    @F-23
    Scenario: Cues wait for the line too
      Given a port with more than 5 milliseconds of messages under way
      When a cue arrives for the port
      Then it is sent as soon as the line has caught up, after the parameters that wait

  Rule: The map is checked before it is saved

    @F-56 @F-71
    Scenario Outline: Entries that are refused
      When a client saves a map entry <fault>
      Then the change is refused with the code <code>

      Examples:
        | fault                                                                    | code           |
        | whose address does not begin with a domain                               | bad_address    |
        | with fields that its message or its kind does not have                   | wrong_message  |
        | for a cue as a channel message without action                            | no_action      |
        | with a channel that is not 1 to 16 or "{index}"                          | bad_channel    |
        | with a number that is not 0 to 127 or "{index}"                          | bad_number     |
        | with a cue or list that has more than digits, dots and "{index}"         | bad_cue        |
        | with more "{index}" than the address has INDEX                           | bad_index      |
        | for a motion or env parameter without on_loss                            | no_loss_action |
        | with on_loss "safe_value" and a safe_value that is not 0 to 127          | bad_safe_value |

  Rule: Parts of the MIDI standard that are missing

    @F-51 @not_built
    Scenario Outline: Not sent
      Then the server does not send <what>

      Examples:
        | what                         |
        | MIDI 2.0                     |
        | MIDI Machine Control         |
        | MIDI over a network          |
