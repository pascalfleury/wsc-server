"""WSC packets over WebSocket: a client, and a server that is a next hop.

Written from the WSC specification and RFC 6455, not from the server's code,
so that both can be wrong in different ways.
"""

import base64
import collections
import hashlib
import os
import socket
import struct
import threading

STREAM_CHANNELS, STATE_QUERY, STATE_ANSWER = 0x1000, 0xF000, 0xF001
TYPES = {0x1000: "STREAM_CHANNELS", 0x1003: "STREAM_TIMECODE",
         0x2000: "CONTROL_CUE", 0x2001: "CONTROL_PARAM", 0xE000: "TUNNEL_RAW",
         0xF000: "STATE_QUERY", 0xF001: "STATE_ANSWER", 0xF004: "STATE_ERROR"}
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


def channels(protocol, universe, levels, priority=100, to=None):
    """Flags, payload and Transport Descriptor of levels from channel 1; `to`
    is (address, port), else the packet asks for multicast."""
    address = (bytes([IPV4]) + socket.inet_aton(to[0]) +
               struct.pack("!H", to[1]) if to else bytes([NO_ADDRESS]))
    return (TR | GW | (0 if to else MC),
            struct.pack("!HHH", universe, 1, len(levels)) + levels,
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
    """A WSC session with a server."""

    def __init__(self, address, port=4515, wait=10):
        sock = socket.create_connection((address, port), wait)
        sock.sendall((f"GET /ws HTTP/1.1\r\nHost: {address}:{port}\r\n"
                      "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: "
                      f"{base64.b64encode(os.urandom(16)).decode()}\r\n\r\n"
                      ).encode())
        self._socket = WebSocket(sock, masked=True)
        status, _ = _request(self._socket._file)
        if " 101 " not in status:
            raise AssertionError(f"no WebSocket: {status}")
        self._last_id = 0

    def send(self, kind, flags, payload, transport=b""):
        """Sends a packet with ACK = 1 and returns the reply."""
        self._last_id += 1
        self._socket.send(encode(kind, flags | ACK, self._last_id, payload,
                                 transport))
        while (message := self._socket.receive()) is not None:
            reply = decode(message)
            if reply.type in ("STATE_ANSWER", "STATE_ERROR"):
                return reply
        raise AssertionError("the server closed the connection")

    def send_channels(self, *args, **kwargs):
        flags, payload, transport = channels(*args, **kwargs)
        reply = self.send(STREAM_CHANNELS, flags, payload, transport)
        if reply.type != "STATE_ANSWER" or reply.payload[4] != 0:
            raise AssertionError(f"not accepted: {reply}")

    def close(self):
        self._socket.close()


class NextHop:
    """A WSC server that keeps what it gets, except the keepalives."""

    def __init__(self, address, port=4515):
        self.url = f"ws://{address}:{port}"
        self.changed = threading.Condition()
        self.packets = []
        self._sockets = []
        self._listener = socket.create_server((address, port))
        threading.Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            try:
                sock, _ = self._listener.accept()
            except OSError:
                return  # closed
            threading.Thread(target=self._serve, args=(sock,),
                             daemon=True).start()

    def _serve(self, sock):
        ws = WebSocket(sock, masked=False)
        self._sockets.append(ws)
        _, fields = _request(ws._file)
        accept = hashlib.sha1((fields["sec-websocket-key"] +
                               "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode())
        sock.sendall(("HTTP/1.1 101 Switching Protocols\r\n"
                      "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Accept: "
                      f"{base64.b64encode(accept.digest()).decode()}\r\n\r\n"
                      ).encode())
        try:
            while (message := ws.receive()) is not None:
                packet = decode(message)
                if packet.type == "STATE_QUERY":
                    ws.send(encode(STATE_ANSWER, 0, packet.id,
                                   struct.pack("!IBBH", packet.id, 0, 0, 0)))
                    continue
                with self.changed:
                    self.packets.append(packet)
                    self.changed.notify_all()
        except (OSError, ValueError):
            pass  # closed at the end of the scenario

    def close(self):
        self._listener.shutdown(socket.SHUT_RDWR)
        self._listener.close()
        for ws in self._sockets:
            ws.close()
