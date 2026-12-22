"""Many universes at 44 Hz through a real server (N-03).

Usage: load_test.py <wsc-server> <wsc-load>
"""

import subprocess
import sys
import unittest

from servers import WAIT, InteropTest


class LoadTest(InteropTest):
    wsc_load = None

    def test_every_universe_keeps_its_rate(self):
        server = self.start_server("server")
        # Few enough for a busy CI machine; by hand: docs/CODING.org.
        subprocess.run([
            self.wsc_load, f"--url=ws://127.0.0.1:{server.port}/ws",
            "--universes=64", "--duration=3s", "--min_rate=0.8",
            "--max_delay=200ms"
        ], check=True, timeout=2 * WAIT)


if __name__ == "__main__":
    InteropTest.wsc_server = sys.argv.pop(1)
    LoadTest.wsc_load = sys.argv.pop(1)
    unittest.main(verbosity=2)
