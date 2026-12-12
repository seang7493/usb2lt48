"""Emulator tests of the Busy probe (SET_BUSY_PROBE test builds of the
extension; tools/busy_probe.py runs the sweep on the real LT48).

A probe build samples Busy N FX2 cycles after each release of nStrobe in
loop_send and counts the samples and those that saw Busy high, in XRAM at
BUSY_PROBE. The emulator's LT48 (sim_hw) raises Busy BUSY_RISE after the
release and keeps it high for busy_us, so a sweep of N must find exactly
those two times, in whole cycles. Checked: the counts (every strobe but an
operation's first is sampled, nothing else counted), the edges of the
curve, that the strobes still reach the LT48 intact, that the 32-bit counts
carry, and that the shipped build has no probe.

Run from the repository root after tools\\build_firmware.cmd:
    python firmware\\test\\test_busy_probe.py
"""
import math
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim8051 import load_hex, CPU, process_packet               # noqa: E402
import sim_hw                                                   # noqa: E402
from sim_hw import Hardware                                     # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ASEMW = os.path.join(ROOT, "third_party", "asem51", "ASEMW.EXE")
SHIPPED_HEX = os.path.join(ROOT, "build", "usb2lt48.hex")
OUT_DIR = os.path.join(ROOT, "build", "probe")
BUSY_PROBE = 0x3F30
CYCLES_PER_US = 12
STROBES = 40
FPGA_BYTE = 0xFF            # pin number 63 (acts as 47), state 3: an input
FINAL_WAIT_NOT_COMMAND = 0x41   # cc 01, nn 00, a 0, FinalWait

failures = 0


def check(cond, what):
    global failures
    if not cond:
        failures += 1
        print("FAIL:", what)


def build(n):
    """Assembles the probe build for N cycles; returns the hex path."""
    os.makedirs(OUT_DIR, exist_ok=True)
    hex_path = os.path.join(OUT_DIR, "usb2lt48_probe%d.hex" % n)
    p = subprocess.run([ASEMW, os.path.join("firmware", "usb2lt48.a51"), hex_path,
                        hex_path[:-4] + ".lst", "/INCLUDES:firmware",
                        "/DEFINE:SET_BUSY_PROBE:%d" % n],
                       cwd=ROOT, capture_output=True, text=True)
    if "no errors" not in p.stdout:
        raise SystemExit("assembling the probe build for %d cycles failed:\n%s" % (n, p.stdout))
    return hex_path


def counts(cpu):
    x = cpu.code                    # the FX2's program/data RAM below 4000h
    return (int.from_bytes(x[BUSY_PROBE:BUSY_PROBE + 4], "little"),
            int.from_bytes(x[BUSY_PROBE + 4:BUSY_PROBE + 8], "little"))


def run(hex_path, operations=1, start=(0, 0)):
    """Enters the pin mode and sends the FPGA bytes. Returns the counts, the
    LT48's received bytes and the violations other than the probe's own
    early Busy sample."""
    cpu = CPU(load_hex(hex_path))
    hw = Hardware()
    hw.attach(cpu)
    hw.busy_us = 3.0
    cpu.code[BUSY_PROBE:BUSY_PROBE + 4] = start[0].to_bytes(4, "little")
    cpu.code[BUSY_PROBE + 4:BUSY_PROBE + 8] = start[1].to_bytes(4, "little")
    reply = process_packet(cpu, bytes([0x31, 1, 0x03, 0x00]))      # enter, DRIVER_POWER
    check(reply == [0x00, 0x01], "entering the pin mode: %s" % reply)
    seq = 2
    for _ in range(operations):
        reply = process_packet(cpu, bytes([FINAL_WAIT_NOT_COMMAND, seq, 2, STROBES, FPGA_BYTE]))
        check(reply == [0x00, seq, 0x01, STROBES], "data transfer reply %s" % reply)
        seq += 1
    others = [v for v in hw.violations if "Busy sampled" not in v]
    return counts(cpu), hw.received, others


def main():
    global failures
    if not os.path.exists(ASEMW):
        raise SystemExit("ASEM-51 not found: %s" % ASEMW)
    rise = sim_hw.BUSY_RISE * CYCLES_PER_US         # 7.08 cycles
    fall = (sim_hw.BUSY_RISE + 3.0) * CYCLES_PER_US  # 43.08 cycles
    first_high = math.ceil(rise)
    last_high = math.ceil(fall) - 1
    sampled = STROBES - 1                           # not the first strobe
    for n in (0, first_high - 1, first_high, first_high + 1, 20, last_high, last_high + 1):
        (samples, high), received, others = run(build(n))
        expect_high = sampled if first_high <= n <= last_high else 0
        print("N=%2d cycles (%.2f us): %d samples, %d Busy high" % (n, n / CYCLES_PER_US, samples, high))
        check(samples == sampled, "N=%d: %d samples, expected %d" % (n, samples, sampled))
        check(high == expect_high, "N=%d: %d Busy high, expected %d" % (n, high, expect_high))
        check(received == [(FPGA_BYTE, 1)] * STROBES,
              "N=%d: the LT48 received %d bytes, not %d x %02X" % (n, len(received), STROBES, FPGA_BYTE))
        check(not others, "N=%d: violations %s" % (n, others[:3]))

    # The counts carry across bytes: start just below a 24-bit carry
    (samples, high), _, _ = run(build(20), start=(0xFFFFFF, 0xFFFFF0))
    check(samples == 0xFFFFFF + sampled, "carry: %X samples" % samples)
    check(high == 0xFFFFF0 + sampled, "carry: %X Busy high" % high)

    # Several operations add up
    (samples, high), _, _ = run(build(20), operations=3)
    check(samples == 3 * sampled and high == 3 * sampled,
          "three operations: %d samples, %d high" % (samples, high))

    # The shipped build has no probe
    if os.path.exists(SHIPPED_HEX):
        (samples, high), received, others = run(SHIPPED_HEX)
        check((samples, high) == (0, 0), "shipped build counted %d/%d" % (samples, high))
        check(len(received) == STROBES and not others, "shipped build: %s" % others[:3])
    else:
        print("note: %s not built, shipped-build check skipped" % SHIPPED_HEX)

    print("%s: %d failure(s)" % ("PASS" if not failures else "FAIL", failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
