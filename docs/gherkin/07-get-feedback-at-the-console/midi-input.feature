# Sources: FUNCTIONAL.org F-40, F-41, ADAPTERS.org "MidiToWsc", CONFIG.org;
# src/translators/midi/midi_to_wsc.cc, src/midi/midi.cc, src/midi_ports/*
@unit
Feature: MIDI input as feedback

  Background:
    Given "/inputs/midi/ports" is {"0": "UM-ONE"}

  Rule: The map of the output is read backwards

    @F-40 @F-56
    Scenario: A mapped controller
      Given a map entry for the parameter "audio.channel.INDEX.level" as control_change on channel "{index}" with the number 7
      When the device sends the controller 7 with 127 on channel 3
      Then the sessions get {"source": "midi", "port": 0, "address": "audio.channel.3.level", "value": 1.0}

    @F-40 @F-56
    Scenario: A mapped cue
      Given a map entry for the cue "lighting.cue.INDEX" with the action start as a note with the number "{index}"
      When the device sends note 5 on
      Then the sessions get the address "lighting.cue.5" and the action "start"

    @F-40
    Scenario Outline: Values of mapped messages
      When <message> arrives for a mapped parameter
      Then "value" is <value>

      Examples:
        | message                      | value                                      |
        | a controller or a note       | its value divided by 127, with 4 decimals  |
        | a program change             | the program number                         |

    @F-40
    Scenario: The velocity of a device's own notes
      Given a map entry for a cue as a note with the value 127
      When the device sends the note with the velocity 64
      Then it matches, since for a note only on and off count

    @F-56
    Scenario: The message does not tell every index
      Given a map entry whose address has more INDEX than the message can tell
      Then the entry is skipped

  Rule: Without a map entry the message is passed on as it is

    @F-40
    Scenario Outline: Channel messages
      When the device sends <message>
      Then the sessions get <keys>

      Examples:
        | message                                | keys                                                                      |
        | note 60 on, channel 1, velocity 100    | "message": "note", "channel": 1, "number": 60, "value": 100               |
        | note 60 off, channel 1                 | "message": "note", "channel": 1, "number": 60, "value": 0                 |
        | controller 7 at 64, channel 2          | "message": "control_change", "channel": 2, "number": 7, "value": 64       |
        | program 12, channel 1                  | "message": "program_change", "channel": 1, "number": 12                   |

    @F-40
    Scenario: A plain MSC cue
      When the device sends the MSC command GO for the cue "42" in the format lighting
      Then the sessions get the address "lighting.cue.42" and the action "start"

    @F-40
    Scenario Outline: MSC commands as actions
      Then the MSC command <command> is the action "<action>"

      Examples:
        | command  | action  |
        | GO       | start   |
        | TIMED_GO | start   |
        | STOP     | stop    |
        | RESUME   | resume  |
        | LOAD     | load    |
        | GO_OFF   | release |

    @F-40
    Scenario: Another MSC message
      When the device sends an MSC message that is no plain cue
      Then the sessions get "message": "msc" with device_id, format, command, and the cue and list if there are any

  Rule: What counts as an event

    @F-44
    Scenario Outline: Events and values
      Then <message> is <kind>

      Examples:
        | message                                      | kind    |
        | a mapped cue                                 | an event |
        | a mapped parameter                           | a value |
        | a note or program change without an entry    | an event |
        | a control change without an entry            | a value |
        | an MSC message                               | an event |

  Rule: What is not passed on

    @F-40 @not_built
    Scenario Outline: Messages that are ignored
      When the device sends <message>
      Then the sessions get nothing

      Examples:
        | message                                    |
        | pitch bend                                 |
        | aftertouch                                 |
        | MIDI Time Code                             |
        | a SysEx message other than MSC             |
        | MSC with a command the server does not know |
        | a damaged message                          |

    @F-40
    Scenario: Off until configured
      Given "/inputs/midi/ports" is empty
      Then no MIDI message becomes feedback
