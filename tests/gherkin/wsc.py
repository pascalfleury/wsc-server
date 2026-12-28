"""WSC packets over WebSocket: a client, and a server that is a next hop.

Written from the WSC specification and RFC 6455, not from the server's code,
so that both can be wrong in different ways.
"""

import base64
import collections
import hashlib
import json
import os
import socket
import struct
import threading
import time

STREAM_CHANNELS, STATE_QUERY, STATE_ANSWER = 0x1000, 0xF000, 0xF001
TYPES = {0x1000: "STREAM_CHANNELS", 0x1003: "STREAM_TIMECODE",
         0x2000: "CONTROL_CUE", 0x2001: "CONTROL_PARAM", 0xE000: "TUNNEL_RAW",
         0xF000: "STATE_QUERY", 0xF001: "STATE_ANSWER", 0xF004: "STATE_ERROR"}
ERRORS = dict(enumerate((
    "PROTOCOL_VERSION INVALID_MESSAGE_TYPE MALFORMED_PACKET "
    "INCOMPATIBLE_PROTOCOL INCOMPATIBLE_IFACE MISSING_TRANSPORT "
    "MISSING_TRANSPORT_FLAG INVALID_TUNNEL NO_ROUTE VALIDATION_FAILED "
    "CONFIG_ERROR").split(), 1))
STATUSES = ("SUCCESS", "PARTIAL", "ERROR", "NOT_FOUND", "NOT_SUPPORTED",
            "BUSY")
TR, GW, ACK, MC = 0x8000, 0x4000, 0x2000, 0x1000
ART_NET, SACN = 0x02, 0x03
UDP, NO_ADDRESS, IPV4, PRIORITY = 0x01, 0x00, 0x01, 0x01

Packet = collections.namedtuple("Packet", "type flags id payload transport")


def encode(kind, flags, packet_id, payload, transport=b""):
    return (b"WSC!\x01\x01\x00" + struct.pack(
        "!HHIHH", kind, flags, packet_id, len(payload), len(transport)) +
            payload + transport)


def decode(data):
    if data[:4] != b"WSC!":
        raise AssertionError(f"not a WSC packet: {data[:19].hex()}")
    kind, flags, packet_id, size, _ = struct.unpack_from("!HHIHH", data, 7)
    return Packet(TYPES[kind], flags, packet_id, data[19:19 + size],
                  data[19 + size:])


def channels(protocol, universe, levels, priority=100, to=None, first=1):
    """Flags, payload and Transport Descriptor of levels from `first`; `to`
    is (address, port), else the packet asks for multicast."""
    address = (bytes([IPV4]) + socket.inet_aton(to[0]) +
               struct.pack("!H", to[1]) if to else bytes([NO_ADDRESS]))
    return (TR | GW | (0 if to else MC),
            struct.pack("!HHH", universe, first, len(levels)) + levels,
            bytes([protocol, UDP]) + address +
            bytes([1, PRIORITY, 1, priority]))


class WebSocket:
    """One end of a connection whose handshake is done."""

    def __init__(self, sock, masked):
        self._socket = sock
        self._file = sock.makefile("rb")
        self._masked = masked  # a client masks what it sends
        self._lock = threading.Lock()

    def send(self, data, opcode=2):
        size = len(data)
        mask = 0x80 if self._masked else 0
        head = bytes([0x80 | opcode])
        head += (bytes([mask | size]) if size < 126 else
                 bytes([mask | 126]) + struct.pack("!H", size))
        if self._masked:
            key = os.urandom(4)
            head += key
            data = bytes(b ^ key[i % 4] for i, b in enumerate(data))
        with self._lock:
            self._socket.sendall(head + data)

    def receive(self):
        """The next message; None when the connection is closed."""
        message = b""
        while True:
            head = self._file.read(2)
            if len(head) < 2:
                return None
            size = head[1] & 0x7F
            if size >= 126:
                wide = 2 if size == 126 else 8
                size = int.from_bytes(self._file.read(wide), "big")
            key = self._file.read(4) if head[1] & 0x80 else bytes(4)
            data = bytes(
                b ^ key[i % 4] for i, b in enumerate(self._file.read(size)))
            opcode = head[0] & 0x0F
            if opcode == 8:
                return None
            if opcode == 9:
                self.send(data, 10)
            elif opcode < 3:
                message += data
                if head[0] & 0x80:
                    return message

    def close(self):
        try:
            self._socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass  # the other end was first
        self._file.close()
        self._socket.close()


def _request(file):
    lines = iter(lambda: file.readline().strip().decode(), "")
    first = next(lines)
    return first, {k.strip().lower(): v.strip()
                   for k, v in (line.split(":", 1) for line in lines)}


class Client:
    """A WSC session with a server, kept alive once it has sent a packet."""

    def __init__(self, address, port=4515, path="/ws", wait=10,
                 source=None):
        sock = socket.create_connection((address, port), wait,
                                        source and (source, 0))
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        sock.sendall((f"GET {path} HTTP/1.1\r\nHost: {address}:{port}\r\n"
                      "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: "
                      f"{base64.b64encode(os.urandom(16)).decode()}\r\n\r\n"
                      ).encode())
        self._socket = WebSocket(sock, masked=True)
        status, _ = _request(self._socket._file)
        if " 101 " not in status:
            raise AssertionError(f"no WebSocket: {status}")
        sock.settimeout(None)
        self._wait = wait
        self.last_id = 0
        self.packets = []     # what came, in order
        self.closed = False   # by the server
        self.changed = threading.Condition()
        self.keep_alive = True
        self.reads = threading.Event()  # cleared: it takes nothing
        self.reads.set()
        self._stopped = threading.Event()
        self._keepalives = set()  # their ids
        self._mark = 0        # how many packets came before the last step
        threading.Thread(target=self._receive, daemon=True).start()
        threading.Thread(target=self._keep_alive, daemon=True).start()

    def _receive(self):
        try:
            while (message := self._socket.receive()) is not None:
                self.reads.wait()
                with self.changed:
                    self.packets.append(decode(message))
                    self.changed.notify_all()
        except (OSError, ValueError):
            pass  # closed by us
        with self.changed:
            self.closed = True
            self.changed.notify_all()

    def _keep_alive(self):
        while not self._stopped.wait(1):
            if self.last_id and self.keep_alive and not self.closed:
                try:
                    packet_id = self.next_id()
                    self._keepalives.add(packet_id)
                    self.send_raw(encode(STATE_QUERY, 0, packet_id,
                                         b"\0\0\0"))
                except OSError:
                    return

    def next_id(self):
        with self.changed:
            self.last_id += 1
            return self.last_id

    def mark(self):
        with self.changed:
            self._mark = len(self.packets)

    def fresh(self):
        """What came since the mark, without the replies to keepalives and
        the feedback."""
        return [p for p in self.packets[self._mark:]
                if p.type != "STATE_ANSWER" or
                int.from_bytes(p.payload[:4], "big") not in
                self._keepalives | {0}]

    def next_fresh(self, wait=None):
        """The first of them; takes it."""
        with self.changed:
            self.changed.wait_for(lambda: self.fresh() or self.closed,
                                  self._wait if wait is None else wait)
            if not (fresh := self.fresh()):
                return None
            self._mark = next(i for i, p in enumerate(self.packets)
                              if p is fresh[0]) + 1
            return fresh[0]

    def feedback(self):
        """The JSON of all feedback so far."""
        return [json.loads(answer_of(p)[2]) for p in self.packets
                if p.type == "STATE_ANSWER" and p.payload[:4] == bytes(4)]

    def send_raw(self, data, opcode=2):
        self._socket.send(data, opcode)

    def send(self, kind, flags, payload, transport=b""):
        """Sends a packet; returns its id."""
        packet_id = self.next_id()
        self.send_raw(encode(kind, flags, packet_id, payload, transport))
        return packet_id

    def reply(self, packet_id, wait=None):
        """The reply to the packet, or None. The id of a STATE_ERROR is that
        of the packet."""
        def find():
            return next((p for p in self.packets if
                         p.type == "STATE_ERROR" and p.id == packet_id or
                         p.type == "STATE_ANSWER" and
                         p.payload[:4] == struct.pack("!I", packet_id)), None)
        with self.changed:
            self.changed.wait_for(lambda: find() or self.closed,
                                  self._wait if wait is None else wait)
            return find()

    def ask(self, kind, flags, payload, transport=b""):
        """Sends a packet with ACK = 1; its reply, which must come."""
        reply = self.reply(self.send(kind, flags | ACK, payload, transport))
        if reply is None:
            raise AssertionError("no reply" + (
                ", the server closed the connection" if self.closed else ""))
        return reply

    def close(self):
        self._stopped.set()
        self.reads.set()
        self._socket.close()


def error_of(reply):
    """Code and message of a STATE_ERROR."""
    if reply is None or reply.type != "STATE_ERROR":
        raise AssertionError(f"not a STATE_ERROR: {reply}")
    code, size = struct.unpack_from("!HH", reply.payload)
    return ERRORS[code], reply.payload[4:4 + size].decode()


def answer_of(reply):
    """Status name, format and data of a STATE_ANSWER."""
    if reply is None or reply.type != "STATE_ANSWER":
        detail = f": {error_of(reply)}" if reply else ""
        raise AssertionError(f"not a STATE_ANSWER: {reply}{detail}")
    _, status, kind, size = struct.unpack_from("!IBBH", reply.payload)
    return STATUSES[status], kind, reply.payload[8:8 + size]


class NextHop:
    """A WSC server that keeps what it gets. It answers keepalives, and other
    packets with `reply`."""

    def __init__(self, address, port=4515):
        self.changed = threading.Condition()
        self.packets = []      # without the keepalives
        self.attempts = []     # when somebody connected
        self.paths = []        # of the requests
        self.keepalives = []   # when they came
        self.closed = 0        # connections that ended
        self.reply = None      # (type, payload after the query id)
        self.feedback = None   # JSON to send before each reply
        self.shakes_hands = True
        self.refuses = False
        self.is_silent = False
        self.reads = threading.Event()  # cleared: it takes nothing
        self.reads.set()
        self._sockets = []
        self._listener = socket.create_server((address, port))
        self.port = self._listener.getsockname()[1]
        self.url = f"ws://{address}:{self.port}"
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            try:
                sock, _ = self._listener.accept()
            except OSError:
                return  # closed
            with self.changed:
                self.attempts.append(time.monotonic())
                self.changed.notify_all()
            if self.refuses:
                sock.close()
                continue
            threading.Thread(target=self._serve, args=(sock,),
                             daemon=True).start()

    def _serve(self, sock):
        ws = WebSocket(sock, masked=False)
        self._sockets.append(ws)
        if not self.shakes_hands:
            return
        try:
            self._talk(sock, ws)
        except (OSError, ValueError):
            pass  # closed at the end of the scenario
        with self.changed:
            self.closed += 1
            self.changed.notify_all()

    def _talk(self, sock, ws):
        request, fields = _request(ws._file)
        accept = hashlib.sha1((fields["sec-websocket-key"] +
                               "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode())
        sock.sendall(("HTTP/1.1 101 Switching Protocols\r\n"
                      "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Accept: "
                      f"{base64.b64encode(accept.digest()).decode()}\r\n\r\n"
                      ).encode())
        self.paths.append(request.split(" ")[1])
        while (message := ws.receive()) is not None:
            packet = decode(message)
            keepalive = (packet.type == "STATE_QUERY" and
                         packet.payload[:1] == b"\0")
            with self.changed:
                if keepalive:
                    self.keepalives.append(time.monotonic())
                else:
                    self.packets.append(packet)
                self.changed.notify_all()
            reply = ((STATE_ANSWER, b"\0\0\0\0") if keepalive else self.reply)
            if reply and not self.is_silent:
                kind, payload = reply
                if kind == STATE_ANSWER:
                    payload = struct.pack("!I", packet.id) + payload
                if self.feedback:
                    ws.send(encode(STATE_ANSWER, 0, 1, struct.pack(
                        "!IBBH", 0, 0, 1, len(self.feedback)) + self.feedback))
                ws.send(encode(kind, 0, packet.id, payload))
            self.reads.wait()

    def send(self, data):
        """To all who are connected."""
        for ws in self._sockets:
            ws.send(data)

    def disconnect(self):
        for ws in self._sockets:
            ws.close()
        self._sockets.clear()

    def close(self):
        self._listener.shutdown(socket.SHUT_RDWR)
        self._listener.close()
        self.reads.set()
        self.disconnect()
