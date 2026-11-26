"""Timing sweep: find the shortest FX2 pin delays the LT48 still follows
without a lost or damaged strobe, by trial with the LT48's own test handlers.

For each delay (the firmware's DELAY_CYCLES constants) and each cycle count
from --from up to the shipped default, this builds a firmware variant with
only that delay changed, and runs the patterns of shim/test/test_timing.c:

  strobe_low  receive check (LABTOOL_OP_71, TT 2C): every strobe taken,
              every byte as sent (00/FF: all data bits rise together)
  back_data   send check (LABTOOL_OP_72, TT 2E): every reply read exactly;
  back_mux    the nibbles differ and both change on every byte

Safety: only the burst runs on the variant. Loading the handlers, clearing
and reading the results run on the default firmware (see test_timing.c).
The sweep stops at once if the LT48 is ever found out of step.

Usage (repository root, after tools\\build_firmware.cmd and tools\\build_shim.cmd;
Driver Board and LT48 connected, LT48 powered, ZIF socket EMPTY):
    python tools/timing_sweep.py [--delay strobe_low|back_data|back_mux|all]
                                 [--from N] [--to N] [--count N] [--label TEXT]
    python tools/timing_sweep.py --set strobe_low=2,back_data=0,back_mux=0
                                 [--rounds R] [--count N] [--label TEXT]
The second form soaks one variant (several delays changed together) with
every pattern, R times.
Results: build/timing/sweep_<label>.txt (appended), and on the console.
Each line gives the variant's cycle counts as measured at the FX2's pins by
the emulator (firmware/test/measure_delays.py), for comparison with a CRO.
"""
import argparse
import datetime
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "firmware", "test"))
import measure_delays                                            # noqa: E402

ASEMW = os.path.join(ROOT, "third_party", "asem51", "ASEMW.EXE")
SOURCE = os.path.join(ROOT, "firmware", "usb2lt48.a51")
DEFAULT_HEX = os.path.join(ROOT, "build", "usb2lt48.hex")
LOADER = os.path.join(ROOT, "build", "usb2lt48_load.exe")
TEST = os.path.join(ROOT, "build", "test_timing.exe")
OUT_DIR = os.path.join(ROOT, "build", "timing")

# name: (assembler symbol, shipped default, the patterns that test it)
DELAYS = {
    "strobe_low": ("SET_STROBE_LOW", 8, [("receive", "00", "FF", "00"),
                                         ("receive", "55", "FF", "00"),
                                         ("receive", "00", "00", "01")]),
    "back_data": ("SET_BACK_DATA", 11, [("send", "0F", "FF", "00"),
                                        ("send", "5A", "FF", "00"),
                                        ("send", "3C", "FF", "00")]),
    "back_mux": ("SET_BACK_MUX", 8, [("send", "0F", "FF", "00"),
                                     ("send", "5A", "FF", "00"),
                                     ("send", "3C", "FF", "00")]),
}


class OutOfStep(Exception):
    pass


def run(args, check=True):
    p = subprocess.run(args, cwd=ROOT, capture_output=True, text=True)
    out = p.stdout + p.stderr
    if check and p.returncode != 0:
        raise OutOfStep("%s failed (%d):\n%s" % (os.path.basename(args[0]), p.returncode, out))
    return p.returncode, out


def build_variant(settings):
    """settings: {symbol: cycles}. Returns the hex file's path."""
    os.makedirs(OUT_DIR, exist_ok=True)
    tag = "_".join("%s_%d" % (s, c) for s, c in sorted(settings.items()))
    hex_path = os.path.join(OUT_DIR, "usb2lt48_%s.hex" % tag)
    lst_path = hex_path[:-4] + ".lst"
    defines = ["/DEFINE:%s:%d" % (s, c) for s, c in sorted(settings.items())]
    rc, out = run([ASEMW, SOURCE, hex_path, lst_path, "/INCLUDES:firmware"] + defines, check=False)
    if rc != 0 or "no errors" not in out:
        raise SystemExit("assembling %s failed:\n%s" % (tag, out))
    return hex_path


def load(hex_path):
    run([LOADER, "--no-test", hex_path])


def result_line(out):
    lines = [x for x in out.splitlines() if x.startswith("RESULT")]
    return lines[-1] if lines else "(no result)\n" + out


def one_burst(variant_hex, pattern, count):
    """clear (default) -> burst (variant) -> results (default)."""
    kind, first, xor, add = pattern
    rc, out = run([TEST, "clear"], check=False)
    if rc != 0:
        raise OutOfStep("clear: " + result_line(out))
    load(variant_hex)
    rc, out = run([TEST, "burst", kind, str(count), first, xor, add], check=False)
    sent = [x for x in out.splitlines() if x.startswith("SENT ")]
    load(DEFAULT_HEX)
    extra = []
    if sent:
        extra = ["--sent"] + sent[0].split()[1:]
    rc, out = run([TEST, "results", kind, str(count), first, xor, add] + extra, check=False)
    line = result_line(out)
    if "reading the results" in line:
        raise OutOfStep(line)
    return rc == 0, line


def soak(a, say):
    """One variant with several delays set, every pattern, a.rounds times."""
    settings = {}
    for item in a.set.split(","):
        name, _, value = item.partition("=")
        if name.strip() not in DELAYS:
            raise SystemExit("unknown delay %r (one of %s)" % (name, ", ".join(DELAYS)))
        settings[DELAYS[name.strip()][0]] = int(value)
    hex_path = build_variant(settings)
    s, d, x = measure_delays.measure(hex_path)
    patterns = []
    for name in DELAYS:
        for pattern in DELAYS[name][2]:
            if pattern not in patterns:
                patterns.append(pattern)
    say("\n--- soak %s: at the FX2 pins low %d, data %d, mux %d cycles; %d rounds x %d patterns x %d ---"
        % (a.set, s, d, x, a.rounds, len(patterns), a.count))
    failures = runs = 0
    try:
        for r in range(a.rounds):
            for pattern in patterns:
                ok, line = one_burst(hex_path, pattern, a.count)
                runs += 1
                if not ok:
                    failures += 1
                    say("round %d: %s" % (r + 1, line))
            say("round %d of %d: %d failures so far" % (r + 1, a.rounds, failures))
    except OutOfStep as e:
        say("\nSTOPPED: the LT48 is out of step or not answering:\n%s" % e)
        say("Power-cycle the LT48 (or soft reset: 50 AA 55) before going on.")
        return 2
    finally:
        load(DEFAULT_HEX)
    say("Soak %s: %d of %d runs failed, %d strobes checked"
        % (a.set, failures, runs, runs * a.count))
    return 1 if failures else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--delay", default="all", choices=["all"] + list(DELAYS))
    ap.add_argument("--from", dest="first", type=int, default=0, help="first cycle count (default 0)")
    ap.add_argument("--to", dest="last", type=int, default=None, help="last cycle count (default: shipped)")
    ap.add_argument("--count", type=int, default=20000, help="strobes per pattern (default 20000)")
    ap.add_argument("--label", default="direct", help="cable or set-up, for the results file")
    ap.add_argument("--set", default=None,
                    help="soak one variant instead of sweeping, e.g. strobe_low=2,back_data=0,back_mux=0 "
                         "(the others stay at the shipped values): every pattern, --rounds times")
    ap.add_argument("--rounds", type=int, default=10, help="rounds of all patterns for --set")
    a = ap.parse_args()

    for exe in (LOADER, TEST, ASEMW):
        if not os.path.exists(exe):
            raise SystemExit("%s missing: build first" % exe)
    run(["cmd", "/c", os.path.join("tools", "build_firmware.cmd")])
    os.makedirs(OUT_DIR, exist_ok=True)
    log_path = os.path.join(OUT_DIR, "sweep_%s.txt" % a.label)
    log = open(log_path, "a")

    def say(text):
        print(text, flush=True)
        log.write(text + "\n")
        log.flush()

    say("\n=== Timing sweep, %s, label %s, %d strobes per pattern ==="
        % (datetime.datetime.now().strftime("%Y-%m-%d %H:%M"), a.label, a.count))
    load(DEFAULT_HEX)
    rc, out = run([TEST, "prepare"], check=False)
    if rc != 0:
        raise SystemExit("prepare: " + result_line(out))
    say(result_line(out))

    if a.set:
        return soak(a, say)

    names = list(DELAYS) if a.delay == "all" else [a.delay]
    summary = []
    try:
        for name in names:
            symbol, default, patterns = DELAYS[name]
            last = default if a.last is None else a.last
            say("\n--- %s (%s), %d..%d cycles; shipped %d ---" % (name, symbol, a.first, last, default))
            say("%-6s %-26s %s" % ("cycles", "at the FX2 pins (cycles)", "result"))
            lowest_pass = None
            all_pass_from = None
            for cycles in range(a.first, last + 1):
                hex_path = build_variant({symbol: cycles})
                s, d, x = measure_delays.measure(hex_path)
                pins = "low %d, data %d, mux %d" % (s, d, x)
                passes = []
                for pattern in patterns:
                    ok, line = one_burst(hex_path, pattern, a.count)
                    passes.append(ok)
                    if not ok:
                        say("%-6d %-26s %s" % (cycles, pins, line))
                if all(passes):
                    say("%-6d %-26s PASS (%d patterns x %d)" % (cycles, pins, len(patterns), a.count))
                    if lowest_pass is None:
                        lowest_pass = cycles
                    if all_pass_from is None:
                        all_pass_from = cycles
                else:
                    all_pass_from = None
            summary.append((name, symbol, default, lowest_pass, all_pass_from))
    except OutOfStep as e:
        say("\nSTOPPED: the LT48 is out of step or not answering:\n%s" % e)
        say("Power-cycle the LT48 (or soft reset: 50 AA 55) before going on.")
        load(DEFAULT_HEX)
        return 2
    finally:
        load(DEFAULT_HEX)

    say("\nSummary (%s):" % a.label)
    say("  %-11s %-16s %7s %13s %16s" % ("delay", "symbol", "shipped", "lowest pass", "passes from"))
    for name, symbol, default, lowest, steady in summary:
        say("  %-11s %-16s %7d %13s %16s" % (name, symbol, default,
                                              "-" if lowest is None else lowest,
                                              "-" if steady is None else steady))
    say("'passes from': every count from there up to the last one tried passed.")
    log.close()
    print("\nLogged to %s" % log_path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
