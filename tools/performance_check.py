#!/usr/bin/env python3
"""Time a few fixed scenes and compare them with the stored baseline.

    tools/performance_check.py                    compare (about two and a half minutes)
    tools/performance_check.py --scenes water     only some scenes
    tools/performance_check.py --update-baseline  store this run as the new baseline

Exit status: 0 no slowdown, 1 slower than the baseline, 2 not measured.

GPU time decides the result; frame and CPU times are shown for context, since
vsync and the build type dominate them. The check refuses to run, or throws a
scene away, when the numbers would mean nothing: the screen is locked (GNOME
then gives windows one frame a second), another program is using the GPU, or
the power source or profile differs from the baseline. A scene that looks slow
is measured once more before it counts. Scenes run one at a time by necessity.
"""

import argparse
import datetime
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from benchmark_runtime import desktop_locked, parse_report, read  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
BASELINE = ROOT / "tools" / "performance_baseline.json"
FRAMES = 420  # 60 warm-up, then a full 240-frame window with room to settle
SCENES = {
    "trees": ["--view", "trees", "--freeze-wind"],
    "landscape": ["--view", "landscape", "--freeze-wind"],
    "water": ["--view", "water", "--freeze-wind"],
    "match": ["--match", "--no-menu", "--freeze-wind"],
    "drive": ["--drive-preview", "--freeze-wind"],  # holds W for frames 90-300
    # Optional, on request: --scenes all
    "lake": ["--view", "lake", "--freeze-wind"],
    "trees-rays": ["--view", "trees", "--freeze-wind", "--tree-shadows", "rays"],
    "trees-gi": ["--view", "trees", "--freeze-wind", "--tree-shadows", "rays", "--gi"],
}
DEFAULT_SCENES = ["trees", "landscape", "water", "match", "drive"]
SLOWER_RATIO, SLOWER_MS = 1.10, 0.5  # both must be exceeded
STAGE_MS = 0.3                       # smallest stage change worth naming
SPILL_RATIO, SPILL_COUNT = 1.10, 50
BUSY_PERCENT = 5.0
# Compositors must draw the game's own window, so only idle use is held against them.
COMPOSITORS = {"gnome-shell", "Xwayland", "Xorg", "kwin_wayland", "kwin_x11", "sway", "mutter"}


class NotMeasured(Exception):
    pass


def gpu_clients(proc=Path("/proc")):
    """Cumulative GPU nanoseconds per client: {(device, client): (name, pid, ns)}.

    Only this user's processes are readable. Linux i915 and amdgpu report engine
    time this way; elsewhere the result is empty and nothing can be detected.
    """
    clients = {}
    for process in proc.glob("[0-9]*"):
        try:
            files = list((process / "fdinfo").iterdir())
        except OSError:
            continue
        for path in files:
            info = read(path)
            client = re.search(r"^drm-client-id:\s*(\S+)", info, re.M)
            if not client:
                continue
            device = re.search(r"^drm-pdev:\s*(\S+)", info, re.M)
            used = sum(int(ns) for ns in re.findall(r"^drm-engine-(?!capacity)\S+:\s*(\d+) ns", info, re.M))
            clients[device[1] if device else "", client[1]] = (read(process / "comm").strip(), int(process.name), used)
    return clients


def busy_clients(before, after, seconds, ignore=()):
    """Programs above BUSY_PERCENT of one GPU engine between two samples."""
    totals = {}
    for key, (name, pid, used) in after.items():
        if pid not in ignore and name not in ignore:
            totals[name, pid] = totals.get((name, pid), 0) + used - before.get(key, (name, pid, 0))[2]
    return [f"{name} (pid {pid}) {percent:.0f}%" for (name, pid), used in sorted(totals.items(), key=lambda t: -t[1])
            if (percent := used / (seconds * 1e7)) > BUSY_PERCENT]


def power_state():
    online = [read(p).strip() for p in Path("/sys/class/power_supply").glob("*/online")]
    return {"source": "unknown" if not online else "mains" if "1" in online else "battery",
            "profile": read("/sys/firmware/acpi/platform_profile").strip() or "unknown"}


def parse_spills(log):
    """Register spills from INTEL_DEBUG=fs, or None when the driver prints none."""
    counts = [int(n) for n in re.findall(r"\b(\d+):\d+ spills:fills", log)]
    return {"spills": sum(counts), "spilling_shaders": sum(n > 0 for n in counts)} if counts else None


def parse_scene(log):
    report = parse_report(log)
    # The last GPU figure is an average weighted to its newest frames. Averaging
    # the final seconds of reports steadies scenes that move.
    totals = [float(ms) for ms in re.findall(r"GPU ms \(async EMA\): total ([\d.]+)", log)][-4:]
    stages = {key[4:-3]: value for key, value in report.items()
              if key.startswith("gpu_") and key != "gpu_total_ms"}
    gpu, driver = re.search(r"^Selected GPU: (.+)$", log, re.M), re.search(r"^Driver: (.+)$", log, re.M)
    if not gpu or not driver:
        raise ValueError("the game did not report its GPU and driver; rebuild it")
    return {"gpu_ms": round(sum(totals) / len(totals), 2), "stages": stages,
            "frame_ms": report["frame_mean_ms"], "frame_p99_ms": report["frame_p99_ms"],
            "cpu_recording_ms": report["cpu_recording_ms"], "cpu_visibility_ms": report["cpu_visibility_upload_ms"],
            "loading_ms": report["loading_ms"]}, gpu[1], driver[1]


def run_scene(binary, name, output, timeout, count_spills=False):
    if desktop_locked():
        raise NotMeasured("the screen is locked; unlock it and run again")
    log_path = output / f"{name}.log"
    command = [str(binary), "--seed", "7331", *SCENES[name], "--profile",
               "--screenshot", str(output / f"{name}.png"), "--screenshot-frame", str(FRAMES)]
    environment = None
    if count_spills:  # compiles every shader while loading, before timing starts
        environment = {**os.environ, "INTEL_DEBUG": "fs", "MESA_SHADER_CACHE_DISABLE": "true"}
    problem = None
    started = time.monotonic()
    before = drawing = None  # GPU use of others counts from the first frames, not from loading
    with log_path.open("w") as log:
        process = subprocess.Popen(command, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT, env=environment)
        try:
            next_check = started + 5
            while process.poll() is None and not problem:
                now = time.monotonic()
                if now - started > timeout:
                    problem = f"no result after {timeout:.0f} s"
                elif drawing is None and "PERF (" in read(log_path):
                    before, drawing = gpu_clients(), time.monotonic()
                elif now >= next_check:
                    next_check = now + 5
                    if desktop_locked():
                        problem = "the screen locked during the run"
                time.sleep(.2)
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
    busy = busy_clients(before, gpu_clients(), time.monotonic() - drawing,
                        {process.pid, *COMPOSITORS}) if drawing else []
    if not problem and busy:
        problem = "another program used the GPU during the run: " + ", ".join(busy)
    text = log_path.read_text(errors="replace")
    if not problem and process.returncode:
        problem = f"the game exited with status {process.returncode}"
    if problem:
        raise NotMeasured(f"{name}: {problem} (log: {log_path})")
    try:
        result, gpu, driver = parse_scene(text)
    except ValueError as error:
        raise NotMeasured(f"{name}: {error} (log: {log_path})") from error
    return result, gpu, driver, parse_spills(text) if count_spills else None


def is_slower(now, before):
    return now > before * SLOWER_RATIO and now - before > SLOWER_MS


def changed_stages(now, before):
    changes = [(now[stage] - before[stage], stage) for stage in now if stage in before]
    return ", ".join(f"{stage.replace('_', ' ')} {delta:+.1f}" for delta, stage in sorted(changes, reverse=True)
                     if delta > STAGE_MS)


def compare(current, baseline):
    """Report lines and whether anything is slower than the baseline."""
    lines, slower = [], False
    for name, now in current["scenes"].items():
        before = baseline["scenes"].get(name)
        if not before:
            lines.append(f"{name:11} {now['gpu_ms']:7.2f} ms   no baseline")
            continue
        change = now["gpu_ms"] - before["gpu_ms"]
        verdict = "ok"
        if is_slower(now["gpu_ms"], before["gpu_ms"]):
            slower, stages = True, changed_stages(now["stages"], before["stages"])
            verdict = "SLOWER" + (f" ({stages})" if stages else "")
        elif is_slower(before["gpu_ms"], now["gpu_ms"]):
            verdict = "faster; consider --update-baseline"
        lines.append(f"{name:11} {now['gpu_ms']:7.2f} ms   was {before['gpu_ms']:7.2f}  {change:+6.2f} "
                     f"({100 * change / before['gpu_ms']:+.0f}%)  {verdict}")
    now, before = current.get("shaders"), baseline.get("shaders")
    if now and before:
        worse = now["spilling_shaders"] > before["spilling_shaders"] or (
            now["spills"] > before["spills"] * SPILL_RATIO and now["spills"] - before["spills"] > SPILL_COUNT)
        slower |= worse
        lines.append(f"shader register spills: {now['spills']} in {now['spilling_shaders']} shaders, "
                     f"was {before['spills']} in {before['spilling_shaders']}  {'WORSE' if worse else 'ok'}")
    return lines, slower


def revision():
    git = lambda *arguments: subprocess.run(["git", *arguments], cwd=ROOT, capture_output=True, text=True).stdout.strip()
    return git("rev-parse", "--short", "HEAD") + ("+changes" if git("status", "--porcelain", "--untracked-files=no") else "")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--binary", type=Path, default=ROOT / "build" / "tanks")
    parser.add_argument("--scenes", nargs="+", choices=[*SCENES, "all"], default=DEFAULT_SCENES)
    parser.add_argument("--baseline", type=Path, default=BASELINE)
    parser.add_argument("--update-baseline", action="store_true", help="store the measured scenes, keeping any others")
    parser.add_argument("--output", type=Path, help="keep logs and screenshots here (default: a new temporary folder)")
    parser.add_argument("--timeout", type=float, default=150, help="seconds allowed for each scene")
    args = parser.parse_args()
    names = list(SCENES) if "all" in args.scenes else list(dict.fromkeys(args.scenes))

    if not args.binary.is_file():
        raise NotMeasured(f"{args.binary} does not exist; build it first")
    baseline = json.loads(args.baseline.read_text()) if args.baseline.exists() else None
    if not baseline and not args.update_baseline:
        raise NotMeasured(f"no baseline at {args.baseline}; create one with --update-baseline")
    power = power_state()
    if baseline and not args.update_baseline and power != baseline["power"]:
        raise NotMeasured(f"power is {power}, but the baseline was measured with {baseline['power']}")
    if desktop_locked():
        raise NotMeasured("the screen is locked; unlock it and run again")
    before, started = gpu_clients(), time.monotonic()
    time.sleep(2)
    if busy := busy_clients(before, gpu_clients(), time.monotonic() - started):
        raise NotMeasured("another program is using the GPU: " + ", ".join(busy))

    output = args.output or Path(tempfile.mkdtemp(prefix="tanks-performance-"))
    output.mkdir(parents=True, exist_ok=True)
    print(f"Logs: {output}", flush=True)
    current = {"measured": datetime.date.today().isoformat(), "revision": revision(), "power": power, "scenes": {}}
    for index, name in enumerate(names):
        result, gpu, driver, spills = run_scene(args.binary.resolve(), name, output, args.timeout, index == 0)
        if index == 0:
            current.update(gpu=gpu, driver=driver, shaders=spills)
            if baseline and not args.update_baseline and gpu != baseline["gpu"]:
                raise NotMeasured(f"this is {gpu}, but the baseline is for {baseline['gpu']}")
        known = baseline and baseline["scenes"].get(name)
        if known and not args.update_baseline and is_slower(result["gpu_ms"], known["gpu_ms"]):
            print(f"  {name}: {result['gpu_ms']:.2f} ms looks slow; measuring again", flush=True)
            (output / f"{name}.log").rename(output / f"{name}-first.log")
            again = run_scene(args.binary.resolve(), name, output, args.timeout)[0]
            result = min(result, again, key=lambda r: r["gpu_ms"])
        current["scenes"][name] = result
        print(f"  {name}: GPU {result['gpu_ms']:.2f} ms, frame {result['frame_ms']:.2f} ms", flush=True)
    (output / "result.json").write_text(json.dumps(current, indent=2) + "\n")

    slower = False
    if baseline:
        print(f"\nBaseline {baseline['revision']} ({baseline['measured']}), {baseline['driver']}")
        print(f"Now      {current['revision']}, {current['driver']}")
        if current["driver"] != baseline["driver"]:
            print("The driver changed since the baseline.")
        lines, slower = compare(current, baseline)
        print("\n".join(lines))
    if args.update_baseline:
        if baseline and all(baseline[key] == current[key] for key in ("gpu", "driver", "power")):
            current["scenes"] = {**baseline["scenes"], **current["scenes"]}
        elif baseline and (dropped := set(baseline["scenes"]) - set(current["scenes"])):
            print("Dropped scenes measured under other conditions: " + ", ".join(sorted(dropped)))
        args.baseline.write_text(json.dumps(current, indent=2) + "\n")
        print(f"Baseline written to {args.baseline}")
        return 0
    print("\nSLOWER than the baseline." if slower else "\nNo slowdown.")
    return int(slower)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except NotMeasured as reason:
        print(f"Not measured: {reason}", file=sys.stderr)
        sys.exit(2)
