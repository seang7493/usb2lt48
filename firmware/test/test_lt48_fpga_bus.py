"""Emulator tests for the LT48-side FPGA bus handlers
(firmware/lt48_test/lt48_fpga_bus.a51), before they run on the real LT48.

The model: the FPGA at external address F000h; every write is recorded,
a read answers a byte derived from the last write (so the test can tell
which write a reply belongs to). Any other external address is an error.
Checked: the order of writes and reads, the replies in internal RAM, the
count limit, Rounds as a 16-bit count, and that every register is
restored. Not the timing: the emulator counts FX2 cycles, not the
80C32's (the scope measures that on the LT48).

Run from the repository root after tools\\build_firmware.cmd:
    python firmware\\test\\test_lt48_fpga_bus.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
import sim8051                                                     # noqa: E402

HEX = os.path.join("build", "lt48_fpga_bus.hex")
SEQUENCE, TOGGLE = 0x4300, 0x4400
FPGA_DATA = 0xF000
PSW, SP_START = 0xD0, 0x30
TOGGLE_A, LAST_HANDLER, SEQ_ADDRESS = 0x50, 0x55, 0x56
SEQ_COUNT, SEQ_BYTES, SEQ_REPLIES, SEQ_MAX = 0x57, 0x58, 0x68, 16

failures = 0


def reply_for(b):
    return (b ^ 0x5A) & 0xFF


class LT48(sim8051.CPU):
    def __init__(self, code):
        super().__init__(code)
        self.sp = SP_START + 2          # the interpreter's return address
        self.ops = []                   # ("W", byte, cycle) / ("R", byte, cycle)
        self.last = 0xEE
        self.addresses = set()

    def movx_read_dptr(self):
        if not FPGA_DATA <= self.dptr <= FPGA_DATA + 0x3F:
            raise Exception("movx read from %04X" % self.dptr)
        v = reply_for(self.last)
        self.ops.append(("R", v, self.cycles))
        self.addresses.add(self.dptr)
        return v

    def movx_write_dptr(self, v):
        if not FPGA_DATA <= self.dptr <= FPGA_DATA + 0x3F:
            raise Exception("movx write to %04X" % self.dptr)
        self.last = v
        self.ops.append(("W", v, self.cycles))
        self.addresses.add(self.dptr)


def run(entry, setup):
    cpu = LT48(sim8051.load_hex(HEX))
    for n in range(8):
        cpu.iram[n] = 0x10 + n
    cpu.A, cpu.iram[0xF0], cpu.dptr, cpu.iram[PSW] = 0x5A, 0xA5, 0x1234, 0x00
    for a in range(0x50, 0x80):
        cpu.iram[a] = 0xCC              # stale values from an earlier run
    setup(cpu)
    sp = cpu.sp
    cpu.call(entry)
    regs_ok = ([cpu.iram[n] for n in range(8)] == [0x10 + n for n in range(8)]
               and cpu.A == 0x5A and cpu.iram[0xF0] == 0xA5 and cpu.dptr == 0x1234
               and cpu.iram[PSW] & 0x18 == 0 and cpu.sp == sp)
    return cpu, regs_ok


def check(name, ok, detail=""):
    global failures
    print("%s  %s%s" % ("PASS" if ok else "FAIL", name, ("  " + detail) if detail and not ok else ""))
    if not ok:
        failures += 1


def sequence(data, count=None, offset=0):
    def setup(cpu):
        cpu.iram[SEQ_ADDRESS] = offset
        cpu.iram[SEQ_COUNT] = len(data) if count is None else count
        for i, b in enumerate(data):
            cpu.iram[SEQ_BYTES + i] = b
    return run(SEQUENCE, setup)


def toggle(a, b, c, rounds):
    def setup(cpu):
        cpu.iram[TOGGLE_A:TOGGLE_A + 5] = bytes([a, b, c, rounds & 0xFF, rounds >> 8])
    return run(TOGGLE, setup)


def main():
    if not os.path.exists(HEX):
        print("%s missing: run tools\\build_firmware.cmd first" % HEX)
        return 1

    data = [0x00, 0xD0, 0x04, 0x01, 0x02, 0x03, 0x05, 0x06, 0x07, 0xD0, 0x01, 0x00, 0xD0, 0x04, 0x05, 0xD0]
    cpu, regs = sequence(data)
    want = []
    for b in data:
        want += [("W", b), ("R", reply_for(b))]
    got = [(k, v) for k, v, _ in cpu.ops]
    check("sequence of 16: write, then read, per byte", got == want, "%r" % got[:6])
    check("sequence: replies in 68h..77h",
          list(cpu.iram[SEQ_REPLIES:SEQ_REPLIES + 16]) == [reply_for(b) for b in data])
    check("sequence: 55h = 73h, registers restored", cpu.iram[LAST_HANDLER] == 0x73 and regs)

    check("sequence: offset 0 uses F000h only", cpu.addresses == {FPGA_DATA})
    for offset, want_addr in ((0x01, 0xF001), (0x3F, 0xF03F), (0x40, 0xF000), (0xFF, 0xF03F)):
        cpu, regs = sequence([0x01, 0x02], offset=offset)
        check("sequence: offset %02Xh uses %04Xh" % (offset, want_addr),
              cpu.addresses == {want_addr} and len(cpu.ops) == 4 and regs and cpu.iram[LAST_HANDLER] == 0x73,
              "%r" % sorted(cpu.addresses))

    cpu, regs = sequence(list(range(20)), count=20)
    check("sequence: count 20 limited to 16", len(cpu.ops) == 32 and cpu.iram[SEQ_REPLIES + 16] == 0xCC)

    cpu, regs = sequence([], count=0)
    check("sequence: count 0 touches nothing", cpu.ops == [] and cpu.iram[LAST_HANDLER] == 0x73 and regs)

    for rounds in (1, 2, 255, 256, 257, 511, 512, 3000):
        cpu, regs = toggle(0x01, 0x00, 0xD0, rounds)
        ws = [v for k, v, _ in cpu.ops if k == "W"]
        reads = [1 for k, _, _ in cpu.ops if k == "R"]
        ok = ws == [0x01, 0x00, 0xD0] * rounds and not reads and regs and cpu.iram[LAST_HANDLER] == 0x74
        check("toggle %d rounds" % rounds, ok, "%d writes" % len(ws))

    cpu, regs = toggle(0x01, 0x00, 0xD0, 0)
    check("toggle 0 rounds touches nothing", cpu.ops == [] and regs and cpu.iram[LAST_HANDLER] == 0x74)

    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
