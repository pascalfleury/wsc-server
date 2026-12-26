# Sources: FUNCTIONAL.org F-52, F-70, CONFIG.org, D-47;
# src/outputs/network_interfaces.cc, multicast_receiver.cc, local_networks.cc,
# src/platform/net_interfaces.cc
Feature: Network interfaces
  A computer in a theatre often has several networks. The operator says which
  ones the server uses.

  @D-47
  Scenario: All interfaces
    Given "/server/interfaces" is empty
    Then the server uses every IPv4 interface that can broadcast, also those that come later

  @F-52 @D-47
  Scenario: Only some interfaces
    Given "/server/interfaces" is ["eth0"]
    Then sACN multicast, Art-Net broadcast and the multicast inputs use only eth0

  @D-47
  Scenario Outline: The network changes while the server runs
    When <change>
    Then the outputs and inputs use the new state within 5 seconds, without a restart
    And the log says which interfaces are used

    Examples:
      | change                                      |
      | an interface gets another address           |
      | a cable or an adapter is plugged in         |
      | an adapter is removed                       |
      | a client changes "/server/interfaces"       |

  @D-47
  Scenario: A chosen interface is missing
    Given "/server/interfaces" is ["eth1"] and there is no eth1
    Then the server runs, and "/info/interfaces" lists eth1 without an address
    And nothing is sent by multicast or broadcast on another interface instead
    And eth1 is used as soon as it appears

  @D-47
  Scenario: The computer has no interface
    Given "/server/interfaces" is empty and there is no interface that can broadcast
    Then the operating system chooses where multicast goes

  @D-47
  Scenario: The interfaces cannot be read
    When the operating system does not tell the interfaces
    Then the server goes on with the last ones it knew

  @D-47
  Scenario: Receiving multicast
    Then the sACN input joins its groups on every used interface
    And a group that cannot be joined is tried again every 5 seconds
    And more sockets are opened when one cannot hold all groups

  @F-52 @doc_differs
  Scenario: One choice for all protocols
    # F-52 wants it per protocol where that makes sense.
    Then "/server/interfaces" is the same for sACN, Art-Net and the inputs
