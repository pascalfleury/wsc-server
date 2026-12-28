# Sources: FUNCTIONAL.org "Identity", D-28, D-29; src/core/identity.cc,
# src/core/uuid.cc, src/core/atomic_file.cc, src/outputs/sacn/sacn_streams.cc,
# src/outputs/rdm/rdm_adapter.cc, src/app/settings.h
Feature: Identity of a server
  Each server has an ID that never changes and a display name that the
  operator can change. Clients recognise a server by its ID, not by its name.

  Rule: The ID is made once and kept

    @F-01
    Scenario: The first start makes an ID
      It is a random UUID of version 4.

      Given there is no file "server-id" in the state directory
      When the server runs
      Then "/info/server/id" is a UUID of version 4
      And the file "server-id" is "/info/server/id" and a line break

    @F-01
    Scenario: Later starts use the same ID
      Given the file "server-id" in the state directory contains 0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10
      When the server runs
      Then "/info/server/id" is "0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10"
      When the server program is stopped
      And the server program starts again
      Then "/info/server/id" is "0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10"

    @F-01
    Scenario: Blanks around the ID do not matter
      Given the file "server-id" in the state directory has the text "  0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10 \n\n"
      Then "/info/server/id" is "0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10"

    @F-01
    Scenario: A wiped state directory gives a new ID
      Given the server runs
      And a client notes "/info/server/id"
      When the server program is stopped
      And the state directory is emptied
      And the server program starts again
      Then "/info/server/id" is no longer as noted

    @F-01
    Scenario Outline: A damaged ID file stops the start: <what>
      Given the file "server-id" in the state directory has the text <content>
      Then the server program ends at once with an error that says "<message>"
      And the file "server-id" still has the text <content>

      Examples:
        | what                   | content | message                    |
        | it is empty            | ""      | cannot read server ID from |
        | a text that is no UUID | "stage" | invalid server ID in       |

    @F-01 @unit
    Scenario: A crash never leaves half an ID
      When the server writes the file "server-id"
      Then it writes another file first and renames it to "server-id"

  Rule: Other identifiers follow from the ID

    @F-01 @D-28
    Scenario: The CID of the sACN output
      It is the name-based UUID of "sacn-output/default" in the namespace of the
      server's ID, so it stays the same across restarts, and differs between
      servers.

      Given the file "server-id" in the state directory contains 0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10
      When client A sends sACN universe 5 by multicast with level 100
      Then sACN universe 5 by multicast has the CID that is the UUID of "sacn-output/default" in the namespace of 0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10

    @F-46 @unit
    Scenario: The RDM UID follows from the ID
      Given a server with a stored ID
      Then its RDM UID has the ESTA prototype manufacturer 7ff0
      And the 32-bit device part comes from the name-based UUID of "rdm-uid"
      And the top bit of the device part is 0, so that it never looks like a broadcast

    @F-43 @D-45 @unit
    Scenario: The RDMnet component uses the server's ID as its CID
      Given RDM is enabled
      When the server connects to an RDMnet Broker
      Then its component ID there is the server's ID

  Rule: The display name can be changed

    @F-03
    Scenario: The name is the host name at first
      Then "/server/name" is the host name of the computer

    @F-03 @D-29 @D-48
    Scenario: A new name applies at once, and is kept
      Given the server runs
      And a client notes "/info/server/id"
      When a client sets "/server/name" to "Stage left"
      Then "/info/server/name" is "Stage left"
      And "/info/server/generation" is 1
      And "/info/server/id" is as noted
      When the server program is stopped
      And the server program starts again
      Then "/info/server/name" is "Stage left"

    @F-03
    Scenario Outline: A name of <length> characters is <result>
      When a client sets "/server/name" to a text of <length> characters
      Then the change is <result>

      Examples:
        | length | result                          |
        | 0      | refused with the code minLength |
        | 1      | accepted                        |
        | 63     | accepted                        |
        | 64     | refused with the code maxLength |

  Rule: The ID and the name are visible to clients

    @F-02 @F-03
    Scenario: The API names the server
      The mDNS announcement does too.

      Given the setting "/server/name" is "stage"
      And the file "server-id" in the state directory contains 0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10
      Then "/info/server/id" is "0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10"
      And "/info/server/name" is "stage"
      And "/info/placement/id" is "0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10"
      When a client sends GET /api/v1/info/server
      Then the answer has the server's ID in the header X-WSC-Server-Id
      And the answer has a text in "/version"

    @F-02 @D-48
    Scenario: The keepalive answer names the server, unless it is told not to
      WSC spec 04: the gateway MAY include system information.

      Given the file "server-id" in the state directory contains 0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10
      When client A sends STATE_QUERY(KEEPALIVE)
      Then client A gets STATE_ANSWER(SUCCESS) with the data {"server_id": "0c4d9d5e-2f0b-4c8e-9a53-6d1f7b2a8e10"}
      When a client sets "/server/keepalive_id" to false
      And client A sends STATE_QUERY(KEEPALIVE)
      Then client A gets STATE_ANSWER(SUCCESS) without data
