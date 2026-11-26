"""Emulator tests for the LT48's own timing-test handlers
(firmware/lt48_test/lt48_timing.a51), before they run on the real LT48.

The model of the LT48's parallel port: the PC's strobes arrive one after
the other, each a few instructions after the previous byte was taken or
answered; nBusy (P3.2) is low while a byte waits; reading or writing C800h
takes it. Checked: the results in internal RAM 70h..7Eh, the replies, the
timeout when strobes stop coming, and that every register is restored.

Run from the repository root after tools\\build_firmware.cmd:
    python firmware\\test\\test_lt48_timing.py
"""
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
import sim8051                                                     # noqa: E402

HEX = os.path.join("build", "lt48_timing.hex")
RECEIVE_CHECK, SEND_CHECK = 0x4100, 0x4200
PORT_DATA = 0xC800
P3, NBUSY_MASK = 0xB0, 0x04
PSW, SP_START = 0xD0, 0x30
RESULTS = 0x70
ST_DONE, ST_PARAM_TIMEOUT, ST_STROBE_TIMEOUT = 1, 2, 3

failures = 0


class LT48(sim8051.CPU):
    """The LT48's MCU with its parallel port: strobes is the list of bytes
    the PC will send; each arrives `gap` instructions after the previous
    one was taken or answered."""

    def __init__(self, code, strobes, gap=3):
        super().__init__(code)
        self.sp = SP_START + 2          # the interpreter's return address
        self.strobes = list(strobes)
        self.gap = gap
        self.countdown = gap
        self.pending = None             # the byte waiting, or None
        self.taken = []                 # bytes read from C800h
        self.replies = []               # bytes written to C800h
        self.stray = 0                  # C800h accesses with nothing waiting
        self.steps = 0

    def step(self, pc):
        if self.pending is None and self.strobes:
            self.countdown -= 1
            if self.countdown <= 0:
                self.pending = self.strobes.pop(0)
        if self.pending is None:
            self.iram[P3] |= NBUSY_MASK
        else:
            self.iram[P3] &= ~NBUSY_MASK & 0xFF
        self.steps += 1
        return super().step(pc)

    def take(self):
        if self.pending is None:
            self.stray += 1
        self.pending = None
        self.countdown = self.gap

    def movx_read_dptr(self):
        if self.dptr != PORT_DATA:
            raise Exception("movx read from %04X" % self.dptr)
        b = self.pending if self.pending is not None else 0xEE
        self.take()
        self.taken.append(b)
        return b

    def movx_write_dptr(self, v):
        if self.dptr != PORT_DATA:
            raise Exception("movx write to %04X" % self.dptr)
        self.take()
        self.replies.append(v)


def written_addresses(path):
    """Every address the Intel HEX file writes; overlapping code would show
    as an address written twice."""
    seen = []
    for line in open(path):
        line = line.strip()
        if line.startswith(':'):
            b = bytes.fromhex(line[1:])
            if b[3] == 0:
                a = (b[1] << 8) | b[2]
                seen.extend(range(a, a + b[0]))
    if len(seen) != len(set(seen)):
        raise Exception("overlapping code in %s" % path)
    return set(seen)


def pattern(first, xor, add, n):
    out, b = [], first
    for _ in range(n):
        out.append(b)
        b = ((b ^ xor) + add) & 0xFF
    return out


def params(count, first, xor, add):
    return [count & 0xFF, count >> 8, first, xor, add]


def results(cpu):
    r = cpu.iram[RESULTS:RESULTS + 15]
    return {
        "handled": r[0] | r[1] << 8, "mismatches": r[2] | r[3] << 8,
        "first_index": r[4] | r[5] << 8, "first_got": r[6], "first_wanted": r[7],
        "status": r[8], "handler": r[9], "count": r[10] | r[11] << 8,
        "first": r[12], "xor": r[13], "add": r[14],
    }


def run(entry, strobes, gap=3):
    cpu = LT48(sim8051.load_hex(HEX), strobes, gap)
    # registers the interpreter might hold: all must come back unchanged
    for n in range(8):
        cpu.iram[n] = 0x10 + n
    cpu.A, cpu.iram[0xF0], cpu.dptr, cpu.iram[PSW] = 0x5A, 0xA5, 0x1234, 0x00
    for a in range(RESULTS, RESULTS + 15):
        cpu.iram[a] = 0xCC              # stale results from an earlier run
    sp = cpu.sp
    cpu.call(entry)
    regs_ok = ([cpu.iram[n] for n in range(8)] == [0x10 + n for n in range(8)]
               and cpu.A == 0x5A and cpu.iram[0xF0] == 0xA5 and cpu.dptr == 0x1234
               and cpu.sp == sp)
    return cpu, results(cpu), regs_ok


def check(name, ok, detail=""):
    global failures
    print("%s  %s%s" % ("PASS" if ok else "FAIL", name, ("  " + detail) if detail and not ok else ""))
    if not ok:
        failures += 1


def expect(name, cpu, r, regs_ok, **want):
    bad = ["%s=%r (want %r)" % (k, r[k], v) for k, v in want.items() if r[k] != v]
    if not regs_ok:
        bad.append("registers not restored")
    if cpu.stray:
        bad.append("%d C800h accesses without a strobe" % cpu.stray)
    check(name, not bad, "; ".join(bad))


def main():
    if not os.path.exists(HEX):
        print("%s missing: run tools\\build_firmware.cmd first" % HEX)
        return 1
    written = written_addresses(HEX)
    check("code only in the soft-opcode buffers 4100h..42FFh (LABTOOL_OP_71, 72)",
          written and min(written) == RECEIVE_CHECK and max(written) <= 0x42FF,
          "%04X..%04X" % (min(written), max(written)))
    check("the receive check ends before the send check",
          max(a for a in written if a < SEND_CHECK) < SEND_CHECK and SEND_CHECK in written)

    # Receive check: every byte as expected
    data = pattern(0x00, 0xFF, 0x00, 300)
    cpu, r, regs = run(RECEIVE_CHECK, params(300, 0x00, 0xFF, 0x00) + data)
    expect("receive 300 bytes 00/FF", cpu, r, regs, status=ST_DONE, handled=300, mismatches=0,
           first_index=0xFFFF, handler=0x71, count=300, first=0, xor=0xFF, add=0)

    data = pattern(0x0F, 0xFF, 0x11, 1000)
    cpu, r, regs = run(RECEIVE_CHECK, params(1000, 0x0F, 0xFF, 0x11) + data, gap=1)
    expect("receive 1000 bytes, xor and add, no gap", cpu, r, regs, status=ST_DONE, handled=1000,
           mismatches=0, first_index=0xFFFF)

    # Receive check: damaged bytes
    data = pattern(0x55, 0xFF, 0x00, 100)
    want10, want50 = data[10], data[50]
    data[10] ^= 0x08
    data[50] ^= 0x80
    cpu, r, regs = run(RECEIVE_CHECK, params(100, 0x55, 0xFF, 0x00) + data)
    expect("receive with two damaged bytes", cpu, r, regs, status=ST_DONE, handled=100, mismatches=2,
           first_index=10, first_got=want10 ^ 0x08, first_wanted=want10)
    del want50

    # Receive check: missed strobes end in the timeout
    data = pattern(0x00, 0xFF, 0x00, 60)
    cpu, r, regs = run(RECEIVE_CHECK, params(100, 0x00, 0xFF, 0x00) + data)
    expect("receive, 40 strobes missing: timeout", cpu, r, regs, status=ST_STROBE_TIMEOUT,
           handled=60, mismatches=0)
    polls = cpu.steps
    check("timeout after at least 2 x 65536 polls", polls > 2 * 65536 * 2, "%d steps" % polls)

    # A timeout in the parameters
    cpu, r, regs = run(RECEIVE_CHECK, [0x10, 0x00, 0x00])
    expect("receive, parameters missing: timeout", cpu, r, regs, status=ST_PARAM_TIMEOUT, handled=0)

    # Count 0: nothing after the parameters
    cpu, r, regs = run(RECEIVE_CHECK, params(0, 0x12, 0, 0))
    expect("receive, count 0", cpu, r, regs, status=ST_DONE, handled=0, first_index=0xFFFF)
    check("receive, count 0: no byte taken after the parameters", len(cpu.taken) == 5)

    # Send check: the replies are the pattern
    want = pattern(0x0F, 0xFF, 0x00, 300)
    cpu, r, regs = run(SEND_CHECK, params(300, 0x0F, 0xFF, 0x00) + [0xD0] * 300)
    expect("send 300 bytes 0F/F0", cpu, r, regs, status=ST_DONE, handled=300, mismatches=0,
           handler=0x72)
    check("send: replies are the pattern", cpu.replies == want,
          "first replies %s" % cpu.replies[:6])
    check("send: no byte taken after the parameters", len(cpu.taken) == 5)

    want = pattern(0x5A, 0xFF, 0x01, 513)
    cpu, r, regs = run(SEND_CHECK, params(513, 0x5A, 0xFF, 0x01) + [0xD0] * 513, gap=1)
    expect("send 513 bytes, xor and add", cpu, r, regs, status=ST_DONE, handled=513)
    check("send: replies with add", cpu.replies == want)

    cpu, r, regs = run(SEND_CHECK, params(50, 0x3C, 0xFF, 0x00) + [0xD0] * 20)
    expect("send, 30 strobes missing: timeout", cpu, r, regs, status=ST_STROBE_TIMEOUT, handled=20)

    print("\n%s" % ("ALL PASS" if not failures else "%d FAILED" % failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
