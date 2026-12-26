# Sources: FUNCTIONAL.org F-26, F-28, F-29, DATAPATH.org, CONFIG.org, D-22,
# D-23, D-49; src/shaping/universe_merge.cc, universe_stream.cc,
# src/app/lock_file.cc, src/app/settings.cc
Feature: Machine channels in a lighting universe
  Fog, motors and pyro share universes with lights. Their channel ranges can be
  exclusive: one source controls them, and nobody else takes over by accident.

  Background:
    Given a sACN universe 1 with the range 1 to 10, merge "exclusive", on_loss "safe_value" and safe values 0

  Rule: The first source owns the range

    @F-26 @D-23
    Scenario: The first writer becomes the owner
      When source A writes channel 3
      Then source A owns the range 1 to 10

    @F-26 @D-23
    Scenario: Others cannot write
      Given source A owns the range
      When source B with the same priority writes channel 3
      Then channel 3 keeps the level of source A

    @F-26 @D-23
    Scenario: A higher priority takes the range over
      Given source A with the priority 100 owns the range
      When source B with the priority 150 writes to the range
      Then source B owns the range

    @D-23
    Scenario: The range is independent of the lights
      Given source A with the priority 100 owns the range
      When source B with the priority 150 writes only channel 100
      Then channels 1 to 10 still have the levels of source A
      And channel 100 has the level of source B

  Rule: When the owner is lost, the range is locked

    @F-28 @F-29 @D-23
    Scenario: Safe values
      Given source A owns the range
      When source A is lost
      Then channels 1 to 10 go to their safe values
      And the range is locked

    @F-28 @D-23
    Scenario: Hold
      Given the range has on_loss "hold"
      And source A owns the range
      When source A is lost
      Then channels 1 to 10 keep the last levels of source A
      And the range is locked

    @F-29 @D-23
    Scenario: Nobody can write to a locked range
      Given the range is locked
      When any source writes to channel 3
      Then the level does not change and the client gets no error

    @D-23
    Scenario: Writing only to a locked range does not make a source
      Given the range is locked
      When a new source writes only to channels 1 to 10
      Then it does not count as a source of the universe

    @F-29
    Scenario: The universe goes on while a range is locked
      Given a locked range in a universe without sources
      Then the universe is still sent, whatever the loss action of the output

  Rule: An operator releases a lock

    @F-29 @D-23
    Scenario: Locks are visible
      Given the range is locked
      When a client reads "/api/v1/state/outputs/sacn/locks"
      Then it finds an entry "1:1-10@<where>" with the universe, first, last, on_loss and where

    @F-29 @D-23
    Scenario: Release a lock
      Given the range is locked
      When a client patches its entry with null
      Then the range has no owner and no lock
      And the next source that writes to it becomes the owner

    @F-29
    Scenario: A lock can only be released
      When a client patches an entry of "/state/outputs/sacn/locks" with anything but null
      Then the change is refused with the code release_only

    @F-29
    Scenario: Release a lock that does not exist
      When a client patches an unknown entry with null
      Then nothing happens and there is no error

    Scenario Outline: Where a lock is
      Then a lock of <stream> has the place "<where>"

      Examples:
        | stream                                  | where                   |
        | a sACN or Art-Net stream to an address  | the address and port    |
        | Art-Net by broadcast                    | all                     |
        | a USB DMX port                          | all                     |

  Rule: Locks survive restarts

    @D-49
    Scenario: A lock is written down
      When a range is locked or released
      Then the file "locks.json" in the state directory holds all locks

    @D-49
    Scenario: A lock is still there after a restart
      Given the range is locked with safe values
      When the server restarts, by the API or as a program
      Then the range is locked before any source can write to it
      And the log warns about the locks that were loaded

    @D-49
    Scenario: The disk is full
      Given the file "locks.json" cannot be written
      Then the log has an error, the locks stay in force, and the server tries to write again

    @D-49
    Scenario: The lock file is damaged
      Given "locks.json" is not a valid list
      When the server starts
      Then the start fails with a message that ends in "fix it, or remove it to release them all"

    @D-49
    Scenario: A normal stop locks nothing
      Given source A owns the range
      When the server stops
      Then "locks.json" does not change because source A leaves

  Rule: A range table must be safe before it is saved

    @F-29 @D-23
    Scenario Outline: Range tables that are refused
      When a client saves a range table <fault>
      Then the change is refused with the code <code>

      Examples:
        | fault                                                         | code                   |
        | with an exclusive range without on_loss                       | no_loss_action         |
        | with a safe_value that does not fit the size of its range     | bad_safe_value         |
        | with first greater than last, or ranges that overlap          | bad_range              |
        | with a universe that the output does not have                 | bad_universe           |
        | with an exclusive range for an output with loss_action release | release_with_exclusive |

    @D-23
    Scenario Outline: Fields of a range
      Then a range has the field "<field>" with <values>

      Examples:
        | field      | values                                                     |
        | first      | a channel, 1 to 512                                        |
        | last       | a channel, 1 to 512                                        |
        | merge      | "htp", "ltp" or "exclusive"                                |
        | on_loss    | "hold" or "safe_value"                                     |
        | safe_value | up to 512 levels of 0 to 255                               |

    @D-23
    Scenario Outline: Universes that can have ranges
      Then "<path>" takes the universes <universes>

      Examples:
        | path                   | universes  |
        | /outputs/sacn/ranges   | 1 to 63999 |
        | /outputs/artnet/ranges | 0 to 32767 |
        | /outputs/dmx512/ranges | 0 to 65535 |

    Scenario: Size of a table
      Then a table has at most 4096 universes with at most 512 ranges each
