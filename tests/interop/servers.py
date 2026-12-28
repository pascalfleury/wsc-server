"""Real processes and sockets for the interop and the Gherkin tests."""

import json
import os
import pathlib
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest

WAIT = 30.0  # upper bound only: the sanitizer builds are slow


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Process:
    """A program that listens on a TCP port, once this returns. Without a
    port it only has started."""

    def __init__(self, name, args, port, stop_status=0, breaks=False,
                 host="127.0.0.1", **popen):
        """`breaks`: it stops on Ctrl-Break, as wsc-server does on Windows."""
        self.port = port
        self.breaks = breaks
        if breaks and sys.platform == "win32":
            # Ctrl-Break to its own group reaches neither the test nor ctest.
            popen["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP
        self.log = tempfile.TemporaryFile()
        self.process = subprocess.Popen(
            args, stdout=self.log, stderr=subprocess.STDOUT, **popen)
        self.name = name
        self.stop_status = stop_status
        if port is None:
            return
        deadline = time.monotonic() + WAIT
        while time.monotonic() < deadline and self.process.poll() is None:
            try:
                socket.create_connection((host, port), 1).close()
                return
            except OSError:
                time.sleep(0.05)
        self.stop()
        raise AssertionError(f"{name} does not listen on port {port}")

    def output(self):
        """What it has printed so far."""
        size = os.fstat(self.log.fileno()).st_size
        return os.pread(self.log.fileno(), size, 0).decode(errors="replace")

    def stop(self):
        """Stops it and prints its log; fails on a wrong exit status."""
        status = self.process.poll()
        if status is None:
            if sys.platform == "win32" and not self.breaks:
                # Ctrl-C would reach the test as well; the program has no
                # other way to stop.
                self.process.kill()
                self.process.wait()
                status = self.stop_status
            else:
                on_windows = sys.platform == "win32"
                self.process.send_signal(
                    signal.CTRL_BREAK_EVENT if on_windows else signal.SIGINT)
                try:
                    status = self.process.wait(WAIT)
                except subprocess.TimeoutExpired:
                    self.process.kill()
                    self.process.wait()
                    status = "killed after a timeout"
        self.log.seek(0)
        log = self.log.read().decode(errors="replace")
        self.log.close()
        # Shown only when the test fails.
        print(f"--- {self.name}, exit status {status}\n{log}", file=sys.stderr)
        if status != self.stop_status:
            raise AssertionError(
                f"{self.name}: exit status {status}, not {self.stop_status}")


class InteropTest(unittest.TestCase):
    wsc_server = None  # the program, from the command line

    def start_process(self, *args, **kwargs):
        process = Process(*args, **kwargs)
        self.addCleanup(process.stop)
        return process

    def start_server(self, name, *flags, port=None):
        """A server that finds no peers on the network: only those listed.

        It searches for no devices either: on Windows its search for sACN
        sources would take the unicast sACN of a server started after it.
        """
        state = tempfile.TemporaryDirectory()
        self.addCleanup(state.cleanup)
        pathlib.Path(state.name, "config.json").write_text(
            json.dumps({"discovery": {"enabled": False}}))
        port = port or free_port()
        api_port = free_port()
        server = self.start_process(name, [
            self.wsc_server, f"--state_dir={state.name}", f"--port={port}",
            f"--api_port={api_port}", "--bind_address=127.0.0.1",
            "--wsc_find_peers=false", *flags
        ], port, breaks=True)
        server.api_port = api_port
        return server

    def artnet_node(self):
        node = ArtNetNode()
        self.addCleanup(node.socket.close)
        return node


class ArtNetNode:
    """A receiver of ArtDmx on a loopback port of its own."""

    def __init__(self):
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind(("127.0.0.1", 0))
        self.port = self.socket.getsockname()[1]

    def wait_for(self, universe, values):
        """Receives until `universe` has `values`; returns the last levels."""
        levels = None
        deadline = time.monotonic() + WAIT
        while levels != values and time.monotonic() < deadline:
            self.socket.settimeout(max(0.01, deadline - time.monotonic()))
            try:
                packet = self.socket.recv(2048)
            except TimeoutError:
                break
            if packet[:10] != b"Art-Net\0\x00\x50":  # OpDmx
                continue
            if int.from_bytes(packet[14:16], "little") != universe:
                continue
            size = int.from_bytes(packet[16:18], "big")
            levels = packet[18:18 + size]
        return levels
