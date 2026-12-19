"""Servers in a chain, as real processes: what a WSC client sends to the first
leaves the last unchanged.

Usage: chain_test.py <wsc-server> <wsc-send>
"""

import subprocess
import sys
import time
import unittest

from servers import WAIT, InteropTest, free_port

# Every level, and no two neighbours alike: an offset shows.
RAMP = bytes(i % 256 for i in range(512))


class ChainTest(InteropTest):
    wsc_send = None

    def send(self, server, values):
        """A WSC client that sends one sACN universe to 127.0.0.1."""
        subprocess.run([
            self.wsc_send, f"--url=ws://127.0.0.1:{server.port}/ws",
            "--protocol=sacn", "--universe=7", "--dest=127.0.0.1",
            "--values=" + ",".join(map(str, values)), f"--timeout={WAIT}s"
        ], check=True, timeout=2 * WAIT)

    def test_two_servers_linked_by_sacn(self):
        node = self.artnet_node()
        self.start_server(
            "B", f"--sacn_input=7:artnet/291@127.0.0.1:{node.port}")
        first = self.start_server("A")

        self.send(first, RAMP)
        self.assertEqual(node.wait_for(291, RAMP), RAMP)
        # Levels that go down as well as up.
        self.send(first, RAMP[::-1])
        self.assertEqual(node.wait_for(291, RAMP[::-1]), RAMP[::-1])


    def test_three_servers_with_a_wsc_link_between_the_last_two(self):
        """B sends no Art-Net, so its next hop C sends it."""
        node = self.artnet_node()
        last = self.start_server("C")
        self.start_server(
            "B", f"--sacn_input=7:artnet/291@127.0.0.1:{node.port}",
            "--artnet_enabled=false", f"--wsc_next=ws://127.0.0.1:{last.port}")
        first = self.start_server("A")

        self.send(first, RAMP)
        self.assertEqual(node.wait_for(291, RAMP), RAMP)
        self.send(first, RAMP[::-1])
        self.assertEqual(node.wait_for(291, RAMP[::-1]), RAMP[::-1])

    def test_two_servers_that_are_each_others_next_hop(self):
        """Neither sends Art-Net: the packet comes back to X, which says so."""
        x, y = free_port(), free_port()
        for name, port, other in (("X", x, y), ("Y", y, x)):
            self.start_server(name, "--artnet_enabled=false",
                              f"--wsc_next=ws://127.0.0.1:{other}", port=port)
        sent = subprocess.run([
            self.wsc_send, f"--url=ws://127.0.0.1:{x}/ws", "--protocol=artnet",
            "--universe=1", "--dest=127.0.0.1", f"--timeout={WAIT}s"
        ], capture_output=True, text=True, timeout=2 * WAIT)
        self.assertNotEqual(sent.returncode, 0, sent.stdout)
        self.assertIn("loop", sent.stderr)

    def test_a_peer_outputs_what_this_server_does_not(self):
        """A sends no Art-Net; its peer P does, so P sends it (D-46)."""
        node = self.artnet_node()
        peer = self.start_server("P")
        first = self.start_server(
            "A", "--artnet_enabled=false",
            f"--wsc_peers=127.0.0.1:{peer.api_port}")
        deadline = time.monotonic() + WAIT
        while True:  # until A has polled P once
            sent = subprocess.run([
                self.wsc_send, f"--url=ws://127.0.0.1:{first.port}/ws",
                "--protocol=artnet", "--universe=3",
                f"--dest=127.0.0.1:{node.port}",
                "--values=" + ",".join(map(str, RAMP)),
                f"--timeout={WAIT}s"
            ], capture_output=True, text=True, timeout=2 * WAIT)
            if sent.returncode == 0 or time.monotonic() > deadline:
                break
            time.sleep(0.2)
        self.assertEqual(sent.returncode, 0, sent.stderr)
        self.assertEqual(node.wait_for(3, RAMP), RAMP)


if __name__ == "__main__":
    ChainTest.wsc_server, ChainTest.wsc_send = sys.argv[1:3]
    unittest.main(argv=sys.argv[:1], verbosity=2)
