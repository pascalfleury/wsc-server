# Sources: FUNCTIONAL.org F-10..F-19, CODEC.org; libwsc/types.h,
# libwsc/wsc_constants.h, libwsc/packet.cc, libwsc/transport.cc,
# libwsc/address.cc
Feature: WSC 1.1.0 wire format
  Every packet is a 19-byte header, a payload and an optional Transport
  Descriptor. All numbers are big-endian.

  Rule: The header

    @F-10
    Scenario: The bytes of a packet and of its answer
      A client asks with STATE_QUERY(KEEPALIVE) and the setting
      "/server/keepalive_id" is off, so that the answer has no data. The header of
      both is
        magic            4 bytes, "WSC!"
        version          3 bytes: major, minor, patch; the server sends 1.1.0
        message type     2 bytes
        flags            2 bytes
        id               4 bytes, 1 to 4294967295
        payload length   2 bytes
        transport length 2 bytes, 0 without a Transport Descriptor

      Given the setting "/server/keepalive_id" is false
      When client A sends the bytes 57534321 010100 F000 0000 00000007 0003 0000 000000
      Then client A gets the bytes 57534321 010100 F001 0000 00000001 0008 0000 00000007 00 00 0000

    @F-11
    Scenario Outline: Message types: <type>
      Then the message type <type> has the code <code>

      Examples:
        | type            | code   |
        | STREAM_CHANNELS | 0x1000 |
        | STREAM_TIMECODE | 0x1003 |
        | CONTROL_CUE     | 0x2000 |
        | CONTROL_PARAM   | 0x2001 |
        | TUNNEL_RAW      | 0xE000 |
        | STATE_QUERY     | 0xF000 |
        | STATE_ANSWER    | 0xF001 |
        | STATE_ERROR     | 0xF004 |

    @F-14
    Scenario Outline: Flags: <flag>, <meaning>
      Then the flag <flag> has the code <code>

      Examples:
        | flag | code   | meaning                                |
        | TR   | 0x8000 | a Transport Descriptor follows         |
        | GW   | 0x4000 | the gateway shall forward the packet   |
        | ACK  | 0x2000 | the sender wants an answer             |
        | MC   | 0x1000 | send by multicast or broadcast         |
        | TS   | 0x0800 | a timestamp comes first; not supported |

    @F-19
    Scenario: Reserved flag bits are ignored
      When client A sends the bytes 57534321 010100 F000 07FF 00000007 0003 0000 000000
      Then client A gets STATE_ANSWER(SUCCESS) for the query 7

  Rule: Decoding checks in a fixed order

    @F-15
    Scenario Outline: Dropped without an answer: <what>
      When client A sends the bytes <bytes>
      Then client A gets no answer
      And client A is still connected

      Examples:
        | what                               | bytes                                         |
        | 18 bytes that begin with the magic | 57534321 010100 F000 0000 00000007 0003 00    |
        | a wrong magic                      | 57534322 010100 F000 0000 00000007 0003 0000 000000 |

    @F-15
    Scenario: Dropped without an answer: an empty message
      When client A sends an empty message
      Then client A gets no answer
      And client A is still connected

    @F-12 @F-15 @F-18 @F-19
    Scenario Outline: Refused with <code>: <fault>
      The checks are made in this order, and the first that fails decides.

      When client A sends the bytes 57534321 <bytes>
      Then client A gets STATE_ERROR(<code>)

      Examples:
        | fault                                            | code                   | bytes                                                                  |
        | major version 0                                  | PROTOCOL_VERSION       | 000100 F000 0000 00000007 0003 0000 000000                             |
        | major version 2                                  | PROTOCOL_VERSION       | 020000 F000 0000 00000007 0003 0000 000000                             |
        | major version 2 and an unknown message type      | PROTOCOL_VERSION       | 020000 9999 0000 00000007 0003 0000 000000                             |
        | an unknown message type                          | INVALID_MESSAGE_TYPE   | 010100 9999 0000 00000007 0003 0000 000000                             |
        | an unknown message type and wrong lengths        | INVALID_MESSAGE_TYPE   | 010100 9999 0000 00000007 0009 0000 000000                             |
        | lengths that are more than the bytes that follow | MALFORMED_PACKET       | 010100 F000 0000 00000007 0009 0000 000000                             |
        | lengths that are less than the bytes that follow | MALFORMED_PACKET       | 010100 F000 0000 00000007 0002 0000 000000                             |
        | id 0                                             | MALFORMED_PACKET       | 010100 F000 0000 00000000 0003 0000 000000                             |
        | GW = 1 and TR = 0                                | MISSING_TRANSPORT_FLAG | 010100 F000 4000 00000007 0003 0000 000000                             |
        | a Transport Descriptor and TR = 0                | MISSING_TRANSPORT_FLAG | 010100 F000 0000 00000007 0003 0004 000000 03 01 00 00                 |
        | TR = 1 and no Transport Descriptor               | MISSING_TRANSPORT      | 010100 F000 8000 00000007 0003 0000 000000                             |
        | TS = 1                                           | VALIDATION_FAILED      | 010100 F000 0800 00000007 0003 0000 000000                             |
        | a payload that is too short                      | MALFORMED_PACKET       | 010100 F000 0000 00000007 0002 0000 0000                               |
        | levels that are fewer than their count           | MALFORMED_PACKET       | 010100 1000 0000 00000007 0008 0000 0005 0001 0003 FFFF                |
        | a byte after the levels                          | MALFORMED_PACKET       | 010100 1000 0000 00000007 0009 0000 0005 0001 0002 FFFF 00             |
        | an unknown value type in CONTROL_PARAM           | MALFORMED_PACKET       | 010100 2001 0000 00000007 0007 0000 0003 02 81 00 0D 01                |
        | a Transport Descriptor that is cut               | MISSING_TRANSPORT      | 010100 F000 8000 00000007 0003 0003 000000 03 01 00                    |
        | a Transport Descriptor with a byte left over     | MISSING_TRANSPORT      | 010100 F000 8000 00000007 0003 0005 000000 03 01 00 00 00              |
        | a Transport Descriptor with the address type 7   | MISSING_TRANSPORT      | 010100 F000 8000 00000007 0003 0004 000000 03 01 07 00                 |

    @F-12
    Scenario Outline: The version <version> is accepted
      When client A sends the bytes 57534321 <bytes> F000 0000 00000007 0003 0000 000000
      Then client A gets STATE_ANSWER(SUCCESS) for the query 7

      Examples:
        | version | bytes  |
        | 1.0.0   | 010000 |
        | 1.1.7   | 010107 |
        | 1.9.0   | 010900 |

  Rule: Payloads

    @F-10 @F-11
    Scenario: STREAM_CHANNELS
      universe u16, first channel u16, count u16, then one byte for each level

      When client A sends the bytes 57534321 010100 1000 D000 00000007 0008 0004 0005 0001 0002 C8C8 03 01 00 00
      Then sACN universe 5 by multicast gets level 200 in the channels 1 to 2

    @F-11
    Scenario: STREAM_TIMECODE
      hours, minutes, seconds, frames and rate, one byte each

      When client A sends the bytes 57534321 010100 1003 D000 00000007 0005 0004 01020304 19 02 01 00 00
      Then 10.0.0.255:6454 gets an ArtTimeCode with 01:02:03:04 and the type 1

    @F-10 @F-11
    Scenario: CONTROL_CUE
      address length u16, address, action u8

      When client A sends the bytes 57534321 010100 2000 C000 00000007 0008 000A 0005 01 19 80 2A 00 01 15 01 01 0A000009 1F40 00
      Then 10.0.0.9:8000 gets the OSC message /lighting/cue/42/START

    @F-10 @F-11
    Scenario: CONTROL_PARAM
      address length u16, address, value type u8, value

      When client A sends the bytes 57534321 010100 2001 C000 00000007 000A 000A 0003 02 81 00 09 3F000000 15 01 01 0A000009 1F40 00
      Then 10.0.0.9:8000 gets the OSC message /audio/level with float32 0.5

    @F-10 @F-11
    Scenario: TUNNEL_RAW
      any bytes

      When client A sends the bytes 57534321 010100 E000 C000 00000007 0003 0004 010203 FF 01 00 00
      Then client A gets STATE_ERROR(NO_ROUTE) with the id 7

    @F-10 @F-11
    Scenario: STATE_QUERY and STATE_ANSWER
      Query: query type u8, target length u16, target, then any other bytes.
      Answer: query id u32, status u8, format u8, data length u16, data. The
      format is 0 for RAW and 1 for JSON.

      When client A sends the bytes 57534321 010100 F000 C000 00000007 0004 0004 80 0000 00 03 01 00 00
      Then client A gets the bytes 57534321 010100 F001 0000 00000001 000A 0000 00000007 00 01 0002 5B5D

    @F-10 @F-11
    Scenario: STATE_ERROR
      code u16, message length u16, message, context length u16, context. This
      one says "TS flag is not specified by WSC 1.1.0", and the context is "{}".

      When client A sends the bytes 57534321 010100 F000 0800 00000007 0003 0000 000000
      Then client A gets the bytes 57534321 010100 F004 0000 00000007 002D 0000 000A 0025 545320666C6167206973206E6F74207370656369666965642062792057534320312E312E30 0002 7B7D

    Scenario Outline: Cue actions: <action>
      Then the cue action <action> has the code <code>

      Examples:
        | action  | code |
        | LOAD    | 0    |
        | START   | 1    |
        | STOP    | 2    |
        | PAUSE   | 3    |
        | RESUME  | 4    |
        | RELEASE | 5    |

    Scenario Outline: Value types of CONTROL_PARAM: <type>
      Then the value type <type> has the code <code>
      When client A sends CONTROL_PARAM(audio.level = <type> <value>) for OSC over UDP at 10.0.0.9:8000
      Then 10.0.0.9:8000 gets the OSC message /audio/level with <argument>

      Examples: The size of a STRING is a u16 before it
        | type   | code | value       | argument          |
        | U8     | 0x01 | 200         | int32 200         |
        | U16    | 0x02 | 60000       | int32 60000       |
        | U32    | 0x03 | 4000000000  | int64 4000000000  |
        | U64    | 0x04 | 5000000000  | int64 5000000000  |
        | I8     | 0x05 | -5          | int32 -5          |
        | I16    | 0x06 | -500        | int32 -500        |
        | I32    | 0x07 | -70000      | int32 -70000      |
        | I64    | 0x08 | -5000000000 | int64 -5000000000 |
        | F32    | 0x09 | 0.5         | float32 0.5       |
        | F64    | 0x0A | 0.25        | float32 0.25      |
        | STRING | 0x0B | "hello"     | string "hello"    |
        | BOOL   | 0x0C | true        | int32 1           |

    @F-42 @D-14 @D-20
    Scenario Outline: Query types: <type>, <origin>
      Then the query type <type> has the code <code>

      Examples:
        | type      | code | origin                      |
        | KEEPALIVE | 0x00 | part of WSC 1.1.0           |
        | DISCOVER  | 0x80 | an extension of this server |
        | RDM_GET   | 0x81 | an extension of this server |
        | RDM_SET   | 0x82 | an extension of this server |

    Scenario Outline: Status of a STATE_ANSWER: <status>
      Then the status <status> has the code <code>

      Examples:
        | status        | code |
        | SUCCESS       | 0    |
        | PARTIAL       | 1    |
        | ERROR         | 2    |
        | NOT_FOUND     | 3    |
        | NOT_SUPPORTED | 4    |
        | BUSY          | 5    |

    @F-15
    Scenario Outline: Error codes: <error>
      Then the error <error> has the code <code>

      Examples:
        | error                  | code |
        | PROTOCOL_VERSION       | 0x01 |
        | INVALID_MESSAGE_TYPE   | 0x02 |
        | MALFORMED_PACKET       | 0x03 |
        | INCOMPATIBLE_PROTOCOL  | 0x04 |
        | INCOMPATIBLE_IFACE     | 0x05 |
        | MISSING_TRANSPORT      | 0x06 |
        | MISSING_TRANSPORT_FLAG | 0x07 |
        | INVALID_TUNNEL         | 0x08 |
        | NO_ROUTE               | 0x09 |
        | VALIDATION_FAILED      | 0x0A |
        | CONFIG_ERROR           | 0x0B |

  Rule: The Transport Descriptor

    @F-10 @F-14
    Scenario: Fields of the Transport Descriptor
      protocol u8, interface u8, address type u8, address, number of parameters
      u8, then for each parameter key u8, length u8 and value

      When client A sends the bytes 57534321 010100 1000 C000 00000007 0007 000D 0005 0001 0001 C8 03 01 01 0A000009 15C0 01 01 01 96
      Then sACN universe 5 to 10.0.0.9:5568 gets level 200 in the channel 1 with the priority 150

    @F-14
    Scenario Outline: Protocols: <protocol>
      Then the protocol <protocol> has the code <code>

      Examples:
        | protocol  | code |
        | DMX512    | 0x01 |
        | ARTNET    | 0x02 |
        | SACN      | 0x03 |
        | KINET     | 0x04 |
        | RDM       | 0x05 |
        | MIDI      | 0x10 |
        | MIDI2     | 0x11 |
        | MSC       | 0x12 |
        | MTC       | 0x13 |
        | MMC       | 0x14 |
        | OSC       | 0x15 |
        | NDI       | 0x20 |
        | VISCA     | 0x21 |
        | MODBUS    | 0x30 |
        | CANOPEN   | 0x31 |
        | ETHERCAT  | 0x32 |
        | PROFINET  | 0x33 |
        | GPIGPO    | 0x40 |
        | TALLY     | 0x41 |
        | HTTP      | 0xF0 |
        | WEBSOCKET | 0xF1 |
        | MQTT      | 0xF2 |
        | RAW       | 0xFF |

    Scenario Outline: Interfaces: <iface>
      Then the interface <iface> has the code <code>

      Examples:
        | iface     | code |
        | UDP       | 1    |
        | TCP       | 2    |
        | SERIAL    | 3    |
        | USB       | 4    |
        | WEBSOCKET | 5    |
        | HTTP      | 6    |

    Scenario Outline: Address types: <type>, <layout>
      This query uses no address, but the server has to decode it.

      When client A sends the bytes 57534321 010100 F000 8000 00000007 0003 <length> 000000 15 01 <address> 00
      Then client A gets STATE_ANSWER(SUCCESS) for the query 7

      Examples:
        | type     | layout                               | length | address                                         |
        | NONE     | empty                                | 0004   | 00                                              |
        | IPV4     | 4 bytes address, port u16            | 000A   | 01 0A000009 1F40                                |
        | IPV6     | 16 bytes address, port u16           | 0016   | 02 FE800000000000000000000000000001 1F40        |
        | SERIAL   | port number u8                       | 0005   | 03 00                                           |
        | USB      | vendor id u16, product id u16        | 0008   | 04 0403 6001                                    |
        | HOSTNAME | length u8, that many bytes, port u16 | 0009   | 05 02 6162 1F40                                 |
        | URL      | length u8, that many bytes           | 0007   | 06 02 6162                                      |

    Scenario Outline: Parameters: <key>
      Then the parameter <key> has the code <code>

      Examples:
        | key       | code |
        | PRIORITY  | 1    |
        | TTL       | 2    |
        | BAUD_RATE | 3    |
        | SEQUENCE  | 4    |
        | IFACE_IDX | 5    |

    @D-22
    Scenario Outline: Only a PRIORITY of one byte counts: <what>
      When client A sends the bytes 57534321 010100 1000 D000 00000007 0007 <length> 0005 0001 0001 C8 03 01 00 <parameters>
      Then sACN universe 5 by multicast gets level 200 in the channel 1 with the priority <priority>

      Examples:
        | what                              | length | parameters               | priority |
        | the last of several is used       | 000A   | 02 01 01 14 01 01 1E     | 30       |
        | one of another length is ignored  | 000B   | 02 01 01 14 01 02 001E   | 20       |

  Rule: Addresses

    @F-10
    Scenario Outline: Segment of an address: <text>
      When client A sends the bytes 57534321 010100 2000 C000 00000007 <length> 000A <address> 01 15 01 01 0A000009 1F40 00
      Then 10.0.0.9:8000 gets the OSC message /<text>/START

      Examples: A segment is a known word, a number after 80, or any text after FE
        | text         | length | address              |
        | lighting     | 0005   | 0002 01 00           |
        | audio        | 0005   | 0002 02 00           |
        | video        | 0005   | 0002 03 00           |
        | motion       | 0005   | 0002 04 00           |
        | env          | 0005   | 0002 05 00           |
        | network      | 0005   | 0002 06 00           |
        | audio/cue    | 0006   | 0003 02 19 00        |
        | audio/level  | 0006   | 0003 02 81 00        |
        | audio/42     | 0007   | 0004 02 80 2A 00     |
        | audio/300    | 0009   | 0006 02 80 01 80 2C 00 |
        | audio/main   | 000B   | 0008 02 FE 04 6D61696E 00 |

    @F-19
    Scenario: Unknown tokens are kept
      When client A sends the bytes 57534321 010100 2000 C000 00000007 0006 000A 0003 02 F0 00 01 15 01 01 0A000009 1F40 00
      Then 10.0.0.9:8000 gets the OSC message /audio/0xf0/START

    Scenario: Tokens of the JavaScript SDK are known
      When client A sends the bytes 57534321 010100 2000 C000 00000007 0009 000A 0006 02 D5 D6 D7 D8 00 01 15 01 01 0A000009 1F40 00
      Then 10.0.0.9:8000 gets the OSC message /audio/start/pause/resume/stop/START

    @F-10
    Scenario Outline: An address that <fault>
      When client A sends the bytes 57534321 010100 2000 0000 00000007 <length> 0000 <address> 01
      Then client A gets STATE_ERROR(MALFORMED_PACKET)

      Examples:
        | fault                     | length | address              |
        | does not end with 00      | 0005   | 0002 02 81           |
        | has a byte after the 00   | 0006   | 0003 02 00 81        |
        | ends inside a number      | 0005   | 0002 02 80           |
        | ends inside a custom text | 0007   | 0004 02 FE 04 6D     |

    Scenario Outline: An address of <count> segments
      When client A sends a CONTROL_CUE whose address has <count> segments
      Then client A gets STATE_ERROR(<code>)

      Examples: The first is decoded, but it is not forwarded
        | count | code             |
        | 32    | NO_ROUTE         |
        | 33    | MALFORMED_PACKET |

  @unit
  Rule: The server never sends an invalid packet

    Scenario Outline: The encoder refuses what the decoder would not take
      When the server is asked to encode <packet>
      Then nothing is encoded and an error is returned

      Examples:
        | packet                                                    |
        | a packet with id 0                                        |
        | GW without TR                                             |
        | a Transport Descriptor without TR                         |
        | an address that is not valid                              |
        | a value whose size does not fit its type                  |
        | a payload field longer than 65535 bytes                   |
        | address data that does not fit the address type           |
        | more than 255 transport parameters                        |
        | a transport parameter longer than 255 bytes               |
        | any packet that is larger than the buffer                 |

    Scenario: Two numbers in a row cannot be encoded
      When the server is asked to encode an address with an index directly after an index
      Then it is refused, because it would read back as one 16-bit number

    @D-30
    Scenario: Any bytes can be decoded safely
      When the decoder gets random bytes
      Then it returns a packet or an error and never reads outside of the bytes
