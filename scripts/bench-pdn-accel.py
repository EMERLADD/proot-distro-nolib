"""Compare full tracing, automatic and experimental acceleration against an installed ARM64 rootfs."""

import argparse
import json
from pathlib import Path
import random
import statistics
import subprocess
import tempfile
import time


def benchmark(args, tmp, command):
    modes = {"full": (args.pdn, {"PROOT_NO_SECCOMP": "1"}),
             "auto": (args.pdn, {}),
             "experimental": (args.pdn, {"PDN_ACCEL": "experimental"})}
    if args.previous:
        modes["previous_experimental"] = (args.previous, {"PDN_ACCEL": "experimental"})
    samples = {mode: [] for mode in modes}
    profiles = {}
    expected = None
    rng = random.Random(114)
    for iteration in range(args.runs + 1):
        order = list(modes)
        rng.shuffle(order)
        for mode in order:
            binary, options = modes[mode]
            env = dict(options, PROOT_TMP_DIR=tmp, PATH="/system/bin")
            if not iteration:
                env["PDN_PROFILE"] = "1"
            start = time.perf_counter_ns()
            result = subprocess.run(
                [binary.resolve(), "exec", "--rootfs", args.rootfs.resolve(),
                 "--no-config", "--", *command],
                capture_output=True, timeout=60, env=env,
            )
            elapsed = (time.perf_counter_ns() - start) / 1e6
            if result.returncode:
                raise RuntimeError(f"{mode} {command[0]} failed ({result.returncode}): "
                                   + result.stderr.decode(errors="replace")[:500])
            if expected is None:
                expected = result.stdout
            if result.stdout != expected:
                raise RuntimeError(f"{mode} {command[0]} output differs")
            if iteration:
                samples[mode].append(round(elapsed, 2))
            else:
                profiles[mode] = [line for line in result.stderr.decode(errors="replace").splitlines()
                                  if line.startswith(("pdn-profile stops=", "pdn-profile trap ", "pdn-profile filter=",
                                                      "pdn-profile exit openat=", "pdn-profile exit fstatat64="))]
                if not profiles[mode]:
                    raise RuntimeError(f"{mode} did not report PDN_PROFILE statistics")
    return {mode: dict(median_ms=statistics.median(values), samples_ms=values,
                       profile=profiles[mode]) for mode, values in samples.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pdn", type=Path)
    parser.add_argument("rootfs", type=Path)
    parser.add_argument("--previous", type=Path, help="previous PDN binary supporting PDN_PROFILE")
    parser.add_argument("--runs", type=int, default=7)
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    tasks = {
        "ls": ["ls", "-ln", "/usr/bin"],
        "open": ["/bin/sh", "-ec", "i=0; while [ $i -lt 500 ]; do "
                 "read t < /etc/os-release; i=$((i+1)); done; echo \"$t\""],
        "missing": ["/bin/sh", "-ec", "i=0; while [ $i -lt 1000 ]; do "
                    "[ ! -f /usr/bin/__pdn_missing__ ] || exit 1; i=$((i+1)); done"],
        "stat": ["/bin/sh", "-ec", "i=0; while [ $i -lt 1000 ]; do "
                 "[ -f /usr/bin/env ] || exit 1; i=$((i+1)); done"],
        "io": ["dd", "if=/dev/zero", "of=/dev/null", "bs=4096", "count=2048"],
    }
    if (args.rootfs / "usr/bin/apt-cache").is_file():
        tasks["apt"] = ["apt-cache", "policy", "apt"]
    with tempfile.TemporaryDirectory(prefix="pdn-accel-") as tmp:
        for task, command in tasks.items():
            print(json.dumps({"task": task, "results": benchmark(args, tmp, command)}), flush=True)


if __name__ == "__main__":
    main()
