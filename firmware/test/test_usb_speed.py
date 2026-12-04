"""Emulator test of firmware/usb_speed/usb_speed.a51.

Usage:  python firmware\\test\\test_usb_speed.py   (after tools\\build_firmware.cmd)
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sim8051                                                      # noqa: E402

HOOK, ENTRY, WANTED = 0x0036, 0x2800, 0x2803
USBIRQ, CT1 = 0xE65D, 0xE6FB
CONFIGURATION, HIGH_SPEED_BIT = 0x21, 0x18
CT1_BEFORE, USBCS_BEFORE = 0x41, 0x82


class FX2(sim8051.CPU):
    """Records every register write and delay, in order."""

    def __init__(self, code):
        super().__init__(code)
        self.regs = {sim8051.USBCS: USBCS_BEFORE, CT1: CT1_BEFORE}
        self.log = []

    def movx_read_dptr(self):
        return self.regs[self.dptr] if self.dptr in self.regs else self.code[self.dptr]

    def movx_write_dptr(self, v):
        self.log.append((self.dptr, v))
        if self.dptr in self.regs:
            self.regs[self.dptr] = v

    def step(self, pc):
        if pc == self.delay_at:                 # not simulated: 1.5 s is slow
            self.log.append(("delay", self.iram[5]))
            lo_hi = self.pop(), self.pop()
            return (lo_hi[0] << 8) | lo_hi[1]
        return super().step(pc)


def run(wanted):
    base = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "usb_speed")
    cpu = FX2(sim8051.load_hex(base + ".hex"))
    cpu.delay_at = sim8051.load_symbols(base + ".lst")["DELAY"]
    cpu.code[WANTED] = wanted
    cpu.iram[CONFIGURATION] = 1
    cpu.set_bit(HIGH_SPEED_BIT, 1)
    cpu.call(ENTRY)
    return cpu


failures = 0
for wanted, ct1 in ((1, CT1_BEFORE | 0x02), (0, CT1_BEFORE & ~0x02)):
    cpu = run(wanted)
    expected = [(HOOK, 0x22), ("delay", 6), (sim8051.USBCS, USBCS_BEFORE | 0x08), ("delay", 92),
                (CT1, ct1), (USBIRQ, 0xFF), (sim8051.USBCS, USBCS_BEFORE)]
    ok = (cpu.log == expected and cpu.iram[CONFIGURATION] == 0 and cpu.bit(HIGH_SPEED_BIT) == 0
          and cpu.sp == 0x7F)
    print("%s  %s speed" % ("OK    " if ok else "FAILED", "full" if wanted else "high"))
    if not ok:
        print("  got     ", cpu.log, "\n  expected", expected)
        failures += 1
sys.exit(1 if failures else 0)
