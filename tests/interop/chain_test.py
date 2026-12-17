"""Servers in a chain, as real processes: what a WSC client sends to the first
leaves the last unchanged.

Usage: chain_test.py <wsc-server> <wsc-send>
"""

import subprocess
import sys
import unittest

from servers import WAIT, InteropTest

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


if __name__ == "__main__":
    ChainTest.wsc_server, ChainTest.wsc_send = sys.argv[1:3]
    unittest.main(argv=sys.argv[:1], verbosity=2)
