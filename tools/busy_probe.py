"""Busy round-trip sweep: the time from the FX2 releasing nStrobe to Busy
rising at the FX2, measured by the FX2 itself, without a scope.

For each N from --from to --to this builds a SET_BUSY_PROBE build of the
extension (firmware/usb2lt48.a51), which samples Busy N FX2 cycles (83.3 ns)
after every release in its send loop, and runs build/usb2lt48_busy_probe.exe
with it: a stream of FPGA bytes (FFh, an input state), which the LT48 takes
and finishes on its own. The fraction of samples that saw Busy high, over
N, is the distribution of the round trip:

  nStrobe rising through the Driver Board's pull-up and the cable to the
  LT48's threshold, the LT48 latching the strobe and raising Busy, Busy
  back through the cable to the FX2's threshold.

The 50 % point is the round trip; 10 % to 90 % its spread (jitter between
the FX2's clock and the LT48's, and noise). With a wide enough range the
curve also falls again where the LT48 clears Busy (the FPGA byte done).
Compare cables: the round trip grows with the cable's capacitance. The
emulator's model of the LT48 (firmware/test/sim_hw.py) raises Busy 0.59 us
after the release, the figure measured at 2 m. The idea is to measure a
LabTool-48XP's lines the same way (docs/notes/lt48xp-scoping.md,
"Measuring the timing without a scope").

Sample times are instruction boundaries (from the end of the setb that
releases nStrobe to the start of the mov that samples), +/- 1 cycle on the
chip. The pin timing of the builds is otherwise the shipped one, so no step
puts the LT48 at risk; the LT48 is reset (LT48_RESET) before the first step
only.

Usage (repository root, after tools\\build_firmware.cmd and building
build\\usb2lt48_busy_probe.exe, CLAUDE.md; Driver Board and LT48 connected,
LT48 powered, ZIF socket EMPTY, no program using the adapter):
    python tools/busy_probe.py [--from N] [--to N] [--step N] [--samples N]
                               [--label TEXT]
Results: build/timing/busy_probe_<label>.txt (appended), and on the console.
The LT48's LEDs are orange while the sweep runs and green when it ends.
Finally the shipped extension is loaded again (usb2lt48_load --no-test).
"""
import argparse
import datetime
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import add_crc                                                   # noqa: E402

ASEMW = os.path.join(ROOT, "third_party", "asem51", "ASEMW.EXE")
SOURCE = os.path.join("firmware", "usb2lt48.a51")
PROBE = os.path.join(ROOT, "build", "usb2lt48_busy_probe.exe")
LOADER = os.path.join(ROOT, "build", "usb2lt48_load.exe")
SHIPPED_HEX = os.path.join(ROOT, "build", "usb2lt48.hex")
OUT_DIR = os.path.join(ROOT, "build", "timing")
PROBE_DIR = os.path.join(ROOT, "build", "probe")
NS_PER_CYCLE = 1000 / 12
LED_ORANGE, LED_GREEN = "01", "04"


def build(n):
    os.makedirs(PROBE_DIR, exist_ok=True)
    hex_path = os.path.join(PROBE_DIR, "usb2lt48_probe%d.hex" % n)
    p = subprocess.run([ASEMW, SOURCE, hex_path, hex_path[:-4] + ".lst", "/INCLUDES:firmware",
                        "/DEFINE:SET_BUSY_PROBE:%d" % n], cwd=ROOT, capture_output=True, text=True)
    if "no errors" not in p.stdout:
        raise SystemExit("assembling the probe build for %d cycles failed:\n%s" % (n, p.stdout))
    add_crc.add_crc(hex_path)
    return hex_path


def probe(hex_path, samples, first, led=None):
    args = [PROBE, "--samples", str(samples)]
    if not first:
        args.append("--no-reset")
    if led:
        args += ["--led", led]
    p = subprocess.run(args + [hex_path], cwd=ROOT, capture_output=True, text=True)
    out = p.stdout + p.stderr
    m = re.search(r"RESULT PASS samples=(\d+) high=(\d+)", out)
    if p.returncode != 0 or not m:
        raise SystemExit("usb2lt48_busy_probe failed (%d):\n%s" % (p.returncode, out.strip()))
    return int(m.group(1)), int(m.group(2))


def edge(points, rising=True):
    """Where Busy rises (or clears again) in the sweep, as text. A step from
    none to all samples between two neighbouring N is reported as that
    bracket: interpolating inside it would claim a resolution the sweep does
    not have. A gradual change gives the 10, 50 and 90 % points."""
    what = "Busy rises" if rising else "Busy clears"
    seq = points if rising else [(n, 1 - f) for n, f in points]
    if not rising:      # only after the rise
        top = next((i for i, (_, f) in enumerate(points) if f > 0.5), None)
        if top is None:
            return "%s: not seen" % what
        seq = seq[top:]
    lo = [i for i, (_, f) in enumerate(seq) if f == 0]
    hi = [i for i, (_, f) in enumerate(seq) if f == 1]
    if lo and hi and hi[0] > lo[-1] and all(f in (0, 1) for _, f in seq[lo[-1]:hi[0] + 1]):
        n0, n1 = seq[lo[-1]][0], seq[hi[0]][0]
        return ("%s between %d and %d cycles (%.0f..%.0f ns) after the release, "
                "the same in every sample" % (what, n0, n1, n0 * NS_PER_CYCLE, n1 * NS_PER_CYCLE))
    marks = []
    for level in (0.1, 0.5, 0.9):
        for (n0, f0), (n1, f1) in zip(seq, seq[1:]):
            if f0 < level <= f1:
                n = n0 + (level - f0) / (f1 - f0) * (n1 - n0)
                marks.append("%d %% at %.1f cycles (%.0f ns)" % (100 * level, n, n * NS_PER_CYCLE))
                break
    return "%s: %s" % (what, "; ".join(marks) if marks else "no crossing in this range")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--from", dest="first", type=int, default=0, help="first N (cycles)")
    ap.add_argument("--to", type=int, default=24, help="last N (cycles)")
    ap.add_argument("--step", type=int, default=1)
    ap.add_argument("--samples", type=int, default=20000, help="samples per N")
    ap.add_argument("--label", default="", help="e.g. the cable")
    a = ap.parse_args()
    for f in (ASEMW, PROBE, LOADER, SHIPPED_HEX):
        if not os.path.exists(f):
            raise SystemExit("missing %s (see the usage at the top of this script)" % f)

    os.makedirs(OUT_DIR, exist_ok=True)
    label = a.label or "run"
    log = open(os.path.join(OUT_DIR, "busy_probe_%s.txt" % re.sub(r"\W+", "_", label)), "a")

    def say(text):
        print(text)
        log.write(text + "\n")
        log.flush()

    say("# %s busy_probe label=%s samples=%d" % (datetime.datetime.now().isoformat(" ", "seconds"),
                                                label, a.samples))
    points = []
    ns = list(range(a.first, a.to + 1, a.step))
    try:
        for i, n in enumerate(ns):
            led = LED_GREEN if i == len(ns) - 1 else LED_ORANGE
            samples, high = probe(build(n), a.samples, first=(i == 0), led=led)
            f = high / samples
            points.append((n, f))
            say("N=%3d cycles %7.1f ns  Busy high %6.2f %%  %s" % (n, n * NS_PER_CYCLE, 100 * f,
                                                                "#" * round(40 * f)))
    finally:
        subprocess.run([LOADER, "--no-test", SHIPPED_HEX], cwd=ROOT, capture_output=True)
    say(edge(points, rising=True))
    fall = edge(points, rising=False)
    if "between" in fall or "50 %" in fall:
        say(fall)
    log.close()


if __name__ == "__main__":
    main()
