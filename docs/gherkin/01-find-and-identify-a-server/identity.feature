# Sources: FUNCTIONAL.org "Identity", D-28, D-29; src/core/identity.cc,
# src/core/uuid.cc, src/core/atomic_file.cc, src/outputs/sacn/sacn_streams.cc,
# src/outputs/rdm/rdm_adapter.cc, src/app/settings.h
Feature: Identity of a server
  Each server has an ID that never changes and a display name that the
  operator can change. Clients recognise a server by its ID, not by its name.

  Rule: The ID is made once and kept

    @F-01
    Scenario: The first start makes an ID
      Given a state directory without the file "server-id"
      When the server starts
      Then it makes a random UUID of version 4
      And the file "server-id" in the state directory holds this UUID and a line break

    @F-01
    Scenario: Later starts use the same ID
      Given a state directory whose file "server-id" holds a valid UUID
      When the server starts
      Then the server's ID is that UUID
      And the file is not changed

    @F-01
    Scenario: Blanks around the ID do not matter
      Given the file "server-id" holds a valid UUID with blanks around it
      When the server starts
      Then the server's ID is that UUID

    @F-01
    Scenario: A wiped state directory gives a new ID
      Given a server that has run before
      When its state directory is emptied and the server starts again
      Then the server has another ID

    @F-01
    Scenario Outline: A damaged ID file stops the start
      Given the file "server-id" <content>
      When the server starts
      Then the start fails with the message "<message>"
      And the file is not replaced

      Examples:
        | content                        | message                      |
        | is empty                       | cannot read server ID from   |
        | holds text that is no UUID     | invalid server ID in         |

    @F-01
    Scenario: A crash never leaves half an ID
      When the server writes the file "server-id"
      Then it writes another file first and renames it to "server-id"

  Rule: Other identifiers follow from the ID

    @F-01 @D-28
    Scenario: The sACN CID stays the same across restarts
      Given a server with a stored ID
      When the server starts twice
      Then its sACN output has the same CID both times
      And the CID is the name-based UUID of "sacn-output/default" in the server ID's namespace

    @D-28
    Scenario: The sACN CID differs from the server's ID and between servers
      Given two servers with different IDs
      Then their sACN CIDs differ
      And neither CID equals a server's ID

    @F-46
    Scenario: The RDM UID follows from the ID
      Given a server with a stored ID
      Then its RDM UID has the ESTA prototype manufacturer 7ff0
      And the 32-bit device part comes from the name-based UUID of "rdm-uid"
      And the top bit of the device part is 0, so that it never looks like a broadcast

    @F-43 @D-45
    Scenario: The RDMnet component uses the server's ID as its CID
      Given RDM is enabled
      When the server connects to an RDMnet Broker
      Then its component ID there is the server's ID

  Rule: The display name can be changed

    @F-03
    Scenario: The name is the host name at first
      Given no name is configured
      Then the display name is the host name

    @F-03 @D-29 @D-48
    Scenario: A new name applies at once
      Given a running server
      When a client sets "/server/name" to "Stage left" through the config API
      Then "/info/server" shows the name "Stage left" without a restart
      And the server is announced over mDNS under the name "Stage left"
      And the server's ID is unchanged
      And the name is kept across restarts

    @F-03
    Scenario Outline: The length of the name is limited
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
    Scenario Outline: Where a client finds the ID and the name
      Given a running server
      When a client reads <place>
      Then it finds <what>

      Examples:
        | place                                      | what                                         |
        | the DNS-SD service instance                | the display name as the instance name        |
        | the mDNS TXT record                        | the ID and the display name                  |
        | GET /api/v1/info/server                    | the ID, the name and the version             |
        | GET /api/v1/info/placement                 | the ID                                       |
        | the header X-WSC-Server-Id of an API reply | the ID                                       |

    @F-02
    Scenario: The keepalive answer names the server
      Given a WSC session
      When the client sends STATE_QUERY(KEEPALIVE)
      Then the STATE_ANSWER has the format JSON and the data {"server_id": "<the ID>"}

    @F-02 @D-48
    Scenario: The keepalive answer without the ID
      # WSC spec 04: the gateway MAY include system information.
      Given a WSC session
      When a client sets "/server/keepalive_id" to false
      And the client sends STATE_QUERY(KEEPALIVE)
      Then the STATE_ANSWER has the format RAW and empty data
      And the mDNS TXT record and the config API still name the ID
