"""tools/performance_check.py without a GPU: comparison, parsing and refusals."""

import contextlib
import copy
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import performance_check as check  # noqa: E402

POWER = {"source": "mains", "profile": "balanced"}


def scene(gpu, **stages):
    return {"gpu_ms": gpu, "frame_ms": 16.7, "stages": {"scenery": 4.0, "terrain_sky": 4.0, **stages}}


def result(**scenes):
    return {"measured": "2026-12-26", "revision": "abc", "power": POWER, "gpu": "Arc", "driver": "Mesa 1",
            "shaders": {"spills": 1000, "spilling_shaders": 8}, "scenes": scenes}


class Compare(unittest.TestCase):
    def verdict(self, now, before):
        return check.compare(result(water=now), result(water=before))

    def test_noise_passes(self):
        self.assertFalse(self.verdict(scene(10.4), scene(10.0))[1])
        self.assertFalse(self.verdict(scene(1.4), scene(1.0))[1])  # large ratio, trivial time

    def test_slowdown_names_the_stage(self):
        lines, slower = self.verdict(scene(13.0, terrain_sky=7.0), scene(10.0))
        self.assertTrue(slower)
        self.assertIn("SLOWER (terrain sky +3.0)", lines[0])

    def test_speed_up_and_unknown_scene_pass(self):
        lines, slower = self.verdict(scene(7.0), scene(10.0))
        self.assertFalse(slower)
        self.assertIn("faster", lines[0])
        self.assertFalse(check.compare(result(new=scene(50.0)), result(water=scene(10.0)))[1])

    def test_spills(self):
        now, before = result(), result()
        now["shaders"] = {"spills": 1040, "spilling_shaders": 8}
        self.assertFalse(check.compare(now, before)[1])
        now["shaders"] = {"spills": 1040, "spilling_shaders": 9}
        self.assertTrue(check.compare(now, before)[1])
        now["shaders"] = {"spills": 5000, "spilling_shaders": 8}
        self.assertTrue(check.compare(now, before)[1])
        now["shaders"] = None  # not an Intel driver
        self.assertFalse(check.compare(now, before)[1])


class Parsing(unittest.TestCase):
    def test_spills(self):
        self.assertIsNone(check.parse_spills("Loading complete"))
        self.assertEqual(check.parse_spills("cycles. 0:0 spills:fills, 5\ncycles. 202:298 spills:fills, 177"),
                         {"spills": 202, "spilling_shaders": 1})

    def test_gpu_clients(self):
        with tempfile.TemporaryDirectory() as folder:
            process = Path(folder) / "42"
            (process / "fdinfo").mkdir(parents=True)
            (process / "comm").write_text("game\n")
            info = ("drm-pdev:\t0000:03:00.0\ndrm-client-id:\t7\ndrm-engine-render:\t900 ns\n"
                    "drm-engine-copy:\t100 ns\ndrm-engine-capacity-video:\t2\n")
            for descriptor in "56":  # duplicated descriptors are one client
                (process / "fdinfo" / descriptor).write_text(info)
            self.assertEqual(check.gpu_clients(Path(folder)), {("0000:03:00.0", "7"): ("game", 42, 1000)})

    def test_busy_clients(self):
        second = 10**9
        before = {("gpu", "1"): ("video", 1, 5 * second), ("gpu", "2"): ("idle", 2, 0)}
        after = {("gpu", "1"): ("video", 1, 6 * second), ("gpu", "2"): ("idle", 2, second // 100),
                 ("gpu", "3"): ("late", 3, second), ("gpu", "4"): ("gnome-shell", 4, second)}
        busy = check.busy_clients(before, after, 2, {"gnome-shell"})
        self.assertEqual(sorted(busy), ["late (pid 3) 50%", "video (pid 1) 50%"])
        self.assertEqual(check.busy_clients(before, after, 2, {1, 3, "gnome-shell"}), [])


class Main(unittest.TestCase):
    """main() with the game replaced by canned measurements."""

    def run_main(self, measured, *arguments, locked=False, busy=(), power=POWER, driver="Mesa 1", baseline=None):
        self.runs = []

        def run_scene(binary, name, output, timeout, count_spills=False):
            self.runs.append(name)
            (output / f"{name}.log").write_text("")
            return scene(measured[len(self.runs) - 1]), "Arc", driver, result()["shaders"] if count_spills else None

        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(check, "run_scene", run_scene), \
                mock.patch.object(check, "desktop_locked", lambda: locked), \
                mock.patch.object(check, "gpu_clients", dict), \
                mock.patch.object(check, "busy_clients", lambda *a, **k: list(busy)), \
                mock.patch.object(check, "power_state", lambda: power), \
                mock.patch.object(check.time, "sleep"), \
                contextlib.redirect_stdout(io.StringIO()) as self.output:
            path = Path(folder) / "baseline.json"
            path.write_text(json.dumps(baseline or result(water=scene(10.0), trees=scene(20.0))))
            with mock.patch.object(sys, "argv", ["check", "--binary", __file__, "--scenes", "water", "--baseline", str(path),
                                                 "--output", folder, *arguments]):
                status = check.main()
            self.stored = json.loads(path.read_text())
            return status

    def test_pass_and_fail(self):
        self.assertEqual(self.run_main([10.2]), 0)
        self.assertEqual(self.run_main([14.0, 13.8]), 1)
        self.assertEqual(self.runs, ["water", "water"])

    def test_one_slow_run_is_not_a_slowdown(self):
        self.assertEqual(self.run_main([14.0, 10.1]), 0)

    def test_driver_change_is_compared_and_reported(self):
        self.assertEqual(self.run_main([14.0, 14.0], driver="Mesa 2"), 1)
        self.assertIn("driver changed", self.output.getvalue())

    def test_refusals(self):
        other_gpu = {**copy.deepcopy(result(water=scene(10.0))), "gpu": "Other"}
        for reason in ({"locked": True}, {"busy": ["video (pid 1) 50%"]}, {"baseline": other_gpu},
                       {"power": {"source": "battery", "profile": "balanced"}}):
            with self.subTest(reason), self.assertRaises(check.NotMeasured):
                self.run_main([10.0], **reason)

    def test_update_keeps_other_scenes_only_under_the_same_conditions(self):
        self.assertEqual(self.run_main([12.0], "--update-baseline"), 0)
        self.assertEqual({n: s["gpu_ms"] for n, s in self.stored["scenes"].items()}, {"water": 12.0, "trees": 20.0})
        self.run_main([12.0], "--update-baseline", driver="Mesa 2")
        self.assertEqual(list(self.stored["scenes"]), ["water"])


if __name__ == "__main__":
    unittest.main()
