"""Measures the byte loop on the pins with the 8051 emulator: for each
strobe, the time from Busy falling (at the FX2's pin) to the FX2 releasing
nStrobe for the next byte (the turnaround), and the period per strobe.

Usage: python firmware/test/measure_turnaround.py [build/usb2lt48.hex] [BUSY_US]
BUSY_US: how long the simulated LT48 stays busy per byte (default 3.0).
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim8051 import load_hex, CPU, process_packet
from sim_hw import Hardware

hex_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join("build", "usb2lt48.hex")
busy_us = float(sys.argv[2]) if len(sys.argv) > 2 else 3.0
code = load_hex(hex_path)

NOT_COMMAND = 1
NIBBLES_NONE, NIBBLE_LOW, NIBBLE_HIGH, NIBBLES_BOTH = 0, 1, 2, 3
FINAL_WAIT, ARRAY_TEST, ARRAY_READ = 1, 6, 7
STROBES = 100


def run(title, schedule, nibbles, setup=()):
    cpu = CPU(code)
    hw = Hardware()
    hw.attach(cpu)
    hw.busy_us = busy_us
    hw.response = lambda byte, command: byte | 0x01          # passes every test
    assert process_packet(cpu, bytes([0x31, 1, 0x03, 0x00]))[0] == 0   # enter, DRIVER_POWER
    for pkt in setup:
        assert process_packet(cpu, bytes(pkt))[0] == 0

    falls, releases = [], []
    respond = hw.response

    def on_strobe(byte, command):
        falls.append(hw.busy_until)                         # set before response()
        return respond(byte, command)
    hw.response = on_strobe
    after = hw.after

    def on_after(c):
        old = hw.out["nstrobe"]
        after(c)
        if hw.out["nstrobe"] and not old:
            releases.append(c.cycles / 12)
    hw.after = on_after

    op = (NOT_COMMAND << 6) | (nibbles << 4) | schedule
    out = [(i * 37) & 0xFE for i in range(STROBES)]
    start = cpu.cycles
    got = process_packet(cpu, bytes([op, 2 + len(setup), 1 + STROBES, STROBES] + out))
    total = (cpu.cycles - start) / 12
    assert got[0] == 0, "ReturnCode %02X" % got[0]
    # turnaround: Busy of strobe k falls -> release of strobe k+1
    turn = [releases[k + 1] - falls[k] for k in range(len(falls) - 1)]
    period = [releases[k + 1] - releases[k] for k in range(len(releases) - 1)]
    print("%-34s turnaround %5.2f us (min %5.2f max %5.2f)  period %5.2f us  total %6.0f us%s"
          % (title, sum(turn) / len(turn), min(turn), max(turn),
             sum(period) / len(period), total,
             "  VIOLATIONS: " + "; ".join(hw.violations[:3]) if hw.violations else ""))


print("LT48 busy %.1f us per byte, %d strobes per operation" % (busy_us, STROBES))
run("FinalWait (wait only)", FINAL_WAIT, NIBBLES_NONE)
run("ArrayRead, low nibble", ARRAY_READ, NIBBLE_LOW)
run("ArrayRead, both nibbles", ARRAY_READ, NIBBLES_BOTH)
run("ArrayTest, period 1 (both nibbles)", ARRAY_TEST, NIBBLES_BOTH)
run("ArrayTest, period 8", ARRAY_TEST, NIBBLES_BOTH, [[0x34, 2, 8, 0]])
