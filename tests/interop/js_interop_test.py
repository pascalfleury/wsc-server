"""The upstream JS client and gateway against ours, as real processes.

Usage: js_interop_test.py <wsc-server> <js_gateway_test> <upstream dir>
The upstream dir comes from js/fetch_upstream.sh.
"""

import json
import os
import pathlib
import signal
import subprocess
import sys
import threading
import unittest

from servers import WAIT, InteropTest, Process

CLIENT = pathlib.Path(__file__).parent / "js" / "client.mjs"
GATEWAY_PORT = 4515  # fixed in the gateway's code
RAMP = bytes(i % 256 for i in range(512))


class JsInteropTest(InteropTest):
    js_gateway_test = None
    upstream = None

    def start_gateway(self):
        server = self.upstream / "WSC/implementations/js/server"
        loader = self.upstream / "node_modules/tsx/dist/loader.mjs"
        return Process(
            self, "JS gateway",
            ["node", "--import", loader.as_uri(), "src/main.js"], GATEWAY_PORT,
            # It does not handle Ctrl-C.
            stop_status=-signal.SIGINT,
            cwd=server, env={**os.environ, "LOG_LEVEL": "info"})

    def check_js_client(self, port):
        """The JS client reaches an Art-Net node through the server."""
        node = self.artnet_node()
        client = subprocess.Popen(
            ["node", CLIENT, self.upstream, str(port), str(node.port), "291",
             RAMP.hex()], stdout=subprocess.PIPE, text=True)
        timer = threading.Timer(2 * WAIT, client.kill)
        timer.start()
        try:
            self.assertEqual(node.wait_for(291, RAMP), RAMP)
            # The answer to the first keepalive; empty after the timeout.
            line = client.stdout.readline()
            self.assertTrue(line, "no answer to the keepalive")
            self.assertEqual(json.loads(line),
                             {"type": "STATE_ANSWER", "status": 0})
        finally:
            timer.cancel()
            client.kill()
            client.wait()
            client.stdout.close()

    def test_js_client_with_our_server(self):
        self.check_js_client(self.start_server("wsc-server").port)

    def test_js_client_with_the_js_gateway(self):
        """The reference: what the test above expects is what upstream does."""
        self.check_js_client(self.start_gateway().port)

    def test_our_client_with_the_js_gateway(self):
        gateway = self.start_gateway()
        subprocess.run([
            self.js_gateway_test, f"--url=ws://127.0.0.1:{gateway.port}/ws"
        ], check=True, timeout=4 * WAIT)


if __name__ == "__main__":
    JsInteropTest.wsc_server, JsInteropTest.js_gateway_test = sys.argv[1:3]
    JsInteropTest.upstream = pathlib.Path(sys.argv[3]).resolve()
    unittest.main(argv=sys.argv[:1], verbosity=2)
