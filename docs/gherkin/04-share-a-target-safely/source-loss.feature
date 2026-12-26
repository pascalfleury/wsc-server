# Sources: FUNCTIONAL.org F-28, F-29, DATAPATH.org, D-22, D-23;
# src/shaping/universe_stream.cc, param_streams.h, src/outputs/*
Feature: What happens when a source is lost
  A console can crash or lose its network. The server decides per target what
  the devices do then.

  Rule: A lost source leaves at once

    @F-28
    Scenario Outline: How a source is lost
      When <event>
      Then its levels leave the merge immediately

      Examples:
        | event                                                       |
        | a client closes its session                                 |
        | a client is silent for more than 5 seconds                  |
        | the sACN input loses its last source of a universe          |
        | the link from another WSC server closes                     |

    @F-28
    Scenario: Other sources go on
      Given sources A and B on one universe
      When source A is lost
      Then the output has the levels of source B alone

  Rule: The last source of a universe is lost

    @F-28 @D-23
    Scenario: Hold is the default
      Given "/outputs/sacn/loss_action" is "hold"
      When the last source of a universe is lost
      Then its last levels are sent on, once a second
      But channels in a range with on_loss "safe_value" go to their safe values

    @F-28
    Scenario: Release a sACN stream
      Given "/outputs/sacn/loss_action" is "release"
      When the last source of a universe is lost
      Then the server sends 3 packets with the option Stream_Terminated
      And sends nothing more for this universe

    @F-28
    Scenario: Release an Art-Net stream
      Given "/outputs/artnet/loss_action" is "release"
      When the last source of a universe is lost
      Then the server stops sending ArtDmx for it

    @F-28
    Scenario: A USB DMX port always holds
      When the last source of a USB DMX port is lost
      Then the port keeps its last levels

    @F-28
    Scenario: A new source takes a held universe over
      Given a universe that is held
      When a source sends levels
      Then the output has the levels of that source

  Rule: A held universe can be ended by hand

    @F-28
    Scenario: Held universes are visible
      Given a universe that is held
      When a client reads "/api/v1/state/outputs/sacn/held"
      Then it finds an entry "<universe>@<where>" that says whether a range is locked

    @F-28
    Scenario: End a held universe
      Given a universe that is held and has no locked range
      When a client patches its entry with null
      Then the stream ends as with the loss action release

    @F-29
    Scenario: A locked range keeps the universe
      Given a held universe with a locked range
      When a client patches its entry with null
      Then the change is refused with a message that says "release them first"

    Scenario: An entry can only be ended
      When a client patches a held entry with anything but null
      Then the change is refused with the code end_only

  Rule: Parameters of machines

    @F-26 @F-29
    Scenario Outline: Domains that are exclusive
      Given a parameter whose address begins with "<domain>"
      Then <behaviour>

      Examples:
        | domain   | behaviour                                    |
        | motion   | the first source owns the parameter          |
        | env      | the first source owns the parameter          |
        | lighting | any source can write it, and the last one wins |
        | audio    | any source can write it, and the last one wins |
        | video    | any source can write it, and the last one wins |
        | network  | any source can write it, and the last one wins |

    @F-26
    Scenario: A second source for an owned parameter
      Given source A owns "motion.axis.1.position"
      When source B sends a value for it
      Then source B gets STATE_ERROR(CONFIG_ERROR) with "another source controls this parameter"

    @F-29
    Scenario: No loss action is configured
      Given no target map entry with on_loss for "motion.axis.1.position"
      When a client sends a value for it to the OSC output
      Then the server answers STATE_ERROR(CONFIG_ERROR)

    @F-28 @F-29
    Scenario Outline: The owner is lost
      Given the map entry has on_loss "<on_loss>"
      When the owner of the parameter is lost
      Then <result>
      And another source can take the parameter

      Examples:
        | on_loss    | result                                    |
        | safe_value | the device gets the safe value of the entry |
        | hold       | the device gets nothing and keeps its value |

    @F-26
    Scenario: Cues are never arbitrated
      When two sources send cues to the same device
      Then the device gets all of them
