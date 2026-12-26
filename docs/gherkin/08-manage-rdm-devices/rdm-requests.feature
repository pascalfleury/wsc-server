# Sources: FUNCTIONAL.org F-42, F-43, F-45, F-46, ADAPTERS.org "RDM module",
# CODEC.org, D-14, D-18, D-44; src/outputs/rdm/*, src/rdm/*
Feature: RDM requests from a console
  A console reads and sets parameters of RDM devices with STATE_QUERY. The
  server does the retries, waiting and joining, and gives one answer.

  Background:
    Given "/outputs/rdm/enabled" is true

  Rule: Form of a query

    @F-42 @D-14
    Scenario: GET
      When a client sends STATE_QUERY(RDM_GET) with GW = 1, the protocol RDM and the target "6574:00000001/0060"
      Then the device 6574:00000001 is asked for its parameter 0x0060
      And the client gets a STATE_ANSWER with the query id, the status SUCCESS, the format RAW and the parameter data

    @F-42 @D-14
    Scenario: SET
      When a client sends STATE_QUERY(RDM_SET) for "6574:00000001/00f0" with the extra bytes 00 0A
      Then the device gets a SET of the parameter 0x00F0 with these bytes

    @F-42
    Scenario Outline: Targets
      When a client sends an RDM query with the target "<target>"
      Then the result is <result>

      Examples:
        | target                    | result                                        |
        | 6574:00000001/0060        | the root device is asked                      |
        | 6574:00000001/0060/0001   | the sub-device 1 is asked                     |
        | 6574:00000001             | STATE_ERROR(VALIDATION_FAILED)                |
        | 6574:00000001/0060/1/2    | STATE_ERROR(VALIDATION_FAILED)                |
        | 6574:00000001/zz          | STATE_ERROR(VALIDATION_FAILED)                |
        | ffff:ffffffff/0060        | STATE_ERROR(VALIDATION_FAILED)                |
        | 6574:ffffffff/0060        | STATE_ERROR(VALIDATION_FAILED)                |
        | 6574:00000001/0000        | STATE_ERROR(VALIDATION_FAILED)                |
        | 6574:00000001/0020        | STATE_ERROR(VALIDATION_FAILED)                |

    @F-42
    Scenario: Too much data
      When a client sends an RDM query with more than 231 extra bytes
      Then the server answers STATE_ERROR(VALIDATION_FAILED)

    @F-42
    Scenario: Something else than a query
      When a client sends a cue or a parameter to RDM
      Then the server answers STATE_ERROR(INCOMPATIBLE_PROTOCOL)

  Rule: Ways to the devices

    @F-43
    Scenario Outline: The interface chooses the way
      When a client sends an RDM query with the interface <iface>
      Then the devices behind <way> are searched
      And it can be narrowed with <address>

      Examples:
        | iface  | way                      | address                                        |
        | UDP    | Art-Net gateways         | the IPv4 address of a gateway                  |
        | TCP    | the RDMnet Broker        | the IPv4 address of the Broker                 |
        | USB    | USB DMX interfaces       | a USB vendor and product, or a port number     |
        | SERIAL | USB DMX interfaces       | a USB vendor and product, or a port number     |

    @F-43
    Scenario: An address of another kind
      When a client sends an RDM query over UDP with a SERIAL address
      Then the server answers STATE_ERROR(VALIDATION_FAILED)

    @F-42
    Scenario Outline: RDM is not available
      Given <situation>
      When a client sends an RDM query for this way
      Then the server answers STATE_ERROR(CONFIG_ERROR)

      Examples:
        | situation                                             |
        | "/outputs/rdm/enabled" is false                       |
        | the Art-Net port is used by another program, for UDP  |
        | RDMnet could not start, for TCP                       |

  Rule: One query, one answer

    @F-42
    Scenario Outline: What the device says
      When the device <reaction>
      Then the client gets the status <status> with <data>

      Examples:
        | reaction                                                | status    | data                           |
        | acknowledges                                            | SUCCESS   | the parameter data             |
        | refuses with NACK                                       | ERROR     | the reason, 2 bytes            |
        | does not answer                                         | NOT_FOUND | nothing                        |
        | is not in any list                                      | NOT_FOUND | nothing                        |
        | sends more than 60000 bytes                             | PARTIAL   | the first 60000 bytes          |
        | answers a SET with ACK_OVERFLOW                         | PARTIAL   | the first part                 |
        | puts the answer off for more than 30 seconds            | BUSY      | nothing                        |

    @F-25 @F-42
    Scenario: Retries
      When a device does not answer
      Then the request is sent 3 times, with 1 second for each answer
      And a late answer to an earlier try counts too

    @F-42
    Scenario: The device needs time
      When a device answers with ACK_TIMER
      Then the server waits the time that it names, at least 100 milliseconds
      And then fetches the answer with QUEUED_MESSAGE
      And serves other devices on the line meanwhile

    @F-42
    Scenario Outline: The device's queue does not have the answer
      Given a device that answered <request> with ACK_TIMER
      When its queue is empty
      Then the server <action>

      Examples:
        | request | action                                                  |
        | a GET   | sends the GET again                                     |
        | a SET   | asks the queue again each second, and never sets twice  |

    @F-42
    Scenario: A device without a queue
      Given a device that answered with ACK_TIMER and refuses QUEUED_MESSAGE
      Then a GET is sent again
      But a SET gets the status BUSY, since nobody knows how it ended

    @F-42
    Scenario: An answer in parts
      When a device answers a GET with ACK_OVERFLOW
      Then the server repeats the GET and joins the parts

    @F-25
    Scenario: One request at a time on each line
      Given several requests for devices on one line
      Then only one is under way, and up to 64 are kept in all
      And requests for the same device stay in order

    @F-25
    Scenario: Too many requests
      Given 64 requests for one line
      When one more arrives
      Then the client gets the status BUSY at once

    @F-45
    Scenario: The session ends
      Given a session with RDM requests
      When it ends
      Then its requests are dropped, and those of other sessions go on

  Rule: Parts of RDM that are missing

    @not_built
    Scenario Outline: Not done
      Then the server does not <what>

      Examples:
        | what                                             |
        | translate the parameters to JSON                 |
        | send one request to many devices                 |
        | run a Broker or act as an RDMnet gateway         |
        | use a real ESTA manufacturer ID                  |
