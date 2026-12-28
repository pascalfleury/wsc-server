"""The kinds of values in the text of the steps."""

import json

import parse
from behave import register_type

import osc
import packets
import world


def kind(name, pattern, make=str):
    """{x:name} in a step takes text of this pattern; the step gets make(x)."""
    register_type(**{name: parse.with_pattern(pattern)(lambda text:
                                                       make(text))})


def endpoint(text):
    host, port = text.split(":")
    return host, int(port)


def register():
    kind("Json", r'\[.*\]|\{.*\}|"[^"]*"|-?\d+(?:\.\d+)?|true|false|null',
         json.loads)
    kind("Path", r'[^" ]*')
    kind("Method", r"GET|PATCH|POST|PUT|DELETE")
    kind("Service", r"_[a-z-]+\._(?:tcp|udp)")
    kind("Adapter", r"net[01]", lambda text: int(text[3]))
    kind("To", r"[\d.]+:\d+", endpoint)
    kind("Levels", world.Levels.PATTERN, world.Levels)
    kind("Output", world.Output.PATTERN, world.Output)
    kind("Osc", osc.Message.PATTERN, osc.Message)
    kind("Packet", packets.Packet.PATTERN, packets.Packet)
    kind("Bytes", r"[0-9A-Fa-f ]+", bytes.fromhex)
    kind("Numbers", r"\d+(?:, \d+)*",
         lambda text: [int(n) for n in text.split(", ")])
    kind("Hex", r"[0-9A-Fa-f]{4}", lambda text: int(text, 16))
    kind("Uid", r"[0-9a-f]{4}:[0-9a-f]{8}")
    kind("RdmType", r"ACK|ACK_TIMER|NACK|ACK_OVERFLOW",
         lambda text: ("ACK", "ACK_TIMER", "NACK", "ACK_OVERFLOW").index(text))
    kind("Type", "|".join(packets.TYPES))
    kind("Kind", "|".join(packets.CODES))
