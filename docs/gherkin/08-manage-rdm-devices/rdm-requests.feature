# Sources: FUNCTIONAL.org F-42, F-43, F-45, F-46, ADAPTERS.org "RDM module",
# CODEC.org, D-14, D-18, D-44; src/outputs/rdm/*, src/rdm/*
Feature: RDM requests from a console
  A console reads and sets parameters of RDM devices with STATE_QUERY. The
  server does the retries, waiting and joining, and gives one answer. The
  scenarios use an Art-Net gateway; USB DMX interfaces work the same way.

  Rule: Form of a query

    @F-42 @D-14
    Scenario: GET
      The answer has the format RAW.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And the parameter 0060 of the device is 01 00 00 2A
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(SUCCESS) with the bytes 01 00 00 2A
      And the device got these requests
        | request  | bytes |
        | GET 0060 |       |

    @F-42 @D-14
    Scenario: SET
      Given an Art-Net gateway with the RDM device 6574:00000001
      When client A sends STATE_QUERY(RDM_SET 6574:00000001/00f0 000A) for RDM over UDP
      Then client A gets STATE_ANSWER(SUCCESS) without data
      And the device got these requests
        | request  | bytes |
        | SET 00F0 | 00 0A |

    @F-42
    Scenario Outline: The target <target> is <what>
      Given an Art-Net gateway with the RDM device 6574:00000001
      When client A sends STATE_QUERY(RDM_GET <target>) for RDM over UDP
      Then client A gets STATE_ANSWER(SUCCESS) without data
      And the device was asked with the sub-device <sub_device>

      Examples:
        | target                  | what             | sub_device |
        | 6574:00000001/0060      | the root device  | 0          |
        | 6574:00000001/0060/0001 | the sub-device 1 | 1          |

    @F-42
    Scenario Outline: The target <target> is refused: <fault>
      Given the setting "/outputs/rdm/enabled" is true
      When client A sends STATE_QUERY(RDM_GET <target>) for RDM over UDP
      Then client A gets STATE_ERROR(VALIDATION_FAILED)

      Examples:
        | target                 | fault                                |
        | 6574:00000001          | no parameter                         |
        | 6574:00000001/0060/1/2 | too many parts                       |
        | 6574:00000001/zz       | no hexadecimal number                |
        | ffff:ffffffff/0060     | all devices                          |
        | 6574:ffffffff/0060     | all devices of a manufacturer        |
        | 6574:00000001/0000     | no parameter has this number         |
        | 6574:00000001/0020     | the server uses QUEUED_MESSAGE itself |

    @F-42
    Scenario Outline: <count> bytes of data are <result>
      Given an Art-Net gateway with the RDM device 6574:00000001
      When client A sends STATE_QUERY(RDM_SET 6574:00000001/00f0) with <count> extra bytes
      Then client A gets <answer>

      Examples:
        | count | result   | answer                         |
        | 231   | accepted | STATE_ANSWER(SUCCESS)          |
        | 232   | refused  | STATE_ERROR(VALIDATION_FAILED) |

    @F-42
    Scenario Outline: Only queries go to RDM, not <packet>
      When client A sends <packet> for RDM over UDP
      Then client A gets STATE_ERROR(INCOMPATIBLE_PROTOCOL)

      Examples:
        | packet        |
        | CONTROL_CUE   |
        | CONTROL_PARAM |

  Rule: Ways to the devices

    @F-43
    Scenario Outline: One gateway: <address>
      The port of the address does not matter.

      Given an Art-Net gateway with the RDM device 6574:00000001
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP at <address>
      Then client A gets STATE_ANSWER(<status>)

      Examples:
        | address       | status    |
        | 10.0.0.9:6454 | SUCCESS   |
        | 10.0.0.9:0    | SUCCESS   |
        | 10.0.0.8:6454 | NOT_FOUND |

    @F-43
    Scenario Outline: The interface <iface> does not search the Art-Net gateways
      TCP stands for the RDMnet Broker, USB and SERIAL for the USB DMX
      interfaces.

      Given an Art-Net gateway with the RDM device 6574:00000001
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over <iface>
      Then client A gets <answer>

      Examples:
        | iface  | answer                  |
        | TCP    | STATE_ANSWER(NOT_FOUND) |
        | USB    | STATE_ANSWER(NOT_FOUND) |
        | SERIAL | STATE_ANSWER(NOT_FOUND) |

    @F-43
    Scenario Outline: An address of another kind: <iface> at <address>
      Given the setting "/outputs/rdm/enabled" is true
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over <iface> at <address>
      Then client A gets STATE_ERROR(VALIDATION_FAILED) with the text "RDM takes an IPv4 address over UDP and TCP"

      Examples:
        | iface | address       |
        | UDP   | port 0        |
        | UDP   | 0403:6001     |
        | USB   | 10.0.0.9:6454 |

    @F-42
    Scenario: RDM is off
      It is off unless it is switched on. When another program has the Art-Net
      port is in the folder 05.

      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ERROR(CONFIG_ERROR) with the text "is disabled"

  Rule: One query, one answer

    @F-42
    Scenario Outline: The device refuses with the reason <reason>
      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device answers next with NACK <reason>
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(ERROR) with the bytes <reason>

      Examples:
        | reason |
        | 00 00  |
        | 00 06  |

    @F-42
    Scenario: The device is in no list
      Given an Art-Net gateway with the RDM device 6574:00000001
      When client A sends STATE_QUERY(RDM_GET 6574:00000002/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(NOT_FOUND) without data

    @F-25 @F-42
    Scenario: The device does not answer
      The request is sent 3 times, with 1 second for each answer.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device is silent
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(NOT_FOUND) 2.9 to 3.5 seconds later
      And the device got 3 requests, 0.9 to 1.2 seconds apart

    @F-25 @F-42
    Scenario: A late answer to an earlier try counts too
      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device needs 1.3 seconds for each answer
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(SUCCESS) 1.2 to 1.7 seconds later

    @F-42
    Scenario Outline: The device needs time: ACK_TIMER with <tenths> tenths of a second
      The server waits for that time, at least 100 milliseconds, and then
      fetches the answer with QUEUED_MESSAGE.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device answers next with ACK_TIMER <timer>
      And the device then has 01 02 for GET 0060 in its queue
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(SUCCESS) <least> to <most> seconds later
      And the device got 1 requests

      Examples:
        | tenths | timer | least | most |
        | 10     | 00 0A | 1     | 1.4  |
        | 0      | 00 00 | 0.1   | 0.5  |

    @F-42
    Scenario: Other devices on the line are served meanwhile
      Given an Art-Net gateway with the RDM devices 6574:00000001 and 6574:00000002
      And the device 6574:00000001 answers next with ACK_TIMER 00 1E
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      And client B sends STATE_QUERY(RDM_GET 6574:00000002/0060) for RDM over UDP
      Then client B gets STATE_ANSWER(SUCCESS) 0 to 1.5 seconds later
      And client A gets no answer

    @F-42
    Scenario: The queue does not have the answer to a GET
      The GET is sent again.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And the parameter 0060 of the device is 01 02
      And the device answers next with ACK_TIMER 00 01
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(SUCCESS) with the bytes 01 02
      And the device got these requests
        | request  | bytes |
        | GET 0060 |       |
        | GET 0060 |       |

    @F-42
    Scenario: The queue does not have the answer to a SET
      The server asks the queue again each second. It never sets twice.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device answers next with ACK_TIMER 00 01
      When client A sends STATE_QUERY(RDM_SET 6574:00000001/00f0 000A) for RDM over UDP
      And nothing changes for 3 seconds
      And the device puts the answer to SET 00F0 in its queue
      Then client A gets STATE_ANSWER(SUCCESS) without data
      And the device got 1 requests

    @F-42
    Scenario Outline: A device without a queue that puts off a <request>
      It refuses QUEUED_MESSAGE. Nobody knows how a SET ended.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device has no queue
      And the device answers next with ACK_TIMER 00 01
      When client A sends STATE_QUERY(<query>) for RDM over UDP
      Then client A gets STATE_ANSWER(<status>)
      And the device got <count> requests

      Examples:
        | request | query                           | status  | count |
        | GET     | RDM_GET 6574:00000001/0060      | SUCCESS | 2     |
        | SET     | RDM_SET 6574:00000001/00f0 000A | BUSY    | 1     |

    @F-42
    Scenario: The device puts the answer off again and again
      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device puts every answer off for 5 seconds
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(BUSY) 29.5 to 36 seconds later

    @F-42
    Scenario: An answer in parts
      The server repeats the GET and joins the parts.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device answers next with ACK_OVERFLOW 01 02
      And the device answers next with ACK_OVERFLOW 03 04
      And the device answers next with ACK 05
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(SUCCESS) with the bytes 01 02 03 04 05
      And the device got 3 requests

    @F-42
    Scenario: An answer of more than 60000 bytes
      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device answers 300 times with ACK_OVERFLOW and 231 bytes
      When client A sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client A gets STATE_ANSWER(PARTIAL) with 60000 bytes

    @F-42
    Scenario: The answer to a SET in parts
      Asking for the next part would set again.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device answers next with ACK_OVERFLOW 01 02
      When client A sends STATE_QUERY(RDM_SET 6574:00000001/00f0 000A) for RDM over UDP
      Then client A gets STATE_ANSWER(PARTIAL) with the bytes 01 02
      And the device got 1 requests

    @F-25
    Scenario: One request at a time on each line
      Requests for one device stay in order.

      Given an Art-Net gateway with the RDM devices 6574:00000001 and 6574:00000002
      And each device needs 0.2 seconds for each answer
      When client A sends 3 times STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      And client B sends 3 times STATE_QUERY(RDM_GET 6574:00000002/0060) for RDM over UDP
      Then client A gets 3 times STATE_ANSWER(SUCCESS), in the order of the queries
      And client B gets 3 times STATE_ANSWER(SUCCESS), in the order of the queries
      And the gateway never had two requests at a time

    @F-25
    Scenario: Too many requests
      A line keeps 64 of them.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And the device is silent
      When client A sends 64 times STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      And client B sends STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      Then client B gets STATE_ANSWER(BUSY) 0 to 0.5 seconds later
      And "/info/metrics/since_start/outputs/rdm/busy" is at least 1

    @F-45
    Scenario: The session ends
      Its requests are dropped, those of other sessions go on.

      Given an Art-Net gateway with the RDM device 6574:00000001
      And each device needs 0.5 seconds for each answer
      When client A sends 10 times STATE_QUERY(RDM_GET 6574:00000001/0060) for RDM over UDP
      And client B sends STATE_QUERY(RDM_GET 6574:00000001/0080) for RDM over UDP
      And client A disconnects
      Then client B gets STATE_ANSWER(SUCCESS) 0.4 to 2.5 seconds later

  Rule: Parts of RDM that are missing

    @not_built
    Scenario Outline: The server does not <what>
      Then the server does not <what>

      Examples:
        | what                                             |
        | translate the parameters to JSON                 |
        | send one request to many devices                 |
        | run a Broker or act as an RDMnet gateway         |
        | use a real ESTA manufacturer ID                  |
