"""Measures the pin delays of a firmware build in FX2 cycles with the 8051
emulator, as the FX2's own pins see them (the LT48 sees the edges later:
the Driver Board's open-collector outputs rise slowly). For the timing
sweep (tools/timing_sweep.py), so each step can be compared with the CRO.

  strobe_low  nStrobe low, in the wait loop (TT 2C): the instruction that
              pulls it low ends -> the instruction that releases it ends
  back_data   the read loop (TT 2E): the Busy sample that saw Busy low
              starts -> the first BackData read starts (0 from version
              0.23: the read of port D that sees Busy low has bits 3..0)
  back_mux    BackMux pulled low (instruction ends) -> the second BackData
              read starts
  send        nStrobe released (instruction ends) -> the next Busy sample
              starts, in the wait loop (T_rise + T_send must fit in it)

Minimum over 100 strobes each. The pins are sampled somewhere inside the
reading instruction, so treat these as instruction boundaries, +/- 1 cycle.

Usage: python firmware/test/measure_delays.py [build/usb2lt48.hex]
Prints one line: strobe_low=N back_data=N back_mux=N send=N (cycles, 83.3 ns each)
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim8051 import load_hex, CPU, process_packet               # noqa: E402
from sim_hw import Hardware                                     # noqa: E402

PIN_BUSY_BIT = 0xB7         # IOD.7
PIN_BACKMUX_BIT = 0x83      # IOA.3
ACC_7 = 0xE7
IOD = 0xB0
NOT_COMMAND = 1
NIBBLES_NONE, NIBBLES_BOTH = 0, 3
FINAL_WAIT, ARRAY_READ = 1, 7
STROBES = 100


def run(code, schedule, nibbles):
    cpu = CPU(code)
    hw = Hardware()
    hw.attach(cpu)
    hw.busy_us = 3.0
    assert process_packet(cpu, bytes([0x31, 1, 0x03, 0x00]))[0] == 0   # enter, DRIVER_POWER
    marks = {"low": [], "high": [], "busy_low_seen": [], "iod_reads": [], "backmux_low": [],
             "busy_samples": []}
    step = cpu.step
    last_iod = [None]

    def traced(pc):
        op, b1 = cpu.code[pc], cpu.code[pc + 1]
        start = cpu.cycles
        nstrobe_before = hw.out["nstrobe"]
        next_pc = step(pc)
        end = cpu.cycles
        if op == 0x30 and b1 == PIN_BUSY_BIT:                           # jnb Busy
            marks["busy_samples"].append(start)
            if next_pc != pc + 3:                                       # taken: low
                marks["busy_low_seen"].append(start)
        if op == 0xE5 and b1 == IOD:                                    # mov A,IOD
            marks["iod_reads"].append(start)
            marks["busy_samples"].append(start)
            last_iod[0] = start
        if op == 0x30 and b1 == ACC_7 and next_pc != pc + 3:            # jnb ACC.7 taken:
            marks["busy_low_seen"].append(last_iod[0])                  # that read saw Busy low
        if op == 0xC2 and b1 == PIN_BACKMUX_BIT:                        # clr BackMux
            marks["backmux_low"].append(end)
        if nstrobe_before and not hw.out["nstrobe"]:
            marks["low"].append(end)
        if not nstrobe_before and hw.out["nstrobe"]:
            marks["high"].append(end)
        return next_pc
    cpu.step = traced
    op = (NOT_COMMAND << 6) | (nibbles << 4) | schedule
    out = [(i * 37) & 0xFE for i in range(STROBES)]
    got = process_packet(cpu, bytes([op, 2, 1 + STROBES, STROBES] + out))
    assert got[0] == 0, "ReturnCode %02X" % got[0]
    return marks, hw.violations


def after(t, times):
    """The first time in the list at or after t."""
    later = [x for x in times if x >= t]
    return later[0] if later else None


def measure(hex_path):
    code = load_hex(hex_path)
    m, _ = run(code, FINAL_WAIT, NIBBLES_NONE)
    widths = [after(t, m["high"]) - t for t in m["low"] if after(t, m["high"]) is not None]
    strobe_low = min(widths)
    send = min(after(t, m["busy_samples"]) - t for t in m["high"]
               if after(t, m["busy_samples"]) is not None)
    m, _ = run(code, ARRAY_READ, NIBBLES_BOTH)
    back_data = min(after(t, m["iod_reads"]) - t for t in m["busy_low_seen"]
                    if after(t, m["iod_reads"]) is not None)
    back_mux = min(after(t, m["iod_reads"]) - t for t in m["backmux_low"]
                   if after(t, m["iod_reads"]) is not None)
    return strobe_low, back_data, back_mux, send


if __name__ == "__main__":
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join("build", "usb2lt48.hex")
    s, d, x, w = measure(path)
    print("strobe_low=%d back_data=%d back_mux=%d send=%d" % (s, d, x, w))
