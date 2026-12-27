"""The private networks of a run, and what goes over them.

    this process                    a host of each server
    show0 10.0.0.9  ---- bridge --- net0 10.0.0.1 (A), 10.0.0.2 (B)
    show1 10.1.0.9  ---- bridge --- net1 10.1.0.1 (A), 10.1.0.2 (B)

The consoles and the devices are here, at .9.
"""

import collections
import contextlib
import os
import socket
import struct
import subprocess
import threading
import time

HERE = "10.0.0.9"
NETWORKS = {"10.0.0.0/24": HERE, "10.1.0.0/24": "10.1.0.9"}

Datagram = collections.namedtuple(
    "Datagram", "time source source_port to port payload")


def ip(command):
    subprocess.run(["ip", *command.split()], check=True)


class Host:
    """A computer of its own on both networks, for one server."""

    def __init__(self, number):
        self.address = f"10.0.0.{number}"
        home = os.open("/proc/thread-self/ns/net", os.O_RDONLY)
        os.unshare(os.CLONE_NEWNET)
        self._namespace = os.open("/proc/thread-self/ns/net", os.O_RDONLY)
        os.setns(home, os.CLONE_NEWNET)
        os.close(home)
        path = f"/proc/{os.getpid()}/fd/{self._namespace}"
        for net in (0, 1):
            ip(f"link add host{number}net{net} type veth"
               f" peer name net{net} netns {path}")
            ip(f"link set host{number}net{net} master show{net} up")
        with self.inside():
            ip("link set lo up")
            for net in (0, 1):
                ip(f"address add 10.{net}.0.{number}/24 brd + dev net{net}")
                ip(f"link set net{net} up")

    @contextlib.contextmanager
    def inside(self):
        """Sockets and processes that start in here belong to this host."""
        home = os.open("/proc/thread-self/ns/net", os.O_RDONLY)
        os.setns(self._namespace, os.CLONE_NEWNET)
        try:
            yield
        finally:
            os.setns(home, os.CLONE_NEWNET)
            os.close(home)


def create():
    """Makes both networks; returns the hosts by the server's letter."""
    names = [name for _, name in socket.if_nameindex()]
    if names != ["lo"]:
        raise RuntimeError(f"not a private network, it has {names}: use run.sh")
    ip("link set lo up")
    for net in (0, 1):
        ip(f"link add show{net} type bridge mcast_snooping 0")
        ip(f"address add 10.{net}.0.9/24 brd + dev show{net}")
        ip(f"link set show{net} up")
    return {"A": Host(1), "B": Host(2)}


class Capture:
    """Every IPv4 UDP datagram of the first network, not only those to us."""

    def __init__(self):
        self._socket = socket.socket(
            socket.AF_PACKET, socket.SOCK_DGRAM, socket.htons(0x0800))
        self._socket.bind(("show0", 0x0800))
        self._socket.settimeout(0.1)
        self._changed = threading.Condition()
        self._datagrams = []
        self._closed = False
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def _run(self):
        while not self._closed:
            try:
                packet = self._socket.recv(65535)
            except TimeoutError:
                continue
            header = (packet[0] & 0x0F) * 4
            if packet[9] != socket.IPPROTO_UDP:
                continue
            source_port, port, size = struct.unpack_from("!HHH", packet, header)
            with self._changed:
                self._datagrams.append(Datagram(
                    time.monotonic(), socket.inet_ntoa(packet[12:16]),
                    source_port, socket.inet_ntoa(packet[16:20]), port,
                    packet[header + 8:header + size]))
                self._changed.notify_all()

    def datagrams(self):
        with self._changed:
            return list(self._datagrams)

    def wait_for(self, condition, seconds):
        """Until condition() is true, tested after each datagram."""
        with self._changed:
            return self._changed.wait_for(condition, seconds)

    def close(self):
        self._closed = True
        self._thread.join()
        self._socket.close()
