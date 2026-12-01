"""Pin-level model of the USB2LPT adapter's ports, the Driver Board and an
LT48, for the 8051 emulator (sim8051.py).

It follows the hardware description (docs/specs/USB2LPT Release 1.7
Hardware Description.md) and the LT48's parallel interface spec, at the
level the firmware can see: port A, B and D pins, the GPIF control outputs
CTL0..CTL2 that share pins with PA0, PA1 and PA3, the Driver Board's
detection resistor, power pin and nCommand latch, and an LT48 that takes a
byte at each strobe, stays busy for a while and then offers a reply byte
on the BackData nibbles.

Everything the firmware must never do is collected in self.hazards
(electrical: two outputs driving one pin, the Driver Board powered without
being there) and self.violations (timing at the LT48's connector: strobe
width, data setup and hold, Busy sampled too early, a strobe while Busy is
high). Tests check that both lists stay empty.

Times are in microseconds of emulated time (cpu.cycles / 12).
"""
import math

IOA, IOB, IOD = 0x80, 0x90, 0xB0
OEA, OEB, OED = 0xB2, 0xB3, 0xB5
PORTS = (IOA, IOB, IOD)
GPIFIDLECTL = 0xE6C2

# LT48 timings as the firmware must keep them, measured from the FX2's own
# pin changes: the parallel interface spec's limits (section 5.1), from
# the measurements with the 150 % margin, at 2 m, the longest cable
# supported (docs/notes/extension-notes.md, "Pin timing in FX2 cycles").
# Every edge counts from the moment the FX2 changes its pin (T_RISE and
# T_FALL 0); the slow rise through the pull-ups is in the limits.
T_RISE = 0.0        # the LT48 side's edges, counted from the FX2's
T_FALL = 0.0
T_STROBE = 0.25     # strobe width (3 cycles)
T_SETUP = 0.25      # data and nCommand before the release (3 cycles)
T_HOLD = 0.917      # data and nCommand after the release (11 cycles)
T_SEND = 0.917      # the first Busy sample after the release (11 cycles)
BUSY_RISE = 0.59    # Busy rises this long after the release (2 m, measured)
T_BACK = 0.0        # BackData valid when Busy falls (the CPLD loads both)
MUX_FALL = 0.068    # BackData valid this long after BackMux falls
MUX_RISE = 0.236    # ... and after it is released
T_RSTMIN = 5.3      # nReset: shortest low pulse the LT48 acts on
DETECT_TAU = 2.0    # 100K into ~20 pF on PD0
PD2_SETTLE = 1.83   # divider on PD2 after the FX2 releases nStrobe


class Hardware:
    def __init__(self, board="present", lt48_powered=True):
        self.board = board              # "present", "absent" or "shorted"
        self.lt48_powered = lt48_powered
        self.busy_us = 3.0              # how long the LT48 stays busy per byte
        self.response = lambda byte, command: byte ^ 0xFF if command else (byte + 1) & 0xFF
        self.hazards = []
        self.violations = []
        self.received = []              # (byte, nCommand level) per strobe at the LT48
        self.released_changes = []      # data or nCommand falling while nStrobe was released
        self.early_rises = []           # data bits released (going high) while nStrobe was released
        self.early_command_rises = []   # nCommand released (going high) while nStrobe was released
        self.at = []                    # (time, function): things that happen later
        self.power_ons = 0              # times PD1 started powering the board
        self.power_offs = 0
        self.checks = 0                 # PD0 pulses of the monitoring
        self.leds_taken_bit = None      # bit address of the extension's LEDS_TAKEN
        # Stock firmware port state (USB2LPT rev. 3+ with the open-collector
        # emulation on, as on the development adapter)
        self.latch = {IOA: 0x24, IOB: 0x00, IOD: 0x00}
        self.oe_reset = {OEA: 0xB0, OEB: 0xFF, OED: 0x07}
        self.idlectl = 0x73
        self.t = 0.0
        self.out = None                 # FX2-side line levels after the last instruction
        self.edges = []                 # pending nStrobe edges: (time at FX2, level)
        self.release_time = -1e9        # FX2 released nStrobe
        self.data_changed = -1e9
        self.command_changed = -1e9
        self.backmux_changed = -1e9
        self.lt_strobe_low = None       # when the LT48 saw nStrobe go low
        self.lt_strobe_level = 1
        self.lt_rise = -1e9             # when the LT48 last saw nStrobe rise
        self.busy_from = self.busy_until = -1e9
        self.reply = 0xA5               # the LT48's reply register
        self.reply_before = 0xA5        # ... while it is busy with a new byte
        self.next_reply = 0xA5
        self.pd0_v = 0.0
        self.pd0_t = 0.0
        self.powered_since = None
        # nReset (parallel spec 5.3; as measured on the LT48): a low pulse
        # of at least T_RSTMIN resets the peripherals (Busy cleared), which
        # then ignore strobes for periph_us; pulses in that time change
        # nothing. mcu_reset(n) says whether the n-th effective pulse also
        # resets the MCU, which is then busy until boot_us after the pulse:
        # a strobe in that time keeps Busy high until then.
        self.mcu_reset = lambda n: True
        self.periph_us = 37000.0
        self.boot_us = 326000.0
        self.periph_until = -1e9
        self.reset_pulses = 0
        self.mcu_resets = 0
        self.reset_low_at = None
        self.boot_until = -1e9
        self.lost_strobes = 0
        # Soft reset (LABTOOL_OP_50, AA, 55; parallel spec 7): the bootstrap
        # runs again, and the next strobe keeps Busy high until it is done.
        self.soft_reset_works = True
        self.sreset_us = 240000.0
        self.soft_resets = 0

    def attach(self, cpu):
        cpu.hw = self
        for reg, v in self.oe_reset.items():
            cpu.iram[reg] = v
        self.out = self.lines(cpu)

    # ---- FX2 side ---------------------------------------------------------
    def lines(self, cpu):
        """Levels the FX2 puts on its side of the connector."""
        I = cpu.iram
        oea, latch_a = I[OEA], self.latch[IOA]
        ctl_oe, ctl_lv = (self.idlectl >> 4) & 7, self.idlectl & 7

        def line(pa, ctl):
            pa_drives = (oea >> pa) & 1
            ctl_drives = ctl is not None and (ctl_oe >> ctl) & 1
            if pa_drives and ctl_drives:
                self.hazard("PA%d and CTL%d both drive the same pin" % (pa, ctl))
            if pa_drives:
                return (latch_a >> pa) & 1
            if ctl_drives:
                return (ctl_lv >> ctl) & 1
            return 1                    # pull-up
        oeb, oed, latch_d = I[OEB], I[OED], self.latch[IOD]
        if self.leds_taken_bit is not None and cpu.bit(self.leds_taken_bit) and oea & latch_a & 0x30:
            self.hazard("an LED pin drives high while the extension has the LEDs")
        return {
            "nstrobe": line(0, 0), "nreset": line(1, 1),
            "ncommand": line(2, None), "backmux": line(3, 2),
            "data": (self.latch[IOB] & oeb) | (~oeb & 0xFF),
            "power": (oed >> 1) & 1 and (latch_d >> 1) & 1,
            "pd0_driven": oed & 1, "pd0_level": latch_d & 1,
            "leds_high": oea & latch_a & 0x30,
        }

    def board_powered(self):
        return self.board == "present" and self.out["power"]

    def hazard(self, what):
        if what not in self.hazards:
            self.hazards.append(what)

    def violation(self, what):
        self.violations.append("%.2f us: %s" % (self.t, what))

    # ---- called by the CPU around every instruction -----------------------
    def before(self, cpu, reads_busy):
        self.t = cpu.cycles / 12
        for event in [e for e in self.at if e[0] <= self.t]:
            self.at.remove(event)
            event[1]()
        self.advance()
        if reads_busy and self.board_powered() and self.t - self.release_time < T_RISE + T_SEND:
            self.violation("Busy sampled %.2f us after nStrobe was released"
                           % (self.t - self.release_time))

    def after(self, cpu):
        new = self.lines(cpu)
        old, self.out = self.out, new
        t = cpu.cycles / 12
        if new["nstrobe"] != old["nstrobe"]:
            self.edges.append((t, new["nstrobe"]))
            if new["nstrobe"]:
                self.release_time = t
        if new["data"] != old["data"]:
            self.data_changed = t
            if new["nstrobe"] and self.board_powered() and old["data"] & ~new["data"]:
                self.released_changes.append((t, "data falling"))
            if new["nstrobe"] and self.board_powered() and new["data"] & ~old["data"]:
                self.early_rises.append((t, new["data"] & ~old["data"]))
            if self.board_powered() and t + T_FALL < self.release_time + T_RISE + T_HOLD:
                self.violation("data changed %.2f us after nStrobe was released"
                               % (t - self.release_time))
        if new["ncommand"] != old["ncommand"]:
            # The Driver Board's latch passes nCommand on only while Busy is
            # low, so with it T_hold applies to nCommand (parallel spec 5.2).
            self.command_changed = t
            if new["nstrobe"] and self.board_powered():
                if new["ncommand"]:
                    self.early_command_rises.append(t)
                else:
                    self.released_changes.append((t, "nCommand falling"))
            if self.board_powered() and t + T_FALL < self.release_time + T_RISE + T_HOLD:
                self.violation("nCommand changed %.2f us after nStrobe was released"
                               % (t - self.release_time))
        if new["backmux"] != old["backmux"]:
            self.backmux_changed = t
        if new["nreset"] != old["nreset"]:
            if not new["nreset"]:
                self.reset_low_at = t + T_FALL
            elif self.reset_low_at is not None:
                self.reset_pulse(self.reset_low_at, t + T_RISE)
        if new["pd0_driven"] and not new["pd0_level"] and not old["pd0_driven"]:
            self.checks += 1
        if not new["power"] and old["power"]:
            self.power_offs += 1
        if new["power"] and not old["power"]:
            self.power_ons += 1
            self.powered_since = t
            if self.board != "present":
                self.hazard("PD1 driven high with no Driver Board (%s)" % self.board)
        if not new["power"]:
            self.powered_since = None

    # ---- the far side -----------------------------------------------------
    def reset_pulse(self, low, high):
        """An nReset low pulse at the LT48 from low to high (us)."""
        if not (self.board_powered() and self.lt48_powered):
            return
        if high - low < T_RSTMIN:
            self.violation("nReset low for only %.2f us" % (high - low))
            return
        if high < self.periph_until:
            return                                      # still in reset
        self.reset_pulses += 1
        self.busy_from = self.busy_until = -1e9         # peripheral reset
        self.periph_until = high + self.periph_us
        if self.mcu_reset(self.reset_pulses):
            self.mcu_resets += 1
            self.boot_until = high + self.boot_us

    def advance(self):
        """Let the LT48 see the nStrobe edges that have reached it by now."""
        while self.edges:
            t_fx2, level = self.edges[0]
            t_lt = t_fx2 + (T_RISE if level else T_FALL)
            if t_lt > self.t:
                break
            self.edges.pop(0)
            if not (self.board_powered() and self.lt48_powered):
                continue
            if not level:
                self.lt_strobe_low = t_lt
                self.lt_strobe_level = 0
                continue
            self.lt_strobe_level = 1
            self.lt_rise = t_lt
            if self.lt_strobe_low is not None and t_lt - self.lt_strobe_low < T_STROBE:
                self.violation("strobe only %.2f us wide" % (t_lt - self.lt_strobe_low))
            if t_lt - self.data_changed < T_RISE + T_SETUP:
                self.violation("data changed %.2f us before the strobe's rising edge"
                               % (t_lt - self.data_changed))
            if t_lt - self.command_changed < T_RISE + T_SETUP:
                self.violation("nCommand changed %.2f us before the strobe's rising edge"
                               % (t_lt - self.command_changed))
            if t_lt < self.periph_until:
                self.lost_strobes += 1                  # peripherals in reset
                continue
            if self.busy_from <= t_lt < self.busy_until:
                self.violation("strobe while Busy is high")
            if t_lt >= self.busy_until:
                self.reply = self.next_reply
            byte, command = self.out["data"], 0 if self.out["ncommand"] else 1
            self.received.append((byte, self.out["ncommand"]))
            self.busy_from = t_lt + BUSY_RISE
            self.busy_until = max(self.busy_from + self.busy_us, self.boot_until)
            self.reply_before = self.reply
            self.next_reply = self.response(byte, command)
            if (self.soft_reset_works
                    and self.received[-3:] == [(0x50, 0), (0xAA, 1), (0x55, 1)]):
                self.soft_resets += 1
                self.boot_until = self.busy_until + self.sreset_us
        if self.t >= self.busy_until:
            self.reply = self.next_reply

        # PD0: 100K from the FX2's nStrobe, or held low by another device
        dt, self.pd0_t = self.t - self.pd0_t, self.t
        if self.out["pd0_driven"]:
            self.pd0_v = 3.3 * self.out["pd0_level"]
        elif self.board == "present":
            target = 3.3 * self.out["nstrobe"]
            self.pd0_v += (target - self.pd0_v) * (1 - math.exp(-dt / DETECT_TAU))
        elif self.board == "shorted":
            self.pd0_v = 0.0

    def busy(self):
        return self.lt48_powered and self.busy_from <= self.t < self.busy_until

    def back_nibble(self):
        """BackData 4..1 as the FX2 sees them; the complement while not valid."""
        if not self.lt48_powered:
            return 0
        if self.board_powered():
            backmux = self.out["backmux"]
            settle = MUX_RISE if backmux else MUX_FALL
        else:
            backmux, settle = 1, 0      # unpowered open collectors: pulled high
        reply = self.reply if self.t >= self.busy_until else self.reply_before
        # Measured on the LT48: BackMux (pin 17) high selects bits 3..0
        nibble = reply & 0xF if backmux else (reply >> 4) & 0xF
        valid = (self.t - self.backmux_changed >= settle
                 and self.t - self.busy_until >= T_BACK and not self.busy())
        return nibble if valid else nibble ^ 0xF

    def pins(self, port):
        """What the FX2 reads on a port's pins that are inputs."""
        if port == IOA:
            o = self.out
            return (0xF0 | o["backmux"] << 3 | o["ncommand"] << 2
                    | o["nreset"] << 1 | o["nstrobe"])
        if port == IOB:
            return self.out["data"]
        # Port D
        pd0 = 1 if self.pd0_v > 1.6 else 0
        if self.board == "present" and self.lt48_powered:
            if self.board_powered():
                low = self.lt_strobe_level == 0 or self.t - self.lt_rise < PD2_SETTLE
                pd2 = 0 if low else 1
            else:
                pd2 = 1
        else:
            pd2 = 0
        return (pd0 | pd2 << 2 | self.back_nibble() << 3 | (1 if self.busy() else 0) << 7)

    def view(self, cpu, port):
        """The port register as an instruction reading the pins sees it."""
        oe = cpu.iram[{IOA: OEA, IOB: OEB, IOD: OED}[port]]
        return (self.latch[port] & oe) | (self.pins(port) & ~oe & 0xFF)
