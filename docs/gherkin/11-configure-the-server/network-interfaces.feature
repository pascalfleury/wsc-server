# Sources: FUNCTIONAL.org F-52, F-70, CONFIG.org, D-47;
# src/outputs/network_interfaces.cc, multicast_receiver.cc, local_networks.cc,
# src/platform/net_interfaces.cc
Feature: Network interfaces
  A computer in a theatre often has several networks. The operator says which
  ones the server uses. Here it has the adapters net0, 10.0.0.1/24, and net1,
  10.1.0.1/24.

  Rule: Which interfaces are used

    @D-47
    Scenario: All interfaces
      Given the setting "/server/interfaces" is []
      And the setting "/inputs/sacn/routes" is ["1:5"]
      Then the log says "network interfaces: net0 10.0.0.1 net1 10.1.0.1"
      When client A sends sACN universe 6 by multicast with level 100
      Then the network 10.0.0.0/24 gets sACN universe 6 by multicast
      And the network 10.1.0.0/24 gets sACN universe 6 by multicast
      When client A sends Art-Net Port-Address 6 by broadcast with level 100
      Then the network 10.0.0.0/24 gets Art-Net Port-Address 6 by broadcast
      And the network 10.1.0.0/24 gets Art-Net Port-Address 6 by broadcast
      When source A sends universe 1 with level 200 by multicast on the network 10.1.0.0/24
      Then sACN universe 5 by multicast gets level 200

    @F-52 @D-47
    Scenario: Only some interfaces, the same for all protocols
      Given the setting "/server/interfaces" is ["net0"]
      And the setting "/inputs/sacn/routes" is ["1:5"]
      When client A sends sACN universe 6 by multicast with level 100
      Then the network 10.0.0.0/24 gets sACN universe 6 by multicast
      And the network 10.1.0.0/24 gets no sACN universe 6 by multicast
      When client A sends Art-Net Port-Address 6 by broadcast with level 100
      Then the network 10.0.0.0/24 gets Art-Net Port-Address 6 by broadcast
      And the network 10.1.0.0/24 gets no Art-Net Port-Address 6 by broadcast
      When source A sends universe 1 with level 200 by multicast on the network 10.1.0.0/24
      Then nothing is sent to sACN universe 5 by multicast

    @D-47
    Scenario: A chosen interface is missing
      Nothing goes out on another interface instead.

      Given the adapter net1 of the server's computer is missing
      And the setting "/server/interfaces" is ["net1"]
      When client A sends sACN universe 6 by multicast with level 100
      Then the network 10.0.0.0/24 gets no sACN universe 6 by multicast
      And within 6 seconds "/info/interfaces" lists net0 as unused, net1 without an address
      When the adapter net1 is plugged in
      Then within 6 seconds "/info/interfaces" lists net0 as unused, net1 as used
      And the network 10.1.0.0/24 gets sACN universe 6 by multicast

    @D-47 @unit
    Scenario: The computer has no interface
      Given "/server/interfaces" is empty and there is no interface that can broadcast
      Then the operating system chooses where multicast goes

    @D-47 @unit
    Scenario: The interfaces cannot be read
      When the operating system does not tell the interfaces
      Then the server goes on with the last ones it knew

  Rule: The network changes while the server runs, without a restart

    Background:
      Given the setting "/inputs/sacn/routes" is ["1:5"]

    @D-47
    Scenario: An interface gets another address
      Given client A sends Art-Net Port-Address 6 by broadcast with level 100
      When the adapter net1 gets the address 10.1.0.33/24
      Then the log says "network interfaces: net0 10.0.0.1 net1 10.1.0.33"
      And the network 10.1.0.0/24 gets Art-Net Port-Address 6 by broadcast from 10.1.0.33
      And "/info/server/generation" is 1

    @D-47
    Scenario: An adapter is plugged in
      Given the adapter net1 of the server's computer is missing
      And client A sends sACN universe 6 by multicast with level 100
      When the adapter net1 is plugged in
      Then within 6 seconds "/info/interfaces" lists net0 as used, net1 as used
      And the network 10.1.0.0/24 gets sACN universe 6 by multicast
      When source A sends universe 1 with level 200 by multicast on the network 10.1.0.0/24
      Then sACN universe 5 by multicast gets level 200
      And "/info/server/generation" is 1

    @D-47
    Scenario: An adapter is removed
      Given client A sends sACN universe 6 by multicast with level 100
      When the adapter net1 is unplugged
      Then within 6 seconds "/info/interfaces" lists net0 as used
      And sACN universe 6 by multicast is still sent with level 100
      And "/info/server/generation" is 1

    @D-47
    Scenario: The operator chooses others
      Given client A sends sACN universe 6 by multicast with level 100
      And the network 10.1.0.0/24 gets sACN universe 6 by multicast
      When a client sets "/server/interfaces" to ["net0"]
      Then within 6 seconds "/info/interfaces" lists net0 as used, net1 as unused
      And the network 10.1.0.0/24 gets no sACN universe 6 by multicast
      And "/info/server/generation" is 1

  Rule: Receiving multicast

    @D-47
    Scenario: More groups than one socket can hold
      Linux allows 20 groups for each socket.

      Given the setting "/inputs/sacn/routes" is a route from each universe 1 to 60 to universe 100
      When source A sends universe 60 with level 200
      Then sACN universe 100 by multicast gets level 200

    @D-47 @unit
    Scenario: A group that cannot be joined
      Then it is tried again every 5 seconds
