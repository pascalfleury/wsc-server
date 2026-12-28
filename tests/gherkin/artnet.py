"""An Art-Net 4 node, its RDM devices and a controller, written from the
specifications of Art-Net 4 and RDM (ANSI E1.20)."""

import collections
import socket
import struct
import threading
import time

import network

PORT = 6454
POLL, POLL_REPLY, DMX = 0x2000, 0x2100, 0x5000
SYNC, TOD_REQUEST, TOD_DATA = 0x5200, 0x8000, 0x8100
RDM, TIMECODE = 0x8300, 0x9700
VERSION = b"\0\x0e"

Timecode = collections.namedtuple("Timecode", "time type")
Request = collections.namedtuple("Request", "time set pid sub data")
QUEUED_MESSAGE, STATUS_MESSAGES = 0x0020, 0x0030
Reply = collections.namedtuple(
    "Reply", "ip ports oem esta style short_name long_name report")


def encode(opcode, body):
    return b"Art-Net\0" + struct.pack("<H", opcode) + body


def opcode(data):
    if data[:8] != b"Art-Net\0" or len(data) < 10:
        return None
    return int.from_bytes(data[8:10], "little")


def timecode(data):
    """The time as "hh:mm:ss:ff" and the type; None for any other packet."""
    if opcode(data) != TIMECODE:
        return None
    assert len(data) == 19 and data[10:14] == b"\0\x0e\0\0", data.hex(" ")
    frames, seconds, minutes, hours, kind = data[14:]
    return Timecode(f"{hours:02}:{minutes:02}:{seconds:02}:{frames:02}", kind)


def poll_reply(data):
    """An ArtPollReply; None for any other packet."""
    if opcode(data) != POLL_REPLY:
        return None

    def text(at, size):
        return data[at:at + size].split(b"\0")[0].decode()
    return Reply(socket.inet_ntoa(data[10:14]),
                 int.from_bytes(data[172:174], "big"),
                 int.from_bytes(data[20:22], "big"),
                 int.from_bytes(data[24:26], "little"), data[200],
                 text(26, 18), text(44, 64), text(108, 64))


def uid(text):
    return bytes.fromhex(text.replace(":", ""))


class Device:
    """An RDM device. It answers from `parameters`, unless `script` has
    something else for the next requests, those for its queue left out."""

    ACK, ACK_TIMER, NACK, OVERFLOW = range(4)

    def __init__(self, text):
        self.uid = uid(text)
        self.parameters = {}
        self.script = []        # (response type, data)
        self.puts_off = None    # the data of ACK_TIMER, for every request
        self.is_silent = False
        self.delay = 0          # of each answer
        self.requests = []      # without those for the queue
        self.queue = []         # (set, parameter, data)
        self.has_queue = True
        self.queue_requests = []  # when

    def answer(self, message):
        """The answer to an RDM message without its start code, or None."""
        assert (sum(message[:-2]) + 0xCC) & 0xFFFF == int.from_bytes(
            message[-2:], "big") and message[1] == len(message) - 1, message
        destination, source, number = message[2:8], message[8:14], message[14]
        sub = int.from_bytes(message[17:19], "big")
        command, pid, size = struct.unpack("!BHB", message[19:23])
        data = message[23:23 + size]
        now = time.monotonic()
        if pid == QUEUED_MESSAGE:
            self.queue_requests.append(now)
        else:
            self.requests.append(Request(now, command == 0x30, pid, sub, data))
        if self.is_silent:
            return None
        kind, reply = self.ACK, b""
        if self.puts_off:
            kind, reply = self.ACK_TIMER, self.puts_off
        elif pid == QUEUED_MESSAGE:
            if not self.has_queue:
                kind, reply = self.NACK, b"\0\0"
            elif self.queue:
                was_set, pid, reply = self.queue.pop(0)
                command = 0x30 if was_set else 0x20
            else:
                pid = STATUS_MESSAGES
        elif self.script:
            kind, reply = self.script.pop(0)
        elif command == 0x30:
            self.parameters[pid] = data
        else:
            reply = self.parameters.get(pid, b"")
        answer = (bytes([0x01, 24 + len(reply)]) + source + destination +
                  bytes([number, kind, len(self.queue)]) +
                  struct.pack("!HBHB", sub, command + 1, pid, len(reply)) +
                  reply)
        return answer + struct.pack("!H", (sum(answer) + 0xCC) & 0xFFFF)


class Node:
    """Listens at 10.0.0.9:6454 and answers polls until it falls silent."""

    def __init__(self, port_addresses=(), devices=None, bind_index=1,
                 name="Gherkin node"):
        self.port_addresses = list(port_addresses)
        self.devices = devices  # of each Port-Address; None: no RDM
        self.answers = True
        self.sends_tables = True
        self.others = 0  # so many nodes more share its address
        self.long_name = name
        self.bind_index = bind_index
        self.polls = []          # when
        self.poll_replies = []   # what others told about themselves
        self.busy = []           # (begin, end) of each RDM request
        self.table_requests = []  # (time, Port-Address)
        self._socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._socket.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        self._socket.bind(("", PORT))
        self._socket.settimeout(0.1)
        self._stopped = False
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def _run(self):
        while not self._stopped:
            try:
                data, sender = self._socket.recvfrom(2048)
            except TimeoutError:
                continue
            code = opcode(data)
            # Not its own packets, nor those of the second network.
            if (sender[0] == network.HERE or
                    not sender[0].startswith("10.0.")):
                continue
            if code == POLL:
                self.polls.append(time.monotonic())
                if self.answers:
                    self.reply(sender[0])
            elif code == POLL_REPLY:
                self.poll_replies.append((time.monotonic(), poll_reply(data)))
            elif code == TOD_REQUEST:
                port_address = data[21] << 8 | data[24]
                self.table_requests.append((time.monotonic(), port_address))
                if self.sends_tables:
                    self.send_table(sender[0], port_address)
            elif code == RDM:
                self._rdm(sender[0], data)

    def _send(self, to, code, body):
        try:
            self._socket.sendto(encode(code, body), (to, PORT))
        except OSError:
            if not self._stopped:
                raise

    def send_raw(self, to, data):
        self._socket.sendto(data, (to, PORT))

    def reply(self, to):
        for i in range(self.others + 1):
            self._reply(to, self.bind_index + i)

    def _reply(self, to, bind_index):
        address = socket.inet_aton(network.HERE)
        first = self.port_addresses[0] if self.port_addresses else 0
        count = len(self.port_addresses)
        outputs = bytes(p & 0x0F for p in self.port_addresses)
        body = (address + struct.pack("<H", PORT) + b"\x01\x02" +
                bytes([first >> 8, first >> 4 & 0x0F]) + b"\x12\x34" + b"\0" +
                bytes([0xE2 if self.devices is not None else 0xE0]) +
                b"\x74\x65" + b"node".ljust(18, b"\0") +
                self.long_name.encode().ljust(64, b"\0") +
                b"#0001".ljust(64, b"\0") + struct.pack("!H", count) +
                (b"\x80" * count).ljust(4, b"\0") + bytes(4) +
                (b"\x80" * count).ljust(4, b"\0") + bytes(4) +
                outputs.ljust(4, b"\0") + bytes(6) + b"\0" +
                b"\x02\0\0\0\0\x01" + address + bytes([bind_index]) + b"\x0e")
        self._send(to, POLL_REPLY, body.ljust(229, b"\0"))

    def poll(self, to, flags=0):
        self._send(to, POLL, VERSION + bytes([flags, 0]) +
                   (b"\0\x20\0\x10" if flags & 0x20 else b""))

    def send_table(self, to, port_address):
        uids = [d.uid for d in (self.devices or {}).get(port_address, [])]
        self._send(to, TOD_DATA, VERSION + b"\x01\x01" + bytes(6) +
                   bytes([self.bind_index, port_address >> 8, 0,
                          port_address & 0xFF]) +
                   struct.pack("!HBB", len(uids), 0, len(uids)) +
                   b"".join(uids))

    def _rdm(self, to, data):
        port_address = data[21] << 8 | data[23]
        message = data[24:]
        for device in (self.devices or {}).get(port_address, []):
            if device.uid == message[2:8]:
                begin = time.monotonic()
                if answer := device.answer(message):
                    packet = VERSION + b"\x01" + bytes(8) + bytes(
                        [port_address >> 8, 0, port_address & 0xFF]) + answer
                    self.busy.append((begin, begin + device.delay))
                    if device.delay:
                        threading.Timer(device.delay, self._send,
                                        (to, RDM, packet)).start()
                    else:
                        self._send(to, RDM, packet)

    def close(self):
        self._stopped = True
        self._thread.join()
        self._socket.close()
