# Sources: FUNCTIONAL.org F-43, ADAPTERS.org "RDMnet", CONFIG.org, D-45;
# src/rdmnet/*, src/outputs/rdm/rdmnet_*.cc
Feature: RDMnet
  The server is an RDMnet (E1.33) controller that is connected to one Broker. The tests in C++ run it against a Broker.

  Rule: Settings

    @F-43
    Scenario Outline: The Broker <broker> is accepted
      When a client sets "/outputs/rdm/rdmnet_broker" to "<broker>"
      Then the change is accepted

      Examples:
        | broker          |
        | 10.0.0.7:8888   |
        | broker.lan:8888 |

    @F-43
    Scenario Outline: The Broker <broker> is refused
      When a client sets "/outputs/rdm/rdmnet_broker" to "<broker>"
      Then the change is refused with the code bad_address

      Examples:
        | broker         |
        | [fd00::7]:8888 |
        | 10.0.0.7       |

    Scenario: No Broker
      Given the setting "/outputs/rdm/enabled" is true
      Then "/info/rdm/rdmnet_broker" is null

  @unit
  Rule: Finding the Broker

    @F-43 @D-45
    Scenario: By its scope
      Given "/outputs/rdm/rdmnet_scope" is "default"
      And "/outputs/rdm/rdmnet_broker" is empty
      When a Broker with the TXT entry E133Scope=default is announced as "_rdmnet._tcp"
      Then the server connects to it over IPv4

    @F-43
    Scenario: By its address
      Given "/outputs/rdm/rdmnet_broker" is "broker.example:8888"
      Then the server connects to that host and does not search

    @D-45
    Scenario: The server stays with its Broker
      Given the server is connected to a Broker
      When another Broker is announced, or the first one no longer is
      Then the server keeps its connection

    @D-45
    Scenario: The Broker comes back at another address
      Given the connection to the Broker broke
      Then the server looks the Broker's name up again every 10 seconds
      And connects when it has a new address

    Scenario: Which Broker
      When a client reads "/api/v1/info/rdm"
      Then "rdmnet_broker" is the address of the connected Broker

  @unit
  Rule: Devices

    @F-53
    Scenario: Devices behind gateways
      Then the server asks each RDMnet device for its endpoints and the RDM devices behind each
      And asks again when the gateway reports a change, and every 60 seconds

    @D-48
    Scenario: Limits
      Then the server keeps at most 1024 gateways, 1024 endpoints of each and 512 devices behind each endpoint
      And "/limits/rdm_devices" devices in all

  @unit
  Rule: Requests

    @F-42 @F-43
    Scenario: A request over RDMnet
      When a client sends an RDM query with the interface TCP
      Then the server sends it once, also while others are under way
      And waits up to 30 seconds for the answer

    @F-42
    Scenario Outline: No answer
      When <event>
      Then the client gets the status NOT_FOUND

      Examples:
        | event                                          |
        | no answer comes within 30 seconds              |
        | the connection to the Broker ends              |

    @F-43
    Scenario: Another Broker
      Given the server is connected to the Broker 10.0.0.7
      When a client sends an RDM query over TCP with the address 10.0.0.8
      Then the server answers STATE_ERROR(NO_ROUTE)

    @D-48
    Scenario: Many requests
      Given "/limits/rdmnet_commands" requests wait for an answer
      When one more is sent
      Then the oldest is forgotten

    @F-40 @F-41
    Scenario: Changes by others
      When a device reports a change, or another controller sets a parameter
      Then the sessions get it as feedback, without polling

  Rule: Faults

    @unit
    Scenario: RDMnet cannot start
      Then the log warns and the rest of the server runs

    @not_built
    Scenario: LLRP
      Then the server does not answer LLRP
