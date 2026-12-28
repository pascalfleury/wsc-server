# Sources: FUNCTIONAL.org F-26, F-28, F-29, DATAPATH.org, CONFIG.org, D-22,
# D-23, D-49; src/shaping/universe_merge.cc, universe_stream.cc,
# src/app/lock_file.cc, src/app/settings.cc
Feature: Machine channels in a lighting universe
  Fog, motors and pyro share universes with lights. Their channel ranges can be
  exclusive: one source controls them, and nobody else takes over by accident.

  Background:
    Given universe 5 of the sACN output has the exclusive range 1 to 10 with on_loss "safe_value" and the safe level 20

  Rule: The first source owns the range

    @F-26 @D-23
    Scenario: Others cannot write
      When client A sends sACN universe 5 by multicast with level 100 in the channel 3
      And client B sends sACN universe 5 by multicast with level 200 in the channel 3
      Then sACN universe 5 by multicast stays at level 100 in the channel 3
      And client B sends sACN universe 5 by multicast with level 200 in the channel 4
      And sACN universe 5 by multicast stays at level 0 in the channel 4

    @F-26 @D-23
    Scenario: A higher priority takes the range over
      Given client A sends sACN universe 5 by multicast with level 100 in the channels 1 to 10 and the priority 100
      When client B sends sACN universe 5 by multicast with level 200 in the channel 3 and the priority 150
      Then sACN universe 5 by multicast gets level 200 in the channel 3
      When client A sends sACN universe 5 by multicast with level 110 in the channels 1 to 10 and the priority 100
      Then sACN universe 5 by multicast stays at level 200 in the channel 3

    @D-23
    Scenario: The range is independent of the lights
      Given client A sends sACN universe 5 by multicast with level 100 and the priority 100
      When client B sends sACN universe 5 by multicast with level 200 in the channel 100 and the priority 150
      Then sACN universe 5 by multicast gets level 200 in the channel 100
      And sACN universe 5 by multicast stays at level 100 in the channels 1 to 10

  Rule: When the owner is lost, the range is locked

    @F-28 @F-29 @D-23
    Scenario: Safe values
      Given client A sends sACN universe 5 by multicast with level 100
      When client A disconnects
      Then sACN universe 5 by multicast gets level 20 in the channels 1 to 10
      And "/state/outputs/sacn/locks" has the keys ["5:1-10@239.255.0.5:5568"]

    @F-28 @D-23
    Scenario: Hold
      Given universe 6 of the sACN output has the exclusive range 1 to 10 with on_loss "hold"
      And client A sends sACN universe 6 by multicast with level 100
      When client A disconnects
      Then "/state/outputs/sacn/locks" has the keys ["6:1-10@239.255.0.6:5568"]
      And sACN universe 6 by multicast stays at level 100 in the channels 1 to 10

    @F-29 @D-23
    Scenario: Nobody can write to a locked range
      The client gets no error.

      Given the sACN range 1 to 10 of universe 5 by multicast is locked
      When client A sends sACN universe 5 by multicast with level 200 in the channel 3
      Then sACN universe 5 by multicast stays at level 20 in the channels 1 to 10
      When client B sends sACN universe 5 by multicast with level 200 and the priority 200
      Then sACN universe 5 by multicast gets level 200 in the channels 11 to 512
      And sACN universe 5 by multicast stays at level 20 in the channels 1 to 10

    @D-23
    Scenario: Writing only to a locked range does not make a source
      The other channels stay held, as if this source was not there.

      Given client A sends sACN universe 5 by multicast with level 100
      And client A disconnects
      And "/state/outputs/sacn/held" has the keys ["5@239.255.0.5:5568"]
      When client B sends sACN universe 5 by multicast with level 200 in the channels 1 to 10
      Then sACN universe 5 by multicast stays at level 100 in the channels 11 to 512
      And "/state/outputs/sacn/held" has the keys ["5@239.255.0.5:5568"]

    @F-29
    Scenario: The universe goes on while a range is locked
      Given the sACN range 1 to 10 of universe 5 by multicast is locked
      Then sACN universe 5 by multicast is still sent with level 20 in the channels 1 to 10

  Rule: An operator releases a lock

    @F-29 @D-23
    Scenario: Locks are visible
      Given the sACN range 1 to 10 of universe 5 by multicast is locked
      Then "/state/outputs/sacn/locks" is {"5:1-10@239.255.0.5:5568": {"universe": 5, "first": 1, "last": 10, "on_loss": "safe_value", "where": "239.255.0.5:5568"}}

    @F-29 @D-23
    Scenario: Release a lock
      The next source that writes to the range becomes its owner.

      Given the sACN range 1 to 10 of universe 5 by multicast is locked
      When a client removes the entry "/outputs/sacn/locks/5:1-10@239.255.0.5:5568" of the state
      Then the change is accepted
      And "/state/outputs/sacn/locks" is {}
      When client A sends sACN universe 5 by multicast with level 200 in the channel 3
      Then sACN universe 5 by multicast gets level 200 in the channel 3
      When client B sends sACN universe 5 by multicast with level 220 in the channel 3
      Then sACN universe 5 by multicast stays at level 200 in the channel 3

    @F-29
    Scenario: A lock can only be released
      Given the sACN range 1 to 10 of universe 5 by multicast is locked
      When a client sends PATCH /api/v1/state/outputs/sacn/locks with the body {"5:1-10@239.255.0.5:5568": {"first": 2}}
      Then the change is refused with the code release_only
      And "/state/outputs/sacn/locks" has the keys ["5:1-10@239.255.0.5:5568"]

    @F-29
    Scenario: Release a lock that does not exist
      When a client removes the entry "/outputs/sacn/locks/9:1-10@239.255.0.9:5568" of the state
      Then the change is accepted

    Scenario: Where a lock of a stream to an address is
      Given client A sends sACN universe 5 to 10.0.0.9:5568 with level 100
      When client A disconnects
      Then "/state/outputs/sacn/locks" has the keys ["5:1-10@10.0.0.9:5568"]

    Scenario: Where a lock of Art-Net by broadcast is
      A lock of a USB DMX port has "all" too.

      Given universe 5 of the Artnet output has the exclusive range 1 to 10 with on_loss "hold"
      And client A sends Art-Net Port-Address 5 by broadcast with level 100
      When client A disconnects
      Then "/state/outputs/artnet/locks" has the keys ["5:1-10@all"]

  Rule: Locks survive restarts

    @D-49
    Scenario: A lock is written down
      Given the sACN range 1 to 10 of universe 5 by multicast is locked
      Then the file "locks.json" soon has "/0/output" with the value "sacn"
      And the file "locks.json" soon has "/0/universe" with the value 5
      When a client removes the entry "/outputs/sacn/locks/5:1-10@239.255.0.5:5568" of the state
      Then the file "locks.json" soon has "" with the value []

    @D-49
    Scenario: A lock is still there after a restart by the API
      Given the sACN range 1 to 10 of universe 5 by multicast is locked
      When a client restarts the server
      Then "/state/outputs/sacn/locks" has the keys ["5:1-10@239.255.0.5:5568"]
      When client A sends sACN universe 5 by multicast with level 200
      Then sACN universe 5 by multicast gets level 200 in the channels 11 to 512
      And sACN universe 5 by multicast stays at level 20 in the channels 1 to 10

    @D-49
    Scenario: A lock is still there after a restart of the program
      Given the sACN range 1 to 10 of universe 5 by multicast is locked
      And the file "locks.json" soon has "/0/universe" with the value 5
      When the server program is stopped
      And the server program starts again
      Then the log says "locked"
      And "/state/outputs/sacn/locks" has the keys ["5:1-10@239.255.0.5:5568"]
      When client B sends sACN universe 5 by multicast with level 200
      Then sACN universe 5 by multicast gets level 200 in the channels 11 to 512
      And sACN universe 5 by multicast stays at level 20 in the channels 1 to 10

    @D-49
    Scenario: The disk cannot be written
      The locks stay in force, and the server tries to write them again.

      Given the server runs
      And nothing can be written to the state directory
      When the sACN range 1 to 10 of universe 5 by multicast is locked
      Then the log says "locks.json"
      And "/state/outputs/sacn/locks" has the keys ["5:1-10@239.255.0.5:5568"]
      When the state directory can be written to again
      Then the file "locks.json" soon has "/0/universe" with the value 5

    @D-49
    Scenario: The lock file is damaged
      Given the file "locks.json" in the state directory contains {"5": 1}
      Then the server program ends at once with an error that says "fix it, or remove it to release them all"

    @D-49
    Scenario: A normal stop locks nothing
      Given client A sends sACN universe 5 by multicast with level 100
      When the server program is stopped
      And the server program starts again
      Then "/state/outputs/sacn/locks" is {}

  Rule: A range table must be safe before it is saved

    @F-29 @D-23
    Scenario Outline: A range table is refused: <fault>
      When a client sets "/outputs/sacn/ranges" to {"7": <ranges>}
      Then the change is refused with the code <code>

      Examples:
        | fault                                          | code           | ranges                                                                                                 |
        | an exclusive range without on_loss             | no_loss_action | [{"first": 1, "last": 2, "merge": "exclusive"}]                                                        |
        | fewer safe values than channels                | bad_safe_value | [{"first": 1, "last": 2, "merge": "exclusive", "on_loss": "safe_value", "safe_value": [0]}]            |
        | first is greater than last                     | bad_range      | [{"first": 2, "last": 1, "merge": "htp"}]                                                              |
        | ranges that overlap                            | bad_range      | [{"first": 1, "last": 5, "merge": "htp"}, {"first": 5, "last": 6, "merge": "ltp"}]                     |

    @F-29 @D-23
    Scenario: A range table is refused: the output releases lost streams
      When a client sets "/outputs/sacn/loss_action" to "release"
      Then the change is refused with the code release_with_exclusive

    @D-23
    Scenario Outline: The field "<field>" of a range: <values>
      When a client sets "/outputs/sacn/ranges" to {"7": [{"first": 1, "last": 1, "merge": "htp", "<field>": <good>}]}
      Then the change is accepted
      When a client sets "/outputs/sacn/ranges" to {"7": [{"first": 1, "last": 1, "merge": "htp", "<field>": <bad>}]}
      Then the change is refused with the code <code>

      Examples:
        | field      | values                       | good   | bad     | code    |
        | first      | a channel, 1 to 512          | 1      | 0       | minimum |
        | last       | a channel, 1 to 512          | 512    | 513     | maximum |
        | merge      | "htp", "ltp" or "exclusive"  | "ltp"  | "last"  | enum    |
        | on_loss    | "hold" or "safe_value"       | "hold" | "off"   | enum    |

    @D-23
    Scenario: Safe values are levels of 0 to 255
      When a client sets "/outputs/sacn/ranges" to {"7": [{"first": 1, "last": 2, "merge": "exclusive", "on_loss": "safe_value", "safe_value": [0, 255]}]}
      Then the change is accepted
      When a client sets "/outputs/sacn/ranges" to {"7": [{"first": 1, "last": 2, "merge": "exclusive", "on_loss": "safe_value", "safe_value": [0, 256]}]}
      Then the change is refused with the code maximum

    @D-23
    Scenario Outline: The universe <universe> can <can> ranges in <path>
      When a client sets "<path>" to {"<universe>": [{"first": 1, "last": 10, "merge": "ltp"}]}
      Then the change is <result>

      Examples:
        | path                   | universe | can      | result                             |
        | /outputs/sacn/ranges   | 0        | not have | refused with the code bad_universe |
        | /outputs/sacn/ranges   | 1        | have     | accepted                           |
        | /outputs/sacn/ranges   | 63999    | have     | accepted                           |
        | /outputs/sacn/ranges   | 64000    | not have | refused with the code bad_universe |
        | /outputs/artnet/ranges | 0        | have     | accepted                           |
        | /outputs/artnet/ranges | 32767    | have     | accepted                           |
        | /outputs/artnet/ranges | 32768    | not have | refused with the code bad_universe |
        | /outputs/dmx512/ranges | 0        | have     | accepted                           |
        | /outputs/dmx512/ranges | 65535    | have     | accepted                           |

    Scenario: Size of a table
      Then the schema of "/outputs/sacn/ranges" has "/maxProperties" with the value 4096
      And the schema of "/outputs/sacn/ranges" has "/additionalProperties/maxItems" with the value 512
