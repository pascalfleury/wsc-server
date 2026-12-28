"""OSC 1.0 messages, written from the specification."""

import http.server
import json
import re
import struct
import threading
import time

TAGS = {"int32": "i", "int64": "h", "float32": "f", "float64": "d",
        "string": "s"}


def _text(value):
    data = value.encode() + b"\0"
    return data + bytes(-len(data) % 4)


def encode(path, tags="", *values):
    data = _text(path) + _text("," + tags)
    values = iter(values)
    for tag in tags:
        if tag in "ihfd":
            data += struct.pack("!" + {"h": "q"}.get(tag, tag), next(values))
        elif tag in "sS":
            data += _text(next(values))
        elif tag == "b":
            blob = next(values)
            data += struct.pack("!i", len(blob)) + blob + bytes(-len(blob) % 4)
        elif tag == "t":
            data += bytes(8)
    return data


def bundle(*messages):
    return b"#bundle\0" + bytes(7) + b"\1" + b"".join(
        struct.pack("!i", len(m)) + m for m in messages)


def decode(data):
    """Path, type tags and arguments; every byte must be as OSC wants it."""
    texts = []

    def text(at):
        end = data.index(b"\0", at)
        next_at = end + 4 - end % 4
        assert not any(data[end:next_at]) and next_at <= len(data), data
        return data[at:end].decode(), next_at
    path, at = text(0)
    tags, at = text(at)
    assert path[0] == "/" and tags[0] == ",", data
    for tag in tags[1:]:
        if tag in "ihfd":
            value, = struct.unpack_from("!" + {"h": "q"}.get(tag, tag), data,
                                        at)
            at += 8 if tag in "hd" else 4
        elif tag == "s":
            value, at = text(at)
        else:
            value = None
        texts.append(value)
    assert at == len(data), data
    return path, tags[1:], texts


class Message:
    """Such as "/audio/level with float32 0.5", "/cue with the type tag T" or
    "/a with int32 1 and string "b""."""

    ARGUMENT = (r"(?:the type tag [TFNIbt]|string \"[^\"]*\"|"
                r"(?:int32|int64|float32|float64) -?[\d.]+)")
    PATTERN = rf"/\S*(?: with {ARGUMENT}(?: and {ARGUMENT})*)?"

    def __init__(self, text):
        self.text = text
        self.path, _, arguments = text.partition(" with ")
        self.tags, self.values = "", []
        for argument in re.findall(self.ARGUMENT, arguments):
            kind, value = argument.rsplit(" ", 1) if (
                argument.startswith("the ")) else argument.split(" ", 1)
            if kind == "the type tag":
                self.tags += value
                self.values.append(b"blob!" if value == "b" else None)
            else:
                self.tags += TAGS[kind]
                self.values.append(
                    value.strip('"') if kind == "string" else
                    float(value) if kind[0] == "f" else int(value))

    def encode(self):
        return encode(self.path, self.tags,
                      *(v for v in self.values if v is not None))

    def matches(self, decoded):
        path, tags, values = decoded
        return (path, tags) == (self.path, self.tags) and all(
            a == b if not isinstance(b, float) else abs(a - b) < 1e-6
            for a, b in zip(values, self.values))


class QueryDevice:
    """A device that tells its methods over HTTP, as OSCQuery wants it."""

    HOST = {"NAME": "Mixer", "OSC_PORT": 8000, "OSC_IP": "10.0.0.9",
            "OSC_TRANSPORT": "UDP"}

    def __init__(self, methods):
        self.methods = methods
        self.answers = True
        self.requests = []  # when the methods were asked for
        self._closed = threading.Event()
        device = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                if self.path == "/":
                    device.requests.append(time.monotonic())
                if not device.answers:
                    device._closed.wait()
                    return
                body = json.dumps(device.HOST if "HOST_INFO" in self.path
                                  else device.tree()).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *_):
                pass

        self._server = http.server.ThreadingHTTPServer(("", 0), Handler)
        self._server.daemon_threads = True
        self.port = self._server.server_port
        threading.Thread(target=self._server.serve_forever,
                         daemon=True).start()

    def tree(self):
        return {"FULL_PATH": "/", "CONTENTS": {
            method["FULL_PATH"][1:]: method for method in self.methods}}

    def close(self):
        self._closed.set()
        self._server.shutdown()
        self._server.server_close()
