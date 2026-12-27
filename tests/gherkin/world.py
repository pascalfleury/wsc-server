"""What the steps of one scenario share: the servers, and all around them."""

import collections
import json
import os
import pathlib
import re
import sys
import tempfile
import time
import urllib.error
import urllib.request

import e131
import network
import wsc

sys.path.append(str(pathlib.Path(__file__).parents[1] / "interop"))
from servers import Process  # noqa: E402 (needs the path)

WAIT = 10.0  # upper bound for what should happen at once
QUIET = 0.5  # how long to look for what must not happen: 20 DMX frames
PROGRAM = os.path.join(os.environ["WSC_BUILD"], "src", "wsc-server")
RAMP = bytes(i % 256 for i in range(512))
ART_NET_PORT = 6454

Answer = collections.namedtuple("Answer", "status body")
Sent = collections.namedtuple("Sent", "time priority options levels cid")


class Levels:
    """The levels of a step, such as "level 50 in the channels 1 to 100"."""

    PATTERN = r"level \d+(?: in the channels \d+ to \d+)?|a ramp of levels"

    def __init__(self, text):
        self.text = text
        if text.startswith("a ramp"):
            self.first, self.values = 1, RAMP
            return
        level, *channels = map(int, re.findall(r"\d+", text))
        self.first, last = channels or (1, 512)
        self.values = bytes([level]) * (last - self.first + 1)

    def packet(self):
        if self.first != 1:
            raise AssertionError("a sACN packet starts with channel 1")
        return self.values

    def match(self, levels):
        start = self.first - 1
        return levels[start:start + len(self.values)] == self.values


class Output:
    """A universe as devices see it, such as "sACN universe 5 by multicast"
    or "Art-Net Port-Address 300 to 10.0.0.9:6454"."""

    PATTERN = (r"sACN universe \d+ (?:by multicast|to [\d.]+:\d+)|"
               r"Art-Net Port-Address \d+ (?:by broadcast|to [\d.]+:\d+)")

    def __init__(self, text):
        self.text = text
        self.sacn = text.startswith("sACN")
        self.universe = int(re.search(r" (\d+) ", text)[1])
        to = re.search(r" to ([\d.]+):(\d+)$", text)
        self.unicast = (to[1], int(to[2])) if to else None
        self.to = self.unicast or (
            (e131.group(self.universe), e131.PORT) if self.sacn else
            ("10.0.0.255", ART_NET_PORT))

    def read(self, datagram):
        """What the datagram sends to this universe, or None."""
        if (datagram.to, datagram.port) != self.to:
            return None
        data = datagram.payload
        if self.sacn:
            packet = e131.decode(data)
            if packet is None or packet.universe != self.universe:
                return None
            return Sent(datagram.time, packet.priority, packet.options,
                        packet.levels, packet.cid)
        if (data[:10] != b"Art-Net\0\x00\x50" or
                int.from_bytes(data[14:16], "little") != self.universe):
            return None
        return Sent(datagram.time, None, 0, data[18:], None)


class Server:
    """A wsc-server on a host of its own, with the default ports."""

    def __init__(self, name, host, settings):
        self.address = host.address
        self._state = tempfile.TemporaryDirectory()
        pathlib.Path(self._state.name, "config.json").write_text(
            json.dumps(settings))
        with host.inside():
            self.process = Process(
                f"server {name}", [PROGRAM, f"--state_dir={self._state.name}"],
                4515, host=host.address)

    def request(self, method, path, body=None):
        request = urllib.request.Request(
            f"http://{self.address}:4516/api/v1{path}", method=method,
            data=None if body is None else json.dumps(body).encode(),
            headers={"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(request, timeout=WAIT) as answer:
                return Answer(answer.status, json.load(answer))
        except urllib.error.HTTPError as error:
            return Answer(error.code, json.load(error))

    def get(self, path):
        answer = self.request("GET", path)
        if answer.status != 200:
            raise AssertionError(f"GET {path}: {answer}")
        return answer.body

    def stop(self):
        try:
            self.process.stop()
        finally:
            self._state.cleanup()


def nested(path, value):
    """{"a": {"b": value}} for "/a/b"."""
    for key in reversed(path.strip("/").split("/")):
        value = {key: value}
    return value


def merge(into, patch):
    for key, value in patch.items():
        if isinstance(value, dict) and isinstance(into.get(key), dict):
            merge(into[key], value)
        else:
            into[key] = value


class World:
    def __init__(self, hosts):
        self.hosts = hosts
        self.settings = {"A": {}}
        self.servers = {}
        self.capture = network.Capture()
        self.consoles = {}
        self.client = None
        self.next_hop = None
        self.answer = None   # of the last request to the API
        self.event = None    # when the last thing happened that others follow
        self._cleanups = [self.capture.close]

    def on_end(self, cleanup):
        self._cleanups.append(cleanup)

    def close(self):
        """Ends everything, also when a part of it fails."""
        errors = []
        for cleanup in reversed(self._cleanups):
            try:
                cleanup()
            except Exception as error:  # reported below
                errors.append(error)
        if errors:
            raise errors[0]

    # The servers start with the first step that needs them, so that the
    # steps before can choose their settings.

    def set(self, path, value, server="A"):
        if self.servers:
            raise AssertionError("the server runs already: use the API")
        merge(self.settings.setdefault(server, {}), nested(path, value))

    def start(self):
        if self.servers:
            return
        for name, settings in self.settings.items():
            self.servers[name] = Server(name, self.hosts[name], settings)
            self.on_end(self.servers[name].stop)

    @property
    def server(self):
        self.start()
        return self.servers["A"]

    def console(self, name):
        self.start()
        if name not in self.consoles:
            self.consoles[name] = e131.Console(name)
            self.on_end(self.consoles[name].close)
        return self.consoles[name]

    def wsc_client(self):
        if self.client is None:
            self.client = wsc.Client(self.server.address)
            self.on_end(self.client.close)
        return self.client

    # What the servers send.

    def sent(self, output):
        """All that the servers sent to `output` so far."""
        return [packet for datagram in self.capture.datagrams()
                if datagram.source != network.HERE and
                (packet := output.read(datagram)) is not None]

    def wait_for_levels(self, output, levels, seconds=WAIT):
        """Until the last packet has `levels`; returns the first that did."""
        def arrived():
            sent = self.sent(output)
            return bool(sent) and levels.match(sent[-1].levels)
        if not self.capture.wait_for(arrived, seconds):
            sent = self.sent(output)
            last = (f"it has {sent[-1].levels.hex(' ')}" if sent else
                    "nothing was sent to it")
            raise AssertionError(
                f"{output.text} does not get {levels.text}: {last}")
        first = None
        for packet in reversed(self.sent(output)):
            if not levels.match(packet.levels):
                break
            first = packet
        return first

    def check_levels_stay(self, output, levels, seconds=QUIET):
        begin = time.monotonic()
        time.sleep(seconds)
        sent = self.sent(output)
        assert sent, f"nothing was sent to {output.text}"
        before = [p for p in sent if p.time < begin][-1:]
        for packet in before + [p for p in sent if p.time >= begin]:
            assert levels.match(packet.levels), (
                f"{output.text} does not stay at {levels.text}: "
                f"{packet.levels.hex(' ')}")
