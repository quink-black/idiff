"""Exercise the production pairwise handlers over the app's Unix socket."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

from idiff_client import IdiffClient, IdiffRpcError, probe_socket, socket_path_for_pid


class PairwiseRpcTest(unittest.TestCase):
    def test_pairwise_selection(self):
        with tempfile.TemporaryDirectory() as home:
            env = dict(os.environ, HOME=home, XDG_CONFIG_HOME=home, XDG_STATE_HOME=home,
                       SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software")
            with subprocess.Popen([executable], env=env, cwd=home) as app:
                try:
                    path = socket_path_for_pid(app.pid)
                    deadline = time.monotonic() + 10
                    while not Path(path).is_socket() or not probe_socket(path):
                        if app.poll() is not None or time.monotonic() >= deadline:
                            self.fail("idiff did not start its RPC server")
                        time.sleep(0.05)
                    with IdiffClient(path) as client:
                        self.check_selection(client.call, Path(home))
                finally:
                    app.terminate()

    def check_selection(self, call, home):
        setter = "view.set_pairwise_mode"
        self.assertIs(call("state.get")["pairwise_mode"], False)
        for params in ({}, {"enabled": 1}, {"enabled": "true"}):
            with self.assertRaises(IdiffRpcError) as error:
                call(setter, params)
            self.assertEqual(error.exception.code, -32602)
        self.assertIs(call("state.get")["pairwise_mode"], False)

        # Three entries in one folder, with a non-default reference.
        paths = [home / name for name in ("a.ppm", "b.ppm", "c.ppm")]
        for path in paths:
            path.write_bytes(b"P6\n1 1\n255\nabc")
        call("view.set_group_mode", {"mode": "by_folder"})
        loaded = call("library.load", {"paths": [str(path) for path in paths]})
        self.assertEqual(loaded["added"], 3)
        call("selection.set", {"indices": [0, 1, 2]})
        call("library.set_reference", {"index": 2})
        self.assertEqual(call(setter, {"enabled": True}), {})
        state = call("state.get")
        self.assertIs(state["pairwise_mode"], True)
        self.assertEqual(state["reference"], 2)
        self.assertEqual(state["selection"], [0, 2])

        result = call("selection.select_range", {"from": 0, "to": 1})
        self.assertEqual(result, {"changed": True, "indices": [1, 2]})
        result = call("selection.select_group", {"index": 1})
        self.assertEqual(result, {"changed": True, "indices": [0, 2]})
        self.assertFalse(call("selection.select_group", {"index": 0})["changed"])

        call("selection.set", {"indices": []})
        call("selection.set", {"indices": [2, 1, 0]})
        state = call("state.get")
        self.assertEqual(state["selection"], [0, 2])
        self.assertEqual(state["reference"], 2)

        self.assertEqual(call(setter, {"enabled": False}), {})
        state = call("state.get")
        self.assertIs(state["pairwise_mode"], False)
        self.assertEqual(state["selection"], [0, 2])
        call("selection.set", {"indices": [0, 1, 2]})
        self.assertEqual(call("state.get")["selection"], [0, 1, 2])


if __name__ == "__main__":
    executable = sys.argv.pop(1)
    unittest.main()
