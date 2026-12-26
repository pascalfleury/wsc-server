# Sources: FUNCTIONAL.org F-10..F-19, CODEC.org; libwsc/types.h,
# libwsc/wsc_constants.h, libwsc/packet.cc, libwsc/transport.cc,
# libwsc/address.cc
Feature: WSC 1.1.0 wire format
  Every packet is a 19-byte header, a payload and an optional Transport
  Descriptor. All numbers are big-endian.

  Rule: The header

    @F-10
    Scenario: Fields of the header
      Then the header has these fields in this order
        | field            | bytes | meaning                                         |
        | magic            | 4     | the fixed WSC magic                             |
        | version          | 3     | major, minor, patch; the server sends 1.1.0     |
        | message type     | 2     | see the table of message types                  |
        | flags            | 2     | see the table of flags                          |
        | id               | 4     | 1 to 4294967295, never 0                        |
        | payload length   | 2     | bytes of the payload                            |
        | transport length | 2     | bytes of the Transport Descriptor, 0 without it |

    @F-11
    Scenario Outline: Message types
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
    Scenario Outline: Flags
      Then the flag <flag> is the bit <bit> and means "<meaning>"

      Examples:
        | flag | bit    | meaning                                  |
        | TR   | 0x8000 | a Transport Descriptor follows           |
        | GW   | 0x4000 | the gateway shall forward the packet     |
        | ACK  | 0x2000 | the sender wants an answer               |
        | MC   | 0x1000 | send by multicast or broadcast           |
        | TS   | 0x0800 | a timestamp comes first; not supported   |

    @F-19
    Scenario: Reserved flag bits are ignored
      Given a valid packet
      When any of the flag bits 0 to 10 is set
      Then the packet is decoded as without them

  Rule: Decoding checks in a fixed order

    @F-15
    Scenario Outline: What is not WSC is dropped without an answer
      When a client sends <bytes>
      Then the server sends no answer
      And the session stays open

      Examples:
        | bytes                               |
        | an empty message                    |
        | 18 bytes that begin with the magic  |
        | 19 bytes with a wrong magic         |

    @F-12 @F-15 @F-18 @F-19
    Scenario Outline: The first check that fails decides the error
      When a client sends a packet with <fault>
      Then the server answers STATE_ERROR with the code <code>

      Examples:
        | fault                                                     | code                   |
        | major version 0 or 2                                      | PROTOCOL_VERSION       |
        | an unknown message type                                   | INVALID_MESSAGE_TYPE   |
        | a payload length and transport length unlike the rest     | MALFORMED_PACKET       |
        | id 0                                                      | MALFORMED_PACKET       |
        | GW = 1 and TR = 0                                         | MISSING_TRANSPORT_FLAG |
        | a Transport Descriptor and TR = 0                         | MISSING_TRANSPORT_FLAG |
        | TR = 1 and no Transport Descriptor                        | MISSING_TRANSPORT      |
        | TS = 1                                                    | VALIDATION_FAILED      |
        | a payload that is too short                               | MALFORMED_PACKET       |
        | bytes after the end of the payload's fields               | MALFORMED_PACKET       |
        | an unknown value type in CONTROL_PARAM                    | MALFORMED_PACKET       |
        | a cue or parameter address that does not end properly     | MALFORMED_PACKET       |
        | a Transport Descriptor that is cut or has bytes left over | MISSING_TRANSPORT      |

    @F-12
    Scenario Outline: Other minor and patch versions are accepted
      When a client sends a valid packet with the version <version>
      Then the packet is handled as version 1.1.0

      Examples:
        | version |
        | 1.0.0   |
        | 1.1.7   |
        | 1.9.0   |

  Rule: Payloads

    @F-10 @F-11
    Scenario Outline: Layout of each payload
      Then the payload of <type> is <layout>

      Examples:
        | type            | layout                                                                                          |
        | STREAM_CHANNELS | universe u16, start channel u16, count u16, then count bytes                                    |
        | STREAM_TIMECODE | hours u8, minutes u8, seconds u8, frames u8, rate u8                                            |
        | CONTROL_CUE     | address length u16, address, action u8                                                          |
        | CONTROL_PARAM   | address length u16, address, value type u8, value; a STRING has its length as u16 before it     |
        | TUNNEL_RAW      | any bytes                                                                                       |
        | STATE_QUERY     | query type u8, target length u16, target, then any extra bytes                                  |
        | STATE_ANSWER    | query id u32, status u8, format u8, data length u16, data                                       |
        | STATE_ERROR     | code u16, message, context                                                                      |

    Scenario Outline: Cue actions
      Then the cue action <action> has the code <code>

      Examples:
        | action  | code |
        | LOAD    | 0    |
        | START   | 1    |
        | STOP    | 2    |
        | PAUSE   | 3    |
        | RESUME  | 4    |
        | RELEASE | 5    |

    Scenario Outline: Value types of CONTROL_PARAM
      Then the value type <type> has the code <code> and <size>

      Examples:
        | type   | code | size                    |
        | U8     | 0x01 | 1 byte                  |
        | U16    | 0x02 | 2 bytes                 |
        | U32    | 0x03 | 4 bytes                 |
        | U64    | 0x04 | 8 bytes                 |
        | I8     | 0x05 | 1 byte                  |
        | I16    | 0x06 | 2 bytes                 |
        | I32    | 0x07 | 4 bytes                 |
        | I64    | 0x08 | 8 bytes                 |
        | F32    | 0x09 | 4 bytes                 |
        | F64    | 0x0A | 8 bytes                 |
        | STRING | 0x0B | its own length as u16   |
        | BOOL   | 0x0C | 1 byte                  |

    @F-42 @D-14 @D-20
    Scenario Outline: Query types
      Then the query type <type> has the code <code> and is <origin>

      Examples:
        | type      | code | origin                      |
        | KEEPALIVE | 0x00 | part of WSC 1.1.0           |
        | DISCOVER  | 0x80 | an extension of this server |
        | RDM_GET   | 0x81 | an extension of this server |
        | RDM_SET   | 0x82 | an extension of this server |

    Scenario Outline: Status of a STATE_ANSWER
      Then the answer status <status> has the code <code>

      Examples:
        | status        | code |
        | SUCCESS       | 0    |
        | PARTIAL       | 1    |
        | ERROR         | 2    |
        | NOT_FOUND     | 3    |
        | NOT_SUPPORTED | 4    |
        | BUSY          | 5    |

    Scenario: Formats of a STATE_ANSWER
      Then the data of an answer has the format RAW with the code 0 or JSON with the code 1

    @F-15
    Scenario Outline: Error codes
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
      Then the descriptor is protocol u8, interface u8, address type u8, address data, number of parameters u8, then for each parameter key u8, length u8 and value

    @F-14
    Scenario Outline: Protocols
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

    Scenario Outline: Interfaces
      Then the interface <iface> has the code <code>

      Examples:
        | iface     | code |
        | UDP       | 1    |
        | TCP       | 2    |
        | SERIAL    | 3    |
        | USB       | 4    |
        | WEBSOCKET | 5    |
        | HTTP      | 6    |

    Scenario Outline: Address types
      Then the address type <type> has the code <code> and its data is <data>

      Examples:
        | type     | code | data                                    |
        | NONE     | 0    | empty                                   |
        | IPV4     | 1    | 4 bytes address, port u16               |
        | IPV6     | 2    | 16 bytes address, port u16              |
        | SERIAL   | 3    | port number u8                          |
        | USB      | 4    | vendor id u16, product id u16           |
        | HOSTNAME | 5    | length u8, that many bytes, port u16    |
        | URL      | 6    | length u8, that many bytes              |

    Scenario: An unknown address type cannot be decoded
      When a client sends a Transport Descriptor with the address type 7
      Then the server answers STATE_ERROR(MISSING_TRANSPORT)

    Scenario Outline: Parameters
      Then the parameter <key> has the code <code>

      Examples:
        | key       | code |
        | PRIORITY  | 1    |
        | TTL       | 2    |
        | BAUD_RATE | 3    |
        | SEQUENCE  | 4    |
        | IFACE_IDX | 5    |

    @D-22
    Scenario: Only a PRIORITY of one byte counts
      When a descriptor holds several PRIORITY parameters
      Then the last one that is one byte long is used
      And one of any other length is ignored

  Rule: Addresses

    @F-10
    Scenario Outline: Segments of an address
      Then the bytes <bytes> are the segment "<text>"

      Examples:
        | bytes                   | text             |
        | 01                      | lighting         |
        | 02                      | audio            |
        | 03                      | video            |
        | 04                      | motion           |
        | 05                      | env              |
        | 06                      | network          |
        | 19                      | cue              |
        | 81                      | level            |
        | 80 2A                   | 42               |
        | 80 01 80 2C             | 300              |
        | FE 04 'm' 'a' 'i' 'n'   | main             |

    @F-10
    Scenario: The byte 00 ends an address
      Then an address must end with the byte 00
      And no byte may follow it

    @F-19
    Scenario: Unknown tokens are kept
      When an address holds a token that the registry does not know
      Then the address is accepted
      And the token is written as "0x" and two hexadecimal digits

    Scenario: Tokens of the JavaScript SDK are known
      Then the tokens D5, D6, D7 and D8 are "start", "pause", "resume" and "stop"

    @F-10
    Scenario Outline: Damaged addresses
      When a client sends a CONTROL_PARAM whose address <fault>
      Then the server answers STATE_ERROR(MALFORMED_PACKET)

      Examples:
        | fault                                         |
        | does not end with 00                          |
        | has bytes after the 00                        |
        | ends inside a number                          |
        | ends inside a custom text                     |
        | has more segments than the limit of the codec |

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
