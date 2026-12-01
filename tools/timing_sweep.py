"""Timing sweep: find the shortest FX2 pin delays the LT48 still follows
without a lost or damaged strobe, by trial with the LT48's own test handlers.

For each delay (the firmware's DELAY_CYCLES constants) and each cycle count
from --from to --to, this builds a firmware variant with that delay changed,
and runs the patterns of shim/test/test_timing.c:

  strobe_low  receive check (LABTOOL_OP_71, TT 2C): every strobe taken,
              every byte as sent (00/FF: all data bits rise together)
  back_data   send check (LABTOOL_OP_72, TT 2E): every reply read exactly;
  back_mux    the nibbles differ and both change on every byte
  send        extra cycles from releasing nStrobe to the first Busy sample
              (shipped 0): all six patterns. Too short, and the FX2 sees the
              previous "not busy" and strobes again before the LT48 has
              even seen the rising edge

Safety: only the burst runs on the variant. Loading the handlers, clearing
and reading the results run on the "safe" firmware: the shipped build, or
with --base a build with the given delays (generous ones, for a cable the
shipped values were never tried on). The base is only for those phases:
in the variants the other delays stay at their shipped values (or
--others), because a generous one hides a short one. A long send delay,
for example, gives the LT48 time to answer before the FX2 looks at Busy,
so the BackData have long settled and back_data and back_mux pass at 0. Before anything else, `test_timing contact` checks the safe firmware
with bytes that are harmless even if strobes are lost. The sweep stops at
once if the LT48 is ever found out of step.

Usage (repository root, after tools\\build_firmware.cmd and tools\\build_shim.cmd;
Driver Board and LT48 connected, LT48 powered, ZIF socket EMPTY):
    python tools/timing_sweep.py [--delay NAME|all] [--from N] [--to N] [--step N]
                                 [--base a=N,...] [--others a=N,...] [--count N]
                                 [--label TEXT]
    python tools/timing_sweep.py --set a=N,b=N,... [--base ...] [--rounds R]
                                 [--count N] [--label TEXT]
NAME: strobe_low, back_data, back_mux, send (from version 0.23: extra
cycles in the strobe, the BackMux wait and before the first Busy sample;
back_data only in the slow read of the over/last opportunities); and for
test plan 7.4 setup, late, hold and narrow, which exist only in version 0.22
(the firmware refuses them since) (nStrobe low 2 cycles, the byte out before it) (variants of the wait loop, never shipped: the data changes
N + 2 cycles before or after the release; hold only with the 00/FF and 55/AA
patterns, whose next byte is the complement). --to defaults to the shipped
value, or the base value if that is larger. The second form soaks one variant
(several delays changed together) with every pattern, R times.
Results: build/timing/sweep_<label>.txt (appended), and on the console.
The LT48's LEDs are orange while the run goes on and green when it has
finished; they stay orange if it stopped with the LT48 out of step.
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
sys.path.insert(0, os.path.join(ROOT, "tools"))
import add_crc                                                   # noqa: E402

ASEMW = os.path.join(ROOT, "third_party", "asem51", "ASEMW.EXE")
SOURCE = os.path.join(ROOT, "firmware", "usb2lt48.a51")
SHIPPED_HEX = os.path.join(ROOT, "build", "usb2lt48.hex")
LOADER = os.path.join(ROOT, "build", "usb2lt48_load.exe")
TEST = os.path.join(ROOT, "build", "test_timing.exe")
OUT_DIR = os.path.join(ROOT, "build", "timing")

RECEIVE = [("receive", "00", "FF", "00"), ("receive", "55", "FF", "00"), ("receive", "00", "00", "01")]
SEND = [("send", "0F", "FF", "00"), ("send", "5A", "FF", "00"), ("send", "3C", "FF", "00")]

# name: (assembler symbol, shipped value, the patterns that test it)
DELAYS = {
    "strobe_low": ("SET_STROBE_LOW", 6, RECEIVE),
    "back_data": ("SET_BACK_DATA", 6, SEND),
    "back_mux": ("SET_BACK_MUX", 3, SEND),
    "send": ("SET_SEND_EXTRA", 0, RECEIVE + SEND),
    # Setup and hold sweeps (test plan 7.4): never shipped, 0 means "off".
    # Head start off; the data changes N + 2 cycles before (setup) or after
    # (late, hold) the release. late: the new byte arrives after the
    # release, so it fails once that is past the LT48's latch; hold: the
    # complement follows the byte, so it fails while that is before it.
    "setup": ("SET_SETUP", 0, RECEIVE),
    "late": ("SET_LATE", 0, RECEIVE),
    "hold": ("SET_HOLD", 0, RECEIVE[:2]),
    # narrow=1: the byte out before the strobe, nStrobe low 2 cycles (167 ns)
    "narrow": ("SET_NARROW", 0, RECEIVE),
}
VARIANTS_ONLY = ("setup", "late", "hold", "narrow")     # not in "--delay all"
CONTACT_ROUNDS = 500
# The LT48's LEDs show the state of a long run across the room
# (LABTOOL_OP_40): orange while it runs, green when it has finished.
LED_RUNNING, LED_FINISHED = "01", "04"

safe_hex = SHIPPED_HEX      # the firmware for everything except the bursts


class OutOfStep(Exception):
    pass


def run(args, check=True, extension=None):
    """extension: the hex the shim DLL must use (USB2LT48_EXTENSION). Without
    it the DLL puts its bundled build back whenever another one is loaded,
    so test_timing would never run on a variant."""
    env = dict(os.environ)
    env["USB2LT48_EXTENSION"] = extension or safe_hex
    p = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, env=env)
    out = p.stdout + p.stderr
    if check and p.returncode != 0:
        raise OutOfStep("%s failed (%d):\n%s" % (os.path.basename(args[0]), p.returncode, out))
    return p.returncode, out


def parse_settings(text):
    """'strobe_low=4,send=10' -> {'strobe_low': 4, 'send': 10}"""
    settings = {}
    for item in (text or "").split(","):
        if not item.strip():
            continue
        name, _, value = item.partition("=")
        name = name.strip()
        if name not in DELAYS:
            raise SystemExit("unknown delay %r (one of %s)" % (name, ", ".join(DELAYS)))
        settings[name] = int(value)
    return settings


def describe(settings):
    return ",".join("%s=%d" % (n, settings[n]) for n in DELAYS if n in settings) or "shipped"


def build_variant(settings):
    """settings: {delay name: cycles}; the rest stay shipped. Returns the hex path."""
    if not settings:
        return SHIPPED_HEX
    os.makedirs(OUT_DIR, exist_ok=True)
    tag = "_".join("%s%d" % (n, settings[n]) for n in DELAYS if n in settings)
    hex_path = os.path.join(OUT_DIR, "usb2lt48_%s.hex" % tag)
    lst_path = hex_path[:-4] + ".lst"
    defines = ["/DEFINE:%s:%d" % (DELAYS[n][0], c) for n, c in settings.items()]
    rc, out = run([ASEMW, SOURCE, hex_path, lst_path, "/INCLUDES:firmware"] + defines, check=False)
    if rc != 0 or "no errors" not in out:
        raise SystemExit("assembling %s failed:\n%s" % (tag, out))
    add_crc.add_crc(hex_path)
    return hex_path


def pins(hex_path):
    s, d, x, w = measure_delays.measure(hex_path)
    return "low %d, data %d, mux %d, send %d" % (s, d, x, w)


def load(hex_path):
    run([LOADER, "--no-test", hex_path])


def leds(value):
    """Set the LT48's LEDs, on the safe firmware (two bytes in command mode:
    only ever sent while the LT48 is known to be in step)."""
    load(safe_hex)
    run([TEST, "led", value], check=False)


def result_line(out):
    lines = [x for x in out.splitlines() if x.startswith("RESULT")]
    return lines[-1] if lines else "(no result)\n" + out


def one_burst(variant_hex, pattern, count):
    """clear (safe) -> burst (variant) -> results (safe)."""
    kind, first, xor, add = pattern
    rc, out = run([TEST, "clear"], check=False)
    if rc != 0:
        raise OutOfStep("clear: " + result_line(out))
    load(variant_hex)
    rc, out = run([TEST, "burst", kind, str(count), first, xor, add], check=False,
                  extension=variant_hex)
    sent = [x for x in out.splitlines() if x.startswith("SENT ")]
    load(safe_hex)
    extra = ["--sent"] + sent[0].split()[1:] if sent else []
    rc, out = run([TEST, "results", kind, str(count), first, xor, add] + extra, check=False)
    line = result_line(out)
    if "reading the results" in line:
        raise OutOfStep(line)
    return rc == 0, line


def soak(a, others, say):
    """One variant with several delays set, every pattern, a.rounds times."""
    settings = dict(others)
    settings.update(parse_settings(a.set))
    hex_path = build_variant(settings)
    patterns = []
    for name in DELAYS:
        for pattern in DELAYS[name][2]:
            if pattern not in patterns:
                patterns.append(pattern)
    say("\n--- soak %s: at the FX2 pins %s cycles; %d rounds x %d patterns x %d ---"
        % (describe(settings), pins(hex_path), a.rounds, len(patterns), a.count))
    failures = runs = 0
    for r in range(a.rounds):
        for pattern in patterns:
            ok, line = one_burst(hex_path, pattern, a.count)
            runs += 1
            if not ok:
                failures += 1
                say("round %d: %s" % (r + 1, line))
        say("round %d of %d: %d failures so far" % (r + 1, a.rounds, failures))
    say("Soak %s: %d of %d runs failed, %d strobes checked"
        % (describe(settings), failures, runs, runs * a.count))
    return 1 if failures else 0


def sweep(a, base, others, say):
    names = [n for n in DELAYS if n not in VARIANTS_ONLY] if a.delay == "all" else [a.delay]
    summary = []
    for name in names:
        symbol, shipped, patterns = DELAYS[name]
        last = a.last if a.last is not None else max(shipped, base.get(name, 0))
        say("\n--- %s (%s), %d..%d cycles; shipped %d; the others: %s ---"
            % (name, symbol, a.first, last, shipped, describe(others)))
        say("%-6s %-34s %s" % ("cycles", "at the FX2 pins (cycles)", "result"))
        lowest_pass = all_pass_from = None
        for cycles in range(a.first, last + 1, a.step):
            settings = dict(others)
            settings[name] = cycles
            hex_path = build_variant(settings)
            where = pins(hex_path)
            passes = []
            for pattern in patterns:
                ok, line = one_burst(hex_path, pattern, a.count)
                passes.append(ok)
                if not ok:
                    say("%-6d %-34s %s" % (cycles, where, line))
            if all(passes):
                say("%-6d %-34s PASS (%d patterns x %d)" % (cycles, where, len(patterns), a.count))
                if lowest_pass is None:
                    lowest_pass = cycles
                if all_pass_from is None:
                    all_pass_from = cycles
            else:
                all_pass_from = None
        summary.append((name, symbol, shipped, lowest_pass, all_pass_from))
    say("\nSummary (%s; the others: %s):" % (a.label, describe(others)))
    say("  %-11s %-16s %7s %13s %16s" % ("delay", "symbol", "shipped", "lowest pass", "passes from"))
    for name, symbol, shipped, lowest, steady in summary:
        say("  %-11s %-16s %7d %13s %16s" % (name, symbol, shipped,
                                              "-" if lowest is None else lowest,
                                              "-" if steady is None else steady))
    say("'passes from': every count from there up to the last one tried passed.")
    return 0


def main():
    global safe_hex
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--delay", default="all", choices=["all"] + list(DELAYS))
    ap.add_argument("--from", dest="first", type=int, default=0, help="first cycle count (default 0)")
    ap.add_argument("--to", dest="last", type=int, default=None,
                    help="last cycle count (default: the base value, else the shipped one)")
    ap.add_argument("--step", type=int, default=1, help="cycle count step (default 1)")
    ap.add_argument("--base", default=None,
                    help="safe firmware for everything but the bursts, and the other delays "
                         "during a sweep, e.g. strobe_low=120,back_data=120,back_mux=120,send=120")
    ap.add_argument("--count", type=int, default=20000, help="strobes per pattern (default 20000)")
    ap.add_argument("--label", default="direct", help="cable or set-up, for the results file")
    ap.add_argument("--set", default=None,
                    help="soak one variant instead of sweeping, e.g. strobe_low=2,back_data=0 "
                         "(on top of --others): every pattern, --rounds times")
    ap.add_argument("--others", default=None,
                    help="the delays not being swept, in the variants (default: shipped)")
    ap.add_argument("--rounds", type=int, default=10, help="rounds of all patterns for --set")
    a = ap.parse_args()

    for exe in (LOADER, TEST, ASEMW):
        if not os.path.exists(exe):
            raise SystemExit("%s missing: build first" % exe)
    run(["cmd", "/c", os.path.join("tools", "build_firmware.cmd")])
    base = parse_settings(a.base)
    others = parse_settings(a.others)
    safe_hex = build_variant(base)
    os.makedirs(OUT_DIR, exist_ok=True)
    log_path = os.path.join(OUT_DIR, "sweep_%s.txt" % a.label)
    log = open(log_path, "a")

    def say(text):
        print(text, flush=True)
        log.write(text + "\n")
        log.flush()

    say("\n=== Timing sweep, %s, label %s, %d strobes per pattern ==="
        % (datetime.datetime.now().strftime("%Y-%m-%d %H:%M"), a.label, a.count))
    say("Safe firmware: %s (at the FX2 pins %s cycles)" % (describe(base), pins(safe_hex)))
    rc = 2
    in_step = False
    try:
        load(safe_hex)
        rc, out = run([TEST, "contact", str(CONTACT_ROUNDS)], check=False)
        say(result_line(out))
        if rc != 0:
            say("STOPPED: the safe firmware loses strobes on this set-up. Try a slower --base.")
            return 2
        leds(LED_RUNNING)
        in_step = True
        rc, out = run([TEST, "prepare"], check=False)
        say(result_line(out))
        if rc != 0:
            return 2
        rc = soak(a, others, say) if a.set else sweep(a, base, others, say)
    except OutOfStep as e:
        say("\nSTOPPED: the LT48 is out of step or not answering:\n%s" % e)
        say("Power-cycle the LT48 (or soft reset: 50 AA 55) before going on.")
        say("(The LEDs stay orange: no command is sent to an LT48 out of step.)")
        in_step = False
        rc = 2
    finally:
        if in_step:
            leds(LED_FINISHED)
        load(SHIPPED_HEX)
        log.close()
    print("\nLogged to %s" % log_path)
    return rc


if __name__ == "__main__":
    sys.exit(main())
