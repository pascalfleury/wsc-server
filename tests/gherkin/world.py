"""What the steps of one scenario share: the servers, and all around them."""

import collections
import http.client
import json
import os
import pathlib
import re
import signal
import subprocess
import sys
import tempfile
import time

import e131
import mdns
import network
import wsc
from levels import Levels  # noqa: F401 (for the steps)

sys.path.append(str(pathlib.Path(__file__).parents[1] / "interop"))
from servers import Process  # noqa: E402 (needs the path)

WAIT = 10.0  # upper bound for what should happen at once
QUIET = 0.5  # how long to look for what must not happen: 20 DMX frames
PROGRAM = os.path.join(os.environ["WSC_BUILD"], "src", "wsc-server")
ART_NET_PORT = 6454
HOSTS = {"A": 1, "B": 2, "C": 3}  # 10.0.0.1 and so on

Answer = collections.namedtuple("Answer", "status body headers")
Sent = collections.namedtuple("Sent", "time priority options levels cid data")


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

    def read(self, datagram, net=0):
        """What the datagram sends to this universe, or None."""
        to = self.to
        if to[0] == "10.0.0.255":
            to = (f"10.{net}.0.255", to[1])
        if (datagram.to, datagram.port) != to:
            return None
        data = datagram.payload
        if self.sacn:
            packet = e131.decode(data)
            if packet is None or packet.universe != self.universe:
                return None
            return Sent(datagram.time, packet.priority, packet.options,
                        packet.levels, packet.cid, data)
        if (data[:10] != b"Art-Net\0\x00\x50" or
                int.from_bytes(data[14:16], "little") != self.universe):
            return None
        return Sent(datagram.time, None, 0, data[18:], None, data)


class Server:
    """A wsc-server on a host of its own, with the default ports. Its state
    directory stays when the program is started again."""

    def __init__(self, name):
        self.name = name
        self.host = network.Host(HOSTS[name])
        self.address = self.host.address
        self.settings = {}  # the stored settings of the first start
        self.flags = []
        self.environment = {}
        self.has_state_flag = True
        self._directory = tempfile.TemporaryDirectory()
        self.state = pathlib.Path(self._directory.name)
        self.process = None
        self.old_logs = ""
        self.mdns = None    # the mDNS service of its computer

    def start(self, wait=True):
        config = self.state / "config.json"
        if self.settings and not config.exists():
            config.write_text(json.dumps(self.settings))
        with self.host.inside():
            self.process = Process(
                f"server {self.name}", self.command(),
                4516 if wait else None,  # the API, which it opens last
                host=self.address)

    def command(self):
        # Mounts of its own, so that a step can take its disk away.
        command = ["env", *(f"{k}={v}" for k, v in self.environment.items()),
                   PROGRAM, *self.flags]
        if self.has_state_flag:
            command.append(f"--state_dir={self.state}")
        return (self.mdns.command(*command) if self.mdns else
                ["unshare", "--mount", *command])

    def fail_to_start(self):
        """Runs the program, which has to end with an error; its output."""
        with self.host.inside():
            done = subprocess.run(
                self.command(), stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT, text=True, timeout=60)
        assert done.returncode not in (0, -signal.SIGABRT, -signal.SIGSEGV), (
            f"exit status {done.returncode}\n{done.stdout}")
        return done.stdout

    def log(self):
        return self.old_logs + (self.process.output() if self.process else "")

    def request(self, method, path, body=None, headers=(), raw=None):
        """A request to the API; `path` begins after /api/v1."""
        connection = http.client.HTTPConnection(self.address, 4516, WAIT)
        data = raw if body is None else json.dumps(body).encode()
        try:
            connection.request(method, f"/api/v1{path}", data, dict(headers))
            answer = connection.getresponse()
            text = answer.read()
        finally:
            connection.close()
        return Answer(answer.status, json.loads(text) if text else None,
                      {k.lower(): v for k, v in answer.getheaders()})

    def get(self, path):
        answer = self.request("GET", path)
        if answer.status != 200:
            raise AssertionError(f"GET {path}: {answer}")
        return answer.body

    def value(self, path):
        """Of "/info/...", "/state/..." or else of a setting."""
        tree = path.split("/")[1]
        return self.get(path if tree in ("info", "state") else f"/cfg{path}")

    def stop(self):
        process, self.process = self.process, None
        if process:
            self.old_logs += process.output()
            process.stop()

    def close(self):
        try:
            self.stop()
        finally:
            if self.mdns:
                self.mdns.close()
            self.host.close()
            self._directory.cleanup()


def nested(path, value):
    """{"a": {"b": value}} for "/a/b"."""
    for key in reversed(path.split("/")[1:]):
        value = {key.replace("~1", "/").replace("~0", "~"): value}
    return value


def merge(into, patch):
    for key, value in patch.items():
        if isinstance(value, dict) and isinstance(into.get(key), dict):
            merge(into[key], value)
        else:
            into[key] = value


def eventually(condition, what, seconds=WAIT):
    """Waits until condition() is true; returns its value."""
    deadline = time.monotonic() + seconds
    while not (value := condition()):
        if time.monotonic() > deadline:
            raise AssertionError(what() if callable(what) else what)
        time.sleep(0.02)
    return value


class World:
    def __init__(self):
        self._cleanups = []
        self.servers = {}
        self.running = False
        self.capture = network.Capture()
        self.on_end(self.capture.close)
        self.consoles = {}   # sACN sources
        self.clients = {}    # WSC clients
        self.streams = {}    # clients of the change stream
        self.next_hop = None
        self.peers = []      # simulated ones
        self.node = None     # an Art-Net node or controller
        self.answer = None   # of the last request to the API
        self.event = None    # when the last thing happened that others follow
        self.changed_at = None  # the last /state/last_updated that was seen
        self.mdns = None     # of the computer that all others run on
        self.noted = {}      # what one step keeps for a later one
        self.configure("A")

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

    def configure(self, name="A"):
        """The server of this name, before it runs."""
        if name not in self.servers:
            self.servers[name] = Server(name)
            self.on_end(self.servers[name].close)
        if self.running:
            raise AssertionError("the server runs already: use the API")
        return self.servers[name]

    def set(self, path, value, server="A"):
        merge(self.configure(server).settings, nested(path, value))

    def start(self, wait=True):
        if not self.running:
            self.running = True
            for server in reversed(self.servers.values()):
                server.start(wait)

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

    def client(self, name="A", path="/ws", server="A", source=None):
        """`source` is the address it connects from, such as 10.1.0.9."""
        if name not in self.clients:
            self.start()
            address = self.servers[server].address
            if source:  # over the network of this address
                address = ".".join(source.split(".")[:3] +
                                   address.split(".")[3:])
            self.clients[name] = wsc.Client(address, path=path, source=source)
            self.on_end(self.clients[name].close)
        return self.clients[name]

    def start_mdns(self):
        """An mDNS service for each server, and one for the others."""
        for name, server in self.servers.items():
            if server.mdns is None:
                server.mdns = mdns.Avahi(f"host-{name.lower()}",
                                         ["net0", "net1"], server.host.inside)
        if self.mdns is None:
            self.mdns = mdns.Avahi("here", ["show0", "show1"])
            self.on_end(self.mdns.close)

    # What the servers send.

    def sent(self, output, net=0, source=None):
        """All that the servers sent to `output` so far."""
        return [packet for datagram in self.capture.datagrams()
                if datagram.net == net and
                datagram.source not in network.NETWORKS.values() and
                source in (None, datagram.source) and
                (packet := output.read(datagram, net)) is not None]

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
        time.sleep(0.1)  # what was sent just before arrives
        begin = time.monotonic()
        time.sleep(seconds)
        sent = self.sent(output)
        assert sent, f"nothing was sent to {output.text}"
        before = [p for p in sent if p.time < begin][-1:]
        for packet in before + [p for p in sent if p.time >= begin]:
            assert levels.match(packet.levels), (
                f"{output.text} does not stay at {levels.text}: "
                f"{packet.levels.hex(' ')}")
