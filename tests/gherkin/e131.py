"""sACN: packets of ANSI E1.31, and consoles that send them."""

import collections
import socket
import struct
import threading
import time
import uuid

import network

PORT = 5568
PREVIEW, TERMINATED, FORCE_SYNC = 0x80, 0x40, 0x20
_ACN = b"\0\x10\0\0ASC-E1.17\0\0\0"

Data = collections.namedtuple(
    "Data", "cid priority sync options universe levels")


def group(universe):
    return f"239.255.{universe >> 8}.{universe & 0xFF}"


def _length(size):
    return struct.pack("!H", 0x7000 | size)


def encode(cid, universe, levels, priority=100, sync=0, sequence=0, options=0,
           start_code=0):
    slots = bytes([start_code]) + levels
    dmp = (_length(10 + len(slots)) + b"\x02\xa1\0\0\0\x01" +
           struct.pack("!H", len(slots)) + slots)
    framing = (struct.pack("!I64sBHBBH", 2, b"Gherkin console", priority, sync,
                           sequence & 0xFF, options, universe) + dmp)
    root = struct.pack("!I", 4) + cid.bytes + _length(
        2 + len(framing)) + framing
    return _ACN + _length(2 + len(root)) + root


def encode_sync(cid, address, sequence=0):
    framing = struct.pack("!IBHH", 1, sequence & 0xFF, address, 0)
    root = struct.pack("!I", 8) + cid.bytes + _length(
        2 + len(framing)) + framing
    return _ACN + _length(2 + len(root)) + root


def encode_discovery(cid, universes, page=0, last=0, name=b"Gherkin console"):
    """A page of the list of the universes that a source sends."""
    listed = struct.pack("!IBB", 1, page, last) + struct.pack(
        f"!{len(universes)}H", *universes)
    framing = (struct.pack("!I64sI", 2, name, 0) +
               _length(2 + len(listed)) + listed)
    root = struct.pack("!I", 8) + cid.bytes + _length(
        2 + len(framing)) + framing
    return _ACN + _length(2 + len(root)) + root


def decode(packet):
    """A data packet, or None for all others."""
    if packet[:16] != _ACN or packet[18:22] != b"\0\0\0\x04":
        return None
    priority, sync, _, options, universe = struct.unpack_from("!BHBBH", packet,
                                                             108)
    return Data(uuid.UUID(bytes=packet[22:38]), priority, sync, options,
                universe, packet[126:])


class Console:
    """A sACN source. Like a real one it repeats its levels until it stops."""

    REPEAT = 0.5

    def __init__(self, name):
        self.cid = uuid.uuid5(uuid.NAMESPACE_DNS, name)
        self._socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._socket.bind((network.HERE, 0))
        self._socket.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_LOOP, 0)
        self.port = self._socket.getsockname()[1]
        self._lock = threading.Lock()
        self._streams = {}  # universe: the arguments of its packets
        self._sequences = collections.defaultdict(int)
        self.last_sent = None
        self._stopped = threading.Event()
        self._thread = threading.Thread(target=self._repeat, daemon=True)
        self._thread.start()

    def _repeat(self):
        while not self._stopped.wait(self.REPEAT):
            with self._lock:
                for universe in self._streams:
                    self._next(universe)

    def _next(self, universe):
        self._sequences[universe] += 1
        stream = self._streams[universe]
        packet = encode(self.cid, universe, sequence=self._sequences[universe],
                        **stream["packet"])
        self._send(packet, universe, stream["to"], stream["via"])

    def _send(self, packet, universe, to=None, via=network.HERE):
        self._socket.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF,
                                socket.inet_aton(via))
        self._socket.sendto(packet, (to or group(universe), PORT))
        self.last_sent = time.monotonic()

    def send(self, universe, levels, to=None, via=network.HERE, **packet):
        """Sends these levels from now on."""
        with self._lock:
            self._streams[universe] = {
                "to": to, "via": via, "packet": {"levels": levels, **packet}}
            self._next(universe)

    def send_once(self, universe, levels, behind=None, damage=False,
                  cid=None, keep=False, **packet):
        """One packet beside the stream. `behind`: how far its sequence is
        behind the last one; `keep`: the stream goes on from there."""
        with self._lock:
            sequence = self._sequences[universe] + (
                1 if behind is None else -behind)
            data = encode(cid or self.cid, universe, levels, sequence=sequence,
                          **packet)
            self._send(data[:-1] if damage else data, universe)
            if keep:
                self._sequences[universe] = sequence

    def send_sync(self, address):
        self._send(encode_sync(self.cid, address), address)

    def announce(self, universes, **page):
        """A universe discovery packet, once."""
        self._send(encode_discovery(self.cid, universes, **page), 64214)

    def fall_silent(self):
        with self._lock:
            self._streams.clear()

    def terminate(self, levels):
        """Ends its streams; the last packets have `levels`."""
        with self._lock:
            for universe in self._streams:
                self._streams[universe]["packet"].update(
                    levels=levels, options=TERMINATED)
                self._next(universe)
            self._streams.clear()

    def close(self):
        self._stopped.set()
        self._thread.join()
        self._socket.close()
