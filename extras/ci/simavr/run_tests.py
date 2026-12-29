#!/usr/bin/env python3
"""Build the simavr test sketches with arduino-cli and run them in simavr.

Every directory in tests/ is a sketch using the ArduinoSimTest library
(libraries/ArduinoSimTest). Its output follows the Arduino_CoreTesting
conventions:

    using Arduino_Testing library
    Test "name" terminated: Success|Fail
    ARESULT "key" = "value"
    Execution Terminated

An optional tests/<name>/sim.json adds runner arguments:

    {
      "args":    ["-I", "200", "-i", "text\\n"],    # for every board
      "boards":  {"uno": ["-p", "D3:D2"]},         # extra args per board id
      "skip":    ["leonardo"],                     # board ids to skip
      "timeout": 5                                 # simulated seconds
    }

Board ids and their simulated MCU are listed in BOARDS below; the FQBN is
"<vendor>:avr:<board>" so the core can be installed under any vendor name
(e.g. a sketchbook hardware/<vendor>/avr symlink pointing at this repo).

Exit status is non-zero if any build or test fails.
"""

import argparse
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent

# board id -> (fqbn suffix, simavr mcu, frequency)
BOARDS = {
    "uno":   ("uno", "atmega328p", 16000000),
    "nano":  ("nano:cpu=atmega328", "atmega328p", 16000000),
    "pro8":  ("pro:cpu=8MHzatmega328", "atmega328p", 8000000),
    "mega":  ("mega:cpu=atmega2560", "atmega2560", 16000000),
}
DEFAULT_BOARDS = ["uno", "mega"]

TEST_RE = re.compile(r'^Test "(.*)" terminated: (Success|Fail)\s*$')
RESULT_RE = re.compile(r'^ARESULT "(.*)" = "(.*)"\s*$')
EXIT_NAMES = {0: "done", 1: "runner error", 2: "time limit", 3: "crashed"}


def build(cli, fqbn, sketch, build_path, extra):
    cmd = [cli, "compile", "--fqbn", fqbn, "--warnings", "all",
           "--libraries", str(HERE / "libraries"),
           "--build-path", str(build_path), str(sketch)] + extra
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                       text=True)
    elf = build_path / (sketch.name + ".ino.elf")
    return p.returncode == 0 and elf.exists(), p.stdout, elf


def parse(output):
    tests, results = [], {}
    for line in output.splitlines():
        m = TEST_RE.match(line)
        if m:
            tests.append((m.group(1), m.group(2) == "Success"))
            continue
        m = RESULT_RE.match(line)
        if m:
            results[m.group(1)] = m.group(2)
    return {
        "started": "using Arduino_Testing library" in output,
        "finished": "Execution Terminated" in output,
        "tests": tests,
        "results": results,
    }


def run_one(args, board, sketch, cfg):
    suffix, mcu, freq = BOARDS[board]
    fqbn = f"{args.vendor}:avr:{suffix}"
    bdir = Path(args.build_root) / f"{board}-{sketch.name}"
    rec = {"board": board, "sketch": sketch.name, "ok": False}

    t0 = time.time()
    ok, log, elf = build(args.cli, fqbn, sketch, bdir, args.cli_arg)
    rec["build_time"] = round(time.time() - t0, 1)
    if not ok:
        rec.update(status="build failed", log=log)
        return rec

    cmd = [args.runner, "-m", mcu, "-f", str(freq),
           "-t", str(cfg.get("timeout", args.timeout))]
    cmd += cfg.get("args", []) + cfg.get("boards", {}).get(board, [])
    cmd.append(str(elf))
    t0 = time.time()
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           timeout=args.wall_timeout)
        out = p.stdout.decode("latin-1")
        err = p.stderr.decode("latin-1")
        code = p.returncode
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or b"").decode("latin-1")
        err = "wall clock timeout\n"
        code = -1
    rec["run_time"] = round(time.time() - t0, 1)

    res = parse(out)
    rec.update(res, output=out, stderr=err, exit=code)
    failed = [n for n, passed in res["tests"] if not passed]
    if code != 0:
        rec["status"] = f"simulator: {EXIT_NAMES.get(code, code)}"
    elif not res["started"]:
        rec["status"] = "no test output"
    elif not res["finished"]:
        rec["status"] = "did not finish"
    elif not res["tests"]:
        rec["status"] = "no tests ran"
    elif failed:
        rec["status"] = "failed: " + ", ".join(failed)
    else:
        rec["status"] = "passed"
        rec["ok"] = True
    return rec


def summary_md(records):
    lines = ["## simavr hardware tests", "",
             "| Board | Sketch | Tests | Status |",
             "|---|---|---:|---|"]
    for r in records:
        tests = r.get("tests", [])
        passed = sum(1 for _, ok in tests if ok)
        icon = ":white_check_mark:" if r["ok"] else ":x:"
        lines.append(f"| {r['board']} | {r['sketch']} | {passed}/{len(tests)} "
                     f"| {icon} {r['status']} |")
    for r in records:
        if r["ok"]:
            continue
        body = r.get("log") or (r.get("output", "") + r.get("stderr", ""))
        lines += ["", f"<details><summary>{r['board']} / {r['sketch']}: "
                  f"{r['status']}</summary>", "", "```",
                  body.strip()[-6000:], "```", "</details>"]
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cli", default="arduino-cli")
    ap.add_argument("--cli-arg", action="append", default=[],
                    help="extra argument for 'arduino-cli compile'")
    ap.add_argument("--vendor", default="arduino",
                    help="vendor part of the FQBN (default: %(default)s)")
    ap.add_argument("--runner", default=str(HERE / "runner" / "arduino_sim"))
    ap.add_argument("--board", action="append", choices=sorted(BOARDS),
                    help="board id to test (repeatable, default: uno, mega)")
    ap.add_argument("--test", action="append",
                    help="test sketch name (repeatable, default: all)")
    ap.add_argument("--build-root", default="build-simavr")
    ap.add_argument("--timeout", type=float, default=10,
                    help="default simulated seconds per test")
    ap.add_argument("--wall-timeout", type=float, default=300)
    ap.add_argument("--json", help="write detailed results here")
    ap.add_argument("--summary", default=os.environ.get("GITHUB_STEP_SUMMARY"),
                    help="append a markdown summary here")
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="print the simulated serial output of every test")
    args = ap.parse_args()

    sketches = sorted(p for p in (HERE / "tests").iterdir()
                      if (p / (p.name + ".ino")).exists())
    if args.test:
        sketches = [s for s in sketches if s.name in args.test]
        if len(sketches) != len(set(args.test)):
            ap.error("unknown test in --test")

    records = []
    for board in args.board or DEFAULT_BOARDS:
        for sketch in sketches:
            cfg_file = sketch / "sim.json"
            cfg = json.loads(cfg_file.read_text()) if cfg_file.exists() else {}
            if board in cfg.get("skip", []):
                continue
            r = run_one(args, board, sketch, cfg)
            records.append(r)
            print(f"[{'PASS' if r['ok'] else 'FAIL'}] {board:6} {sketch.name:24} "
                  f"{r['status']}", flush=True)
            if args.verbose or not r["ok"]:
                text = r.get("log") or (r.get("output", "") + r.get("stderr", ""))
                print("    " + text.strip().replace("\n", "\n    "), flush=True)

    if args.json:
        Path(args.json).write_text(json.dumps(records, indent=2))
    if args.summary:
        with open(args.summary, "a", encoding="utf-8") as f:
            f.write(summary_md(records))

    failed = [r for r in records if not r["ok"]]
    print(f"\n{len(records) - len(failed)}/{len(records)} passed")
    return 1 if failed or not records else 0


if __name__ == "__main__":
    sys.exit(main())
