"""WSC packets as the scenarios write them, such as

    CONTROL_CUE(lighting.cue.42 START) for OSC over UDP at 10.0.0.9:8000
    STREAM_CHANNELS(universe 5, level 100) for SACN over UDP with MC = 1

A packet with a protocol has GW = 1 and TR = 1, any other has both 0. What
"with" says comes last and can break the packet.
"""

import re
import socket
import struct

import wsc
from levels import Levels

TYPES = {name: code for code, name in wsc.TYPES.items()}
FLAGS = {"TR": 0x8000, "GW": 0x4000, "ACK": 0x2000, "MC": 0x1000, "TS": 0x0800}
PROTOCOLS = {
    "DMX512": 0x01, "ARTNET": 0x02, "SACN": 0x03, "KINET": 0x04, "RDM": 0x05,
    "MIDI": 0x10, "MIDI2": 0x11, "MSC": 0x12, "MTC": 0x13, "MMC": 0x14,
    "OSC": 0x15, "NDI": 0x20, "VISCA": 0x21, "MODBUS": 0x30, "CANOPEN": 0x31,
    "ETHERCAT": 0x32, "PROFINET": 0x33, "GPIGPO": 0x40, "TALLY": 0x41,
    "HTTP": 0xF0, "WEBSOCKET": 0xF1, "MQTT": 0xF2, "RAW": 0xFF}
INTERFACES = {"UDP": 1, "TCP": 2, "SERIAL": 3, "USB": 4, "WEBSOCKET": 5,
              "HTTP": 6}
PARAMETERS = {"PRIORITY": 1, "TTL": 2, "BAUD_RATE": 3, "SEQUENCE": 4,
              "IFACE_IDX": 5}
QUERIES = {"KEEPALIVE": 0x00, "DISCOVER": 0x80, "RDM_GET": 0x81,
           "RDM_SET": 0x82}
ACTIONS = {"LOAD": 0, "START": 1, "STOP": 2, "PAUSE": 3, "RESUME": 4,
           "RELEASE": 5}
VALUES = {"U8": (0x01, "B"), "U16": (0x02, "H"), "U32": (0x03, "I"),
          "U64": (0x04, "Q"), "I8": (0x05, "b"), "I16": (0x06, "h"),
          "I32": (0x07, "i"), "I64": (0x08, "q"), "F32": (0x09, "f"),
          "F64": (0x0A, "d"), "STRING": (0x0B, None), "BOOL": (0x0C, "?")}
TOKENS = {
    "lighting": 0x01, "audio": 0x02, "video": 0x03, "motion": 0x04,
    "env": 0x05, "network": 0x06, "layer": 0x10, "channel": 0x16,
    "cue": 0x19, "axis": 0x1D, "zone": 0x1E, "pan": 0x4A, "tilt": 0x4B,
    "speed": 0x72, "level": 0x81, "mute": 0x83, "position": 0xA0,
    "enabled": 0xA7, "start": 0xD5, "pause": 0xD6, "resume": 0xD7,
    "stop": 0xD8}
CODES = {"message type": TYPES, "flag": FLAGS, "protocol": PROTOCOLS,
         "interface": INTERFACES, "parameter": PARAMETERS,
         "query type": QUERIES, "cue action": ACTIONS,
         "value type": {k: v[0] for k, v in VALUES.items()},
         "error": {name: code for code, name in wsc.ERRORS.items()},
         "status": {name: code for code, name in enumerate(wsc.STATUSES)},
         "address segment": TOKENS}

ADDRESS = (r"port \d+|host [\w.]+:\d+|\[[0-9a-f:]+\]:\d+|"
           r"[0-9a-f]{4}:[0-9a-f]{4}|[\d.]+:\d+")


def address(text):
    """The WSC address "lighting.cue.42"."""
    data = b""
    for part in text.split("."):
        if part.isdigit():
            high, low = divmod(int(part), 256)
            data += (bytes([0x80, high]) if high else b"") + bytes([0x80, low])
        elif part in TOKENS:
            data += bytes([TOKENS[part]])
        else:
            data += bytes([0xFE, len(part)]) + part.encode()
    return data + b"\0"


def sized(data):
    return struct.pack("!H", len(data)) + data


def _where(text):
    """Address type and data of a Transport Descriptor."""
    if text is None:
        return b"\x00"
    if text.startswith("port "):
        return bytes([3, int(text[5:])])
    if text.startswith("host "):
        name, port = text[5:].rsplit(":", 1)
        return (bytes([5, len(name)]) + name.encode() +
                struct.pack("!H", int(port)))
    if text.startswith("["):
        host, port = text[1:].split("]:")
        return (b"\x02" + socket.inet_pton(socket.AF_INET6, host) +
                struct.pack("!H", int(port)))
    host, port = text.split(":")
    if "." in host:
        return b"\x01" + socket.inet_aton(host) + struct.pack("!H", int(port))
    return b"\x04" + struct.pack("!HH", int(host, 16), int(port, 16))


def _channels(text):
    universe, rest = re.fullmatch(
        r"universe (\d+), (.*)", text or "universe 1, level 100").groups()
    if many := re.fullmatch(r"(\d+) channels from (\d+)", rest):
        count, first = map(int, many.groups())
        values = bytes([100]) * count
    else:
        levels = Levels(rest)
        first, values = levels.first, levels.values
    return struct.pack("!HHH", int(universe), first, len(values)) + values


def _timecode(text):
    time, rate = (text or "01:02:03:04 at 25").split(" at ")
    return bytes([*map(int, time.split(":")), int(rate)])


def _cue(text):
    name, action = (text or "lighting.cue.1 START").rsplit(" ", 1)
    return sized(address(name)) + bytes([ACTIONS[action]])


def _param(text):
    name, value = (text or "audio.level = F32 0.5").split(" = ", 1)
    kind, value = value.split(" ", 1)
    code, form = VALUES[kind]
    if form is None:
        data = sized(value.strip('"').encode().replace(b"\\0", b"\0"))
    elif kind == "BOOL":
        data = bytes([value == "true"])
    else:
        data = struct.pack("!" + form, float(value) if kind[0] == "F" else
                           int(value))
    return sized(address(name)) + bytes([code]) + data


def _query(text):
    kind, _, target = (text or "KEEPALIVE").partition(" ")
    target, _, extra = target.partition(" ")
    return (bytes([QUERIES[kind] if kind in QUERIES else int(kind, 0)]) +
            sized(target.encode()) + bytes.fromhex(extra))


PAYLOADS = {
    "STREAM_CHANNELS": _channels, "STREAM_TIMECODE": _timecode,
    "CONTROL_CUE": _cue, "CONTROL_PARAM": _param, "STATE_QUERY": _query,
    "TUNNEL_RAW": lambda text: bytes.fromhex(text or "01 02"),
    "STATE_ANSWER": lambda _: bytes.fromhex("00000001 00 00 0000"),
    "STATE_ERROR": lambda _: bytes.fromhex("0009 0000 0000")}


class Packet:
    PATTERN = (
        rf"(?:{'|'.join(TYPES)})(?:\([^()]*\))?"
        rf"(?: for [A-Z0-9]+ over [A-Z]+(?: at (?:{ADDRESS}))?)?"
        r"(?: with [A-Z_]+ = [\w.]+(?:(?:, | and )[A-Z_]+ = [\w.]+)*)?")

    def __init__(self, text):
        self.text = text
        self.type, args, protocol, interface, where, options = re.fullmatch(
            r"([A-Z_]+)(?:\((.*)\))?(?: for (\w+) over (\w+)(?: at (.+?))?)?"
            r"(?: with (.*))?", text).groups()
        self.kind = TYPES[self.type]
        self.id = None
        self.payload = PAYLOADS[self.type](args)
        self.flags = 0
        parameters = []
        for option in re.findall(r"([A-Z_]+) = ([\w.]+)", options or ""):
            if option[0] in PARAMETERS:
                parameters.append(option)
        self.transport = b""
        if protocol:
            self.flags = FLAGS["TR"] | FLAGS["GW"]
            self.transport = bytes(
                [PROTOCOLS[protocol], INTERFACES[interface]]) + _where(where)
            self.transport += bytes([len(parameters)])
            for name, value in parameters:
                self.transport += bytes([PARAMETERS[name], 1, int(value)])
        for name, value in re.findall(r"([A-Z_]+) = ([\w.]+)", options or ""):
            if name in FLAGS:
                self.flags &= ~FLAGS[name]
                self.flags |= FLAGS[name] * int(value)
            elif name == "ID":
                self.id = int(value)
            elif name not in PARAMETERS:
                raise AssertionError(f"what is {name}?")

    def encode(self, packet_id):
        return wsc.encode(self.kind, self.flags, packet_id, self.payload,
                          self.transport)
