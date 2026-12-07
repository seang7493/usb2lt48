"""Tests for the firmware extension, run on the PC with the 8051 emulator.

Usage: python firmware/test/test_extension.py [build/usb2lt48.hex]
The listing (same name, .lst) must sit next to the HEX file: the tests read
the addresses of the extension's variables from its symbol table.

Each group starts from a fresh CPU (internal RAM cleared, as after power-up)
and runs its packets in order, so state carries over within a group.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim8051 import load_hex, load_symbols, CPU, process_packet, STOCK_READ_VALUE
from sim8051 import TMOD, CKCON, CKCON_T0M, TR0_BIT, main_loop_pass
from sim_hw import Hardware, IOA, IOB, IOD, OEA, OEB, OED

hex_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join("build", "usb2lt48.hex")
code = load_hex(hex_path)
sym = load_symbols(os.path.splitext(hex_path)[0] + ".lst")

# ReturnCodes
SUCCESS, ASSERT_FAILED, BAD_OPCODE, BAD_PARAMETER, BAD_PACKING = 0, 1, 2, 3, 4
BUSY_TIMEOUT, BAD_MODE, NO_DRIVER_BOARD, LT48_UNPOWERED = 5, 6, 7, 8
EXTENSION_CORRUPT = 9
SEQUENCE_ERROR = 11

# Configuration opcodes; add A_BIT for a = 1
HOWFN, CHANGE_MODE, BUSY, IGNORE, PERIOD, COUNTER = 0x30, 0x31, 0x32, 0x33, 0x34, 0x35
LOOPBACK_BUSY = 0x36
A_BIT = 0x08

# ChangeOperatingMode flags
LEAVE, ENTER, POWER, LOOPBACK, RESYNC, CHECK = 0x00, 0x01, 0x02, 0x04, 0x08, 0x10
ENTER_LOOPBACK = ENTER | LOOPBACK

failures = 0
cpu = None
hw = None
pins_untouched = False


def check_hardware():
    """No electrical hazards or timing violations in the group just run; a
    group that stays out of the pin mode leaves the stock pin state alone."""
    if hw is None:
        return
    report(not hw.hazards, "no electrical hazards", "; ".join(hw.hazards))
    report(not hw.violations, "no timing violations at the LT48",
           "; ".join(hw.violations[:5]) + (" ..." if len(hw.violations) > 5 else ""))
    if pins_untouched:
        stock = Hardware()
        same = (hw.latch == stock.latch and hw.idlectl == stock.idlectl
                and all(cpu.iram[r] == v for r, v in stock.oe_reset.items()))
        report(same, "pins untouched")


# The stock firmware's seven LED instructions (usb2lpt_stock.inc): address of
# the opcode, opcode, operand (IOA.4 = 84h for Led, IOA.5 = 85h for Led2).
STOCK_LED_INSTRUCTIONS = [
    (sym["LED_AT_1"], 0xD2, 0x84), (sym["LED_AT_2"], 0xB2, 0x84), (sym["LED_AT_3"], 0xC2, 0x84),
    (sym["LED2_AT_1"], 0x92, 0x85), (sym["LED_AT_4"], 0xC2, 0x84), (sym["LED2_AT_2"], 0xD2, 0x85),
    (sym["LED_AT_5"], 0xD2, 0x84)]


def led_operands():
    return [cpu.code[a + 1] for a, _, _ in STOCK_LED_INSTRUCTIONS]


def group(title, board="present", lt48_powered=True, touches_pins=False):
    """Start a group with a fresh CPU and a fresh Driver Board and LT48, and
    the stock firmware's LED instructions as in the known build (written
    again for every group, so a group that changes them does not affect the
    next)."""
    global cpu, hw, pins_untouched
    check_hardware()
    print("--", title)
    cpu = CPU(code)                # shares code: groups that damage it change it here
    for a, opcode_, operand in STOCK_LED_INSTRUCTIONS:
        cpu.code[a], cpu.code[a + 1] = opcode_, operand
    cpu.writable_code = {a + 1 for a, _, _ in STOCK_LED_INSTRUCTIONS}
    hw = Hardware(board, lt48_powered)
    hw.leds_taken_bit = sym["LEDS_TAKEN"]
    hw.attach(cpu)
    pins_untouched = not touches_pins


def report(ok, name, detail=""):
    global failures
    print("PASS" if ok else "FAIL", name, detail)
    if not ok:
        failures += 1


def hexlist(bytes_):
    return "[" + " ".join("%02X" % b for b in bytes_) + "]"


def first_sequence_number(pkt):
    """SequenceNumber of the first operation in the packet that the opcode "a" bit
    lets through (None if there is none)."""
    i = 0
    while i + 1 < len(pkt):
        op = pkt[i]
        if op < 0x20:                           # stock operation, one byte here
            i += 1
        elif op < 0x30:
            i += 2
        elif not var("mode_flags") & ENTER or (op & A_BIT) == var("expected_a"):
            return pkt[i + 1]
        elif op < 0x40:
            i += 4
        else:
            i += 3 + (pkt[i + 2] if i + 2 < len(pkt) else 0)
    return None


def continue_at(pkt):
    """The tests number their packets as they like: make the extension expect
    the packet's first SequenceNumber (the numbers must still count up inside
    the packet). The group "SequenceNumbers" tests the real thing."""
    seq = first_sequence_number(pkt)
    if seq is not None:
        cpu.iram[sym["EXPECTED_SEQ"]] = seq


def t(name, pkt, expected, any_start=True):
    """Send one packet and compare the whole reply."""
    if any_start:
        continue_at(pkt)
    got = process_packet(cpu, bytes(pkt))
    report(got == expected, name,
           hexlist(got) + ("" if got == expected else " expected " + hexlist(expected)))


def timed(name, pkt, expected, min_us, max_us):
    """Like t(), and check how long the extension took (emulated time)."""
    continue_at(pkt)
    start = cpu.cycles
    got = process_packet(cpu, bytes(pkt))
    us = (cpu.cycles - start) / 12
    ok = got == expected and min_us <= us <= max_us
    report(ok, name, hexlist(got) + " in %.0f us" % us
           + ("" if ok else ", expected " + hexlist(expected) + " in %d..%d us" % (min_us, max_us)))


def config(opcode, seq, value):
    return [opcode, seq, value & 0xFF, value >> 8]


# Data transfer opcodes: cc (Command Mode), nn (Receive Nibbles), rrr
NOT_COMMAND, ONE_COMMAND, ALL_COMMAND = 1, 2, 3
NIBBLES_NONE, NIBBLE_LOW, NIBBLE_HIGH, NIBBLES_BOTH = 0, 1, 2, 3
FINAL_SKIP, FINAL_WAIT, FINAL_TEST, FINAL_READ = 0, 1, 2, 3
OVERLAPPED_SKIP, OVERLAPPED_WAIT, ARRAY_TEST, ARRAY_READ = 4, 5, 6, 7


def opcode(schedule, nibbles=NIBBLES_BOTH, command=NOT_COMMAND, a=0):
    return (command << 6) | (nibbles << 4) | (A_BIT if a else 0) | schedule


def data(op, seq, strobes, out):
    """A data transfer request."""
    return [op, seq, 1 + len(out), strobes] + list(out)


def reply(rc, seq, strobes, in_bytes=()):
    """A data transfer reply."""
    return [rc, seq, 1 + len(in_bytes), strobes] + list(in_bytes)


def var(name, size=1):
    """Read a variable of the extension (little-endian)."""
    a = sym[name.upper()]
    return int.from_bytes(cpu.iram[a:a + size], "little")


def check_counter():
    """AssertionCheckCounter: the extension keeps the strobes left until the
    next test instead, as a djnz count (low, high; 0, 0 = none left)."""
    low, high = cpu.iram[sym["STROBES_LEFT"]], cpu.iram[sym["STROBES_LEFT"] + 1]
    left = low + 256 * (((high - 1) & 0xFF) if low else high)
    return var("check_period", 2) - left


def check(name, actual, expected):
    def show(v):
        return "%X" % v if isinstance(v, int) else str(v)
    report(actual == expected, name,
           "= " + show(actual) + ("" if actual == expected else ", expected " + show(expected)))


def check_defaults(when):
    check(when + ": BusyDurationTimeout default", var("busy_timeout", 4), 20000)
    check(when + ": AssertionCheckIgnoreBits default", var("ignore_bits"), 0xFE)
    check(when + ": AssertionCheckPeriod default", var("check_period", 2), 1)
    check(when + ": AssertionCheckCounter default", check_counter(), 0)
    check(when + ": last sent byte", var("last_sent_byte"), 0xFF)
    check(when + ": BusyDurationTimeout in steps", var("busy_timeout_steps", 4), 20000 // 16 + 1)
    check(when + ": LoopbackBusyDuration default", var("loopback_busy_steps", 2), 0)
    check(when + ": no simulated Busy pending", var("busy_pending"), 0)


# -----------------------------------------------------------------------------
group("SIMPLE_MODE (not in USB2LT48_MODE)")
t("HOWFN success", config(HOWFN, 1, 0x1234), [SUCCESS, 1])
t("HOWFN with a bit", config(HOWFN | A_BIT, 2, 0), [SUCCESS, 2])
t("ChangeMode leave while out of the mode", config(CHANGE_MODE, 3, LEAVE), [SUCCESS, 3])
t("LOOPBACK + DRIVER_POWER -> BAD_PARAMETER", config(CHANGE_MODE, 6, ENTER | POWER | LOOPBACK), [BAD_PARAMETER, 6])
t("DRIVER_POWER without bit 0 -> BAD_PARAMETER", config(CHANGE_MODE, 7, POWER), [BAD_PARAMETER, 7])
t("LOOPBACK without bit 0 -> BAD_PARAMETER", config(CHANGE_MODE, 8, LOOPBACK), [BAD_PARAMETER, 8])
t("reserved bit 5 -> BAD_PARAMETER", config(CHANGE_MODE, 9, ENTER_LOOPBACK | 0x20), [BAD_PARAMETER, 9])
t("reserved bit 15 -> BAD_PARAMETER", config(CHANGE_MODE, 10, ENTER_LOOPBACK | 0x8000), [BAD_PARAMETER, 10])
t("HOWFN then ChangeMode: bits 31..16 not zero -> BAD_PARAMETER",
  config(HOWFN, 11, 1) + config(CHANGE_MODE, 12, ENTER_LOOPBACK), [SUCCESS, 11, BAD_PARAMETER, 12])
check("still in SIMPLE_MODE", var("mode_flags"), 0)
t("HOWFN cleared by the next operation",
  config(HOWFN, 13, 1) + config(HOWFN, 14, 0) + config(CHANGE_MODE, 15, LEAVE), [SUCCESS, 13, SUCCESS, 14, SUCCESS, 15])
t("HOWFN cleared by a special function",
  config(HOWFN, 16, 1) + [0x21, 0xAA] + config(CHANGE_MODE, 17, LEAVE), [SUCCESS, 16, SUCCESS, 17])
t("config 32h -> BAD_MODE, rest discarded", config(BUSY, 18, 0) + config(HOWFN, 19, 0), [BAD_MODE, 18])
t("config 3Dh -> BAD_MODE", config(COUNTER | A_BIT, 20, 0), [BAD_MODE, 20])
t("config 36h (LoopbackBusyDuration) -> BAD_MODE", config(LOOPBACK_BUSY, 21, 0), [BAD_MODE, 21])
t("config 37h -> BAD_OPCODE", config(0x37, 21, 0), [BAD_OPCODE, 21])
t("config 3Fh -> BAD_OPCODE", config(0x3F, 22, 0), [BAD_OPCODE, 22])
t("special functions: no reply, carry on", [0x21, 1, 0x2F, 2, 0x24, 3] + config(HOWFN, 23, 0), [SUCCESS, 23])
t("stock operations mixed in", [0x10] + config(HOWFN, 24, 0) + [0x00, 0x55, 0x11], [STOCK_READ_VALUE, SUCCESS, 24, STOCK_READ_VALUE])
t("data transfer -> BAD_MODE, rest discarded", [0x40, 25, 1, 0] + config(HOWFN, 26, 0), [BAD_MODE, 25, 1, 0])
t("data transfer FFh -> BAD_MODE", [0xFF, 27, 5, 3, 1, 2, 3, 4], [BAD_MODE, 27, 1, 0])
t("truncated config (no SequenceNumber)", [0x30], [BAD_PACKING, 0])
t("truncated config (no parameter)", [0x30, 28], [BAD_PACKING, 28])
t("truncated config (one parameter byte)", [0x30, 29, 0], [BAD_PACKING, 29])
t("truncated data transfer (no SequenceNumber)", [0x40], [BAD_PACKING, 0, 1, 0])
t("truncated special function", config(HOWFN, 30, 0) + [0x22], [SUCCESS, 30])
pkt, exp = [], []
for i in range(70):
    pkt += config(HOWFN, i, 0)
    exp += [SUCCESS, i]
t("280-byte packet of 70 config operations", pkt, exp)
t("264 bytes of special functions, then config", [0x21, 0] * 130 + config(HOWFN, 99, 0), [SUCCESS, 99])
check("still in SIMPLE_MODE", var("mode_flags"), 0)

# -----------------------------------------------------------------------------
group("Entering and leaving loopback")
t("enter loopback", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])
check("mode flags", var("mode_flags"), ENTER_LOOPBACK)
check("expected a", var("expected_a"), 0)
check_defaults("after entering")
t("set all four values",
  config(BUSY, 2, 0x1111) + config(IGNORE, 3, 0xFF00) + config(PERIOD, 4, 7) + config(COUNTER, 5, 3),
  [SUCCESS, 2, SUCCESS, 3, SUCCESS, 4, SUCCESS, 5])
check("BusyDurationTimeout set", var("busy_timeout", 4), 0x1111)
check("AssertionCheckIgnoreBits set (low byte only)", var("ignore_bits"), 0x00)
check("AssertionCheckPeriod set", var("check_period", 2), 7)
check("AssertionCheckCounter set", check_counter(), 3)
t("re-enter: SUCCESS", config(CHANGE_MODE, 6, ENTER_LOOPBACK), [SUCCESS, 6])
check_defaults("after re-entering")
t("leave", config(CHANGE_MODE, 7, LEAVE), [SUCCESS, 7])
check("mode flags after leaving", var("mode_flags"), 0)
t("config after leaving -> BAD_MODE", config(BUSY, 8, 0), [BAD_MODE, 8])
t("enter with a = 1 (a not checked outside the mode)", config(CHANGE_MODE | A_BIT, 9, ENTER_LOOPBACK), [SUCCESS, 9])
check("expected a is 0 anyway", var("expected_a"), 0)
t("leave while in the mode, with HOWFN before it",
  config(HOWFN, 10, 0) + config(CHANGE_MODE, 11, LEAVE), [SUCCESS, 10, SUCCESS, 11])
t("leave again: does nothing, SUCCESS", config(CHANGE_MODE, 12, LEAVE), [SUCCESS, 12])

# -----------------------------------------------------------------------------
group("Configuration values in USB2LT48_MODE")
t("enter loopback", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])
t("BusyDurationTimeout with HOWFN: 32 bits",
  config(HOWFN, 2, 0xABCD) + config(BUSY, 3, 0x1234), [SUCCESS, 2, SUCCESS, 3])
check("BusyDurationTimeout", var("busy_timeout", 4), 0xABCD1234)
t("BusyDurationTimeout without HOWFN: high word 0", config(BUSY, 4, 0x5678), [SUCCESS, 4])
check("BusyDurationTimeout", var("busy_timeout", 4), 0x5678)
t("AssertionCheckPeriod 1000 resets the counter",
  config(COUNTER, 5, 1) + config(PERIOD, 6, 1000), [SUCCESS, 5, SUCCESS, 6])
check("counter reset", check_counter(), 0)
t("AssertionCheckCounter = period is allowed", config(COUNTER, 7, 1000), [SUCCESS, 7])
check("counter", check_counter(), 1000)
t("AssertionCheckCounter > period -> BAD_PARAMETER", config(COUNTER, 8, 1001), [BAD_PARAMETER, 8])
check("counter unchanged", check_counter(), 1000)
check("expected a toggled by the error", var("expected_a"), A_BIT)
t("AssertionCheckPeriod 0 -> BAD_PARAMETER", config(PERIOD | A_BIT, 9, 0), [BAD_PARAMETER, 9])
check("period unchanged", var("check_period", 2), 1000)
check("expected a toggled back", var("expected_a"), 0)
t("HOWFN before AssertionCheckPeriod -> BAD_PARAMETER",
  config(HOWFN, 10, 1) + config(PERIOD, 11, 5), [SUCCESS, 10, BAD_PARAMETER, 11])
t("HOWFN before AssertionCheckCounter -> BAD_PARAMETER",
  config(HOWFN | A_BIT, 12, 1) + config(COUNTER | A_BIT, 13, 0), [SUCCESS, 12, BAD_PARAMETER, 13])
t("HOWFN before AssertionCheckIgnoreBits -> BAD_PARAMETER",
  config(HOWFN, 14, 1) + config(IGNORE, 15, 0x00), [SUCCESS, 14, BAD_PARAMETER, 15])
check("ignore bits unchanged", var("ignore_bits"), 0xFE)
t("HOWFN 0 before AssertionCheckIgnoreBits is fine",
  config(HOWFN | A_BIT, 16, 0) + config(IGNORE | A_BIT, 17, 0xFFF0), [SUCCESS, 16, SUCCESS, 17])
check("ignore bits set", var("ignore_bits"), 0xF0)
t("AssertionCheckPeriod FFFFh", config(PERIOD | A_BIT, 18, 0xFFFF), [SUCCESS, 18])
t("AssertionCheckCounter FFFFh", config(COUNTER | A_BIT, 19, 0xFFFF), [SUCCESS, 19])
check("counter", check_counter(), 0xFFFF)
t("undefined option 3Fh -> BAD_OPCODE, rest discarded",
  config(0x3F, 20, 0) + config(HOWFN | A_BIT, 21, 0), [BAD_OPCODE, 20])
check("expected a toggled", var("expected_a"), 0)

# -----------------------------------------------------------------------------
group("The opcode \"a\" bit in USB2LT48_MODE")
t("enter loopback", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])
t("a = 1 config discarded without a reply, a = 0 one runs",
  config(BUSY | A_BIT, 2, 0x2222) + config(BUSY, 3, 0x3333), [SUCCESS, 3])
check("only the a = 0 value set", var("busy_timeout", 4), 0x3333)
t("a = 1 HOWFN and ChangeMode leave discarded",
  config(HOWFN | A_BIT, 4, 0) + config(CHANGE_MODE | A_BIT, 5, LEAVE), [])
check("still in the mode", var("mode_flags"), ENTER_LOOPBACK)
t("error: reply, rest discarded", config(PERIOD, 6, 0) + config(BUSY, 7, 0), [BAD_PARAMETER, 6])
check("expected a now 1", var("expected_a"), A_BIT)
t("stale a = 0 operations discarded, a = 1 runs",
  config(BUSY, 8, 0) + config(HOWFN, 9, 0) + config(BUSY | A_BIT, 10, 0x1010), [SUCCESS, 10])
check("value from the a = 1 operation", var("busy_timeout", 4), 0x1010)
t("stale data transfer stepped over (PacketLength 4)",
  [0x40, 11, 4, 3, 0x30, 0x31, 0x32] + config(HOWFN | A_BIT, 12, 0), [SUCCESS, 12])
t("stale data transfer with PacketLength 0",
  [0x47, 13, 0] + config(HOWFN | A_BIT, 14, 0), [SUCCESS, 14])
t("stale data transfer longer than the packet: no reply", [0x40, 15, 200, 1, 2, 3], [])
t("stale data transfer cut before PacketLength: no reply", [0x40, 16], [])
t("stale truncated config: no reply", [BUSY, 17, 0], [])
check("expected a unchanged", var("expected_a"), A_BIT)
t("matching truncated config -> BAD_PACKING", [BUSY | A_BIT, 18, 0], [BAD_PACKING, 18])
check("expected a toggled", var("expected_a"), 0)
t("data transfer with matching a and PacketLength 0 -> BAD_PACKING",
  [0x40, 19, 0] + config(HOWFN, 20, 0), [BAD_PACKING, 19, 1, 0])
check("expected a toggled", var("expected_a"), A_BIT)
t("special functions and stock reads still run",
  [0x21, 0, 0x11] + config(HOWFN | A_BIT, 21, 0), [STOCK_READ_VALUE, SUCCESS, 21])
t("leave needs the right a: a = 1", config(CHANGE_MODE | A_BIT, 22, LEAVE), [SUCCESS, 22])
t("BAD_MODE outside the mode", config(BUSY, 23, 0), [BAD_MODE, 23])
check("expected a not toggled outside the mode", var("expected_a"), A_BIT)

# -----------------------------------------------------------------------------
group("SequenceNumbers")


def strict(name, pkt, expected):
    """t() with the extension's own expected SequenceNumber."""
    t(name, pkt, expected, any_start=False)


strict("outside the mode any number will do", config(HOWFN, 9, 0) + config(HOWFN, 4, 0), [SUCCESS, 9, SUCCESS, 4])
strict("enter loopback, number FEh", config(CHANGE_MODE, 0xFE, ENTER_LOOPBACK), [SUCCESS, 0xFE])
strict("the next ones: FFh, 00h, 01h (config, data, special function in between)",
       config(BUSY, 0xFF, 100) + [0x21, 0] + data(opcode(FINAL_SKIP), 0, 1, [1]) + config(BUSY, 1, 100),
       [SUCCESS, 0xFF] + reply(SUCCESS, 0, 1) + [SUCCESS, 1])
strict("config, number 2 missing: not executed, rest discarded",
       config(BUSY, 3, 0x7777) + config(BUSY, 4, 0x7777), [SEQUENCE_ERROR, 3])
check("value unchanged", var("busy_timeout", 4), 100)
check("expected a toggled", var("expected_a"), A_BIT)
strict("in flight with the old a: discarded, not checked", config(BUSY, 5, 1) + data(opcode(FINAL_SKIP), 6, 1, [1]), [])
strict("after the error the numbers start at 0", config(BUSY | A_BIT, 0, 200), [SUCCESS, 0])
strict("data, number 1 missing: no strobe", data(opcode(FINAL_READ, a=1), 2, 1, [0x33]), reply(SEQUENCE_ERROR, 2, 0))
check("last sent byte unchanged", var("last_sent_byte"), 1)
strict("a number repeated", data(opcode(FINAL_SKIP), 0, 1, [2]) + data(opcode(FINAL_SKIP), 0, 1, [3]),
       reply(SUCCESS, 0, 1) + reply(SEQUENCE_ERROR, 0, 0))
strict("ArrayTest: no InByte either", data(opcode(ARRAY_TEST, a=1), 7, 1, [1]), reply(SEQUENCE_ERROR, 7, 0))
strict("leaving the mode is checked too", config(CHANGE_MODE, 1, LEAVE), [SEQUENCE_ERROR, 1])
strict("RECOVERY_RESYNC with the expected a: any number",
       config(CHANGE_MODE | A_BIT, 0x40, ENTER_LOOPBACK | RESYNC) + config(BUSY | A_BIT, 0x41, 5),
       [SUCCESS, 0x40, SUCCESS, 0x41])
strict("RECOVERY_RESYNC with the other a: any number",
       config(CHANGE_MODE, 0x80, ENTER_LOOPBACK | RESYNC) + config(BUSY, 0x81, 5), [SUCCESS, 0x80, SUCCESS, 0x81])
strict("another error: the numbers start at 0 as well", config(PERIOD, 0x82, 0), [BAD_PARAMETER, 0x82])
strict("number 0", config(CHANGE_MODE | A_BIT, 0, LEAVE), [SUCCESS, 0])

# -----------------------------------------------------------------------------
group("RECOVERY_RESYNC")
t("enter loopback", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])
t("enter with RESYNC, a = 1, while expecting 0",
  config(CHANGE_MODE | A_BIT, 2, ENTER_LOOPBACK | RESYNC), [SUCCESS, 2])
check("expected a = request's a", var("expected_a"), A_BIT)
t("a = 1 now runs", config(BUSY | A_BIT, 3, 0x4444), [SUCCESS, 3])
t("RESYNC with matching a", config(CHANGE_MODE | A_BIT, 4, ENTER_LOOPBACK | RESYNC), [SUCCESS, 4])
check("expected a still 1", var("expected_a"), A_BIT)
check_defaults("after RESYNC")
t("mismatched ChangeMode without RESYNC: discarded", config(CHANGE_MODE, 5, ENTER_LOOPBACK), [])
t("failing RESYNC request, a = 0: error, expected a = not 0",
  config(CHANGE_MODE, 6, ENTER | POWER | LOOPBACK | RESYNC), [BAD_PARAMETER, 6])
check("expected a = opposite of the request's a", var("expected_a"), A_BIT)
check("still in the mode", var("mode_flags"), ENTER_LOOPBACK)
t("leave with RESYNC and the wrong a", config(CHANGE_MODE, 7, LEAVE | RESYNC), [SUCCESS, 7])
check("left the mode", var("mode_flags"), 0)
t("RESYNC leave outside the mode", config(CHANGE_MODE | A_BIT, 8, LEAVE | RESYNC), [SUCCESS, 8])
t("enter with RESYNC from SIMPLE_MODE, a = 1",
  config(CHANGE_MODE | A_BIT, 9, ENTER_LOOPBACK | RESYNC), [SUCCESS, 9])
check("expected a = 1", var("expected_a"), A_BIT)
t("enter without RESYNC (a = 1 matches) sets expected a = 0",
  config(CHANGE_MODE | A_BIT, 10, ENTER_LOOPBACK), [SUCCESS, 10])
check("expected a = 0", var("expected_a"), 0)

# -----------------------------------------------------------------------------
group("Data transfers in loopback")
t("enter loopback", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])
t("OverlappedSkip, no strobes: reads the idle byte FFh",
  data(opcode(OVERLAPPED_SKIP), 2, 0, []), reply(SUCCESS, 2, 0, [0xFF]))
t("FinalRead, one strobe", data(opcode(FINAL_READ), 3, 1, [0x5A]), reply(SUCCESS, 3, 1, [0x5A]))
check("last sent byte", var("last_sent_byte"), 0x5A)
t("ArrayRead, three strobes: mid, mid, last",
  data(opcode(ARRAY_READ), 4, 3, [1, 2, 3]), reply(SUCCESS, 4, 3, [1, 2, 3]))
t("OverlappedSkip, three strobes: over, mid, mid",
  data(opcode(OVERLAPPED_SKIP), 5, 3, [4, 5, 6]), reply(SUCCESS, 5, 3, [3, 4, 5]))
t("OverlappedWait, no strobes and no OutBytes: over only",
  data(opcode(OVERLAPPED_WAIT), 6, 0, []), reply(SUCCESS, 6, 0, [6]))
t("FinalSkip and FinalWait return nothing",
  data(opcode(FINAL_SKIP), 7, 2, [7, 8]) + data(opcode(FINAL_WAIT), 8, 1, [9]),
  reply(SUCCESS, 7, 2) + reply(SUCCESS, 8, 1))
t("FinalRead with no strobes reads the over byte", data(opcode(FINAL_READ), 9, 0, [0x11]), reply(SUCCESS, 9, 0, [9]))
check("an OutByte without a strobe is not sent", var("last_sent_byte"), 9)
t("more strobes than OutBytes: the last one is sent again",
  data(opcode(ARRAY_READ), 10, 4, [0x21, 0x22]), reply(SUCCESS, 10, 4, [0x21, 0x22, 0x22, 0x22]))
t("fewer strobes: the next OutByte only pre-conditions the bus, the rest are ignored",
  data(opcode(FINAL_READ), 11, 1, [0x31, 0x32, 0x33]) + data(opcode(OVERLAPPED_SKIP), 12, 0, []),
  reply(SUCCESS, 11, 1, [0x31]) + reply(SUCCESS, 12, 0, [0x31]))
t("Receive Nibble options",
  data(opcode(FINAL_READ, NIBBLE_LOW), 13, 1, [0x5A]) + data(opcode(FINAL_READ, NIBBLE_HIGH), 14, 1, [0x5A])
  + data(opcode(FINAL_READ, NIBBLES_NONE), 15, 1, [0x5A]),
  reply(SUCCESS, 13, 1, [0xFA]) + reply(SUCCESS, 14, 1, [0x5F]) + reply(SUCCESS, 15, 1, [0xFF]))
t("Command Mode options make no difference in loopback",
  data(opcode(FINAL_READ, command=ONE_COMMAND), 16, 2, [1, 0x41])
  + data(opcode(FINAL_READ, command=ALL_COMMAND), 17, 1, [0x42]),
  reply(SUCCESS, 16, 2, [0x41]) + reply(SUCCESS, 17, 1, [0x42]))
t("mixed with configuration and stock operations",
  config(BUSY, 18, 100) + [0x11] + data(opcode(FINAL_READ), 19, 1, [0x77]) + config(HOWFN, 20, 0),
  [SUCCESS, 18, STOCK_READ_VALUE] + reply(SUCCESS, 19, 1, [0x77]) + [SUCCESS, 20])
check("expected a unchanged by successes", var("expected_a"), 0)
t("re-entering the mode resets the last sent byte",
  config(CHANGE_MODE, 21, ENTER_LOOPBACK) + data(opcode(OVERLAPPED_SKIP), 22, 0, []),
  [SUCCESS, 21] + reply(SUCCESS, 22, 0, [0xFF]))

# -----------------------------------------------------------------------------
group("Assertion tests in loopback")
t("enter loopback", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])
t("FinalTest passes: bit 0 is 1, nothing returned", data(opcode(FINAL_TEST), 2, 2, [0x00, 0x01]), reply(SUCCESS, 2, 2))
t("FinalTest fails: errant byte returned, rest discarded",
  data(opcode(FINAL_TEST), 3, 2, [0x01, 0xF6]) + config(HOWFN, 4, 0), reply(ASSERT_FAILED, 3, 2, [0xF6]))
check("expected a toggled", var("expected_a"), A_BIT)
t("FinalTest without strobes tests the over byte: passes",
  data(opcode(FINAL_SKIP, a=1), 5, 1, [0x01]) + data(opcode(FINAL_TEST, a=1), 6, 0, [0x00]),
  reply(SUCCESS, 5, 1) + reply(SUCCESS, 6, 0))
t("nibbles not read are 1s and never fail",
  data(opcode(FINAL_TEST, NIBBLE_HIGH, a=1), 6, 1, [0x00]), reply(SUCCESS, 6, 1))
t("AssertionCheckIgnoreBits 0000h: all bits tested",
  config(IGNORE | A_BIT, 7, 0) + data(opcode(FINAL_TEST, a=1), 8, 1, [0xFF])
  + data(opcode(FINAL_TEST, a=1), 9, 1, [0x7F]),
  [SUCCESS, 7] + reply(SUCCESS, 8, 1) + reply(ASSERT_FAILED, 9, 1, [0x7F]))
t("AssertionCheckIgnoreBits FFFFh: nothing tested",
  config(IGNORE, 10, 0xFFFF) + data(opcode(FINAL_TEST), 11, 1, [0x00]), [SUCCESS, 10] + reply(SUCCESS, 11, 1))
t("ArrayTest with the default period 1 tests every strobe",
  config(IGNORE, 12, 0xFFFE) + data(opcode(ARRAY_TEST), 13, 3, [1, 1, 0]),
  [SUCCESS, 12] + reply(ASSERT_FAILED, 13, 3, [0]))
check("counter reset by the test", check_counter(), 0)
t("ArrayTest, period 2: tests after strobes 2, 4, ...",
  config(PERIOD | A_BIT, 14, 2) + data(opcode(ARRAY_TEST, a=1), 15, 3, [0, 1, 0]),
  [SUCCESS, 14] + reply(SUCCESS, 15, 3, [0x01]))
check("counter after 3 strobes", check_counter(), 1)
t("non-ArrayTest operations leave the counter alone",
  data(opcode(FINAL_READ, a=1), 16, 5, [1]), reply(SUCCESS, 16, 5, [1]))
check("counter unchanged", check_counter(), 1)
t("ArrayTest continues the count across operations",
  data(opcode(ARRAY_TEST, a=1), 17, 2, [0, 1]), reply(ASSERT_FAILED, 17, 1, [0]))
check("counter reset by the test", check_counter(), 0)
t("counter = period: the over byte is tested first",
  config(COUNTER, 18, 2) + data(opcode(ARRAY_TEST), 19, 1, [1]), [SUCCESS, 18] + reply(ASSERT_FAILED, 19, 0, [0]))
t("counter = period, over byte passes",
  config(COUNTER | A_BIT, 20, 2) + data(opcode(FINAL_SKIP, a=1), 21, 1, [1])
  + data(opcode(ARRAY_TEST, a=1), 22, 1, [1]),
  [SUCCESS, 20] + reply(SUCCESS, 21, 1) + reply(SUCCESS, 22, 1, [0x01]))
check("counter: tested at over, then one strobe", check_counter(), 1)
t("FinalTest without strobes tests the over byte: fails",
  data(opcode(FINAL_SKIP, a=1), 23, 1, [0xF6]) + data(opcode(FINAL_TEST, a=1), 24, 0, []),
  reply(SUCCESS, 23, 1) + reply(ASSERT_FAILED, 24, 0, [0xF6]))
check("expected a toggled", var("expected_a"), 0)
check("FinalTest leaves the counter alone", check_counter(), 1)

# -----------------------------------------------------------------------------
group("Data transfer packing checks")
t("enter loopback", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])
t("PacketLength 0 -> BAD_PACKING", [opcode(FINAL_READ), 2, 0] + config(HOWFN, 3, 0), reply(BAD_PACKING, 2, 0))
t("strobes without OutBytes -> BAD_PACKING", [opcode(FINAL_READ, a=1), 4, 1, 2], reply(BAD_PACKING, 4, 0))
t("OutBytes past the end of the packet -> BAD_PACKING",
  [opcode(FINAL_READ), 5, 5, 1, 0x10, 0x11], reply(BAD_PACKING, 5, 0))
check("nothing sent", var("last_sent_byte"), 0xFF)
t("OutBytes up to the end of the packet are fine",
  [opcode(FINAL_READ, a=1), 6, 3, 1, 0x10, 0x11], reply(SUCCESS, 6, 1, [0x10]))
t("packet ends before PacketLength -> BAD_PACKING", [opcode(FINAL_READ, a=1), 7], reply(BAD_PACKING, 7, 0))
t("packet ends before StrobeCount -> BAD_PACKING", [opcode(FINAL_READ), 8, 1], reply(BAD_PACKING, 8, 0))
t("ArrayRead, 254 strobes: 254 InBytes",
  data(opcode(ARRAY_READ, a=1), 9, 254, [0x99]), reply(SUCCESS, 9, 254, [0x99] * 254))
t("ArrayRead, 255 strobes -> BAD_PACKING", data(opcode(ARRAY_READ, a=1), 10, 255, [0x99]), reply(BAD_PACKING, 10, 0))
t("OverlappedSkip, 255 strobes -> BAD_PACKING", data(opcode(OVERLAPPED_SKIP), 11, 255, [1]), reply(BAD_PACKING, 11, 0))
t("FinalRead, 255 strobes is fine", data(opcode(FINAL_READ, a=1), 12, 255, [0x12]), reply(SUCCESS, 12, 255, [0x12]))
t("second reply exactly fills 512 bytes",
  data(opcode(ARRAY_READ, a=1), 13, 254, [1]) + data(opcode(ARRAY_READ, a=1), 14, 250, [2]),
  reply(SUCCESS, 13, 254, [1] * 254) + reply(SUCCESS, 14, 250, [2] * 250))
t("second reply one byte too long -> BAD_PACKING",
  data(opcode(ARRAY_READ, a=1), 15, 254, [1]) + data(opcode(ARRAY_READ, a=1), 16, 251, [2]),
  reply(SUCCESS, 15, 254, [1] * 254) + reply(BAD_PACKING, 16, 0))
pkt, exp = [], []
for i in range(65):
    pkt += config(HOWFN, i, 0)
    exp += [SUCCESS, i]
t("data transfer after 260 bytes of the packet",
  pkt + data(opcode(ARRAY_READ), 65, 3, [7, 8, 9]), exp + reply(SUCCESS, 65, 3, [7, 8, 9]))
t("OutBytes past the end of a packet longer than 256 bytes -> BAD_PACKING",
  pkt + [opcode(FINAL_READ), 65, 4, 1, 1, 2], exp + reply(BAD_PACKING, 65, 0))
cpu.high_speed = False
t("full speed: reply of 64 bytes fits",
  data(opcode(ARRAY_READ, a=1), 72, 60, [3]), reply(SUCCESS, 72, 60, [3] * 60))
t("full speed: 65 bytes -> BAD_PACKING",
  data(opcode(ARRAY_READ, a=1), 73, 61, [3]), reply(BAD_PACKING, 73, 0))
cpu.high_speed = True
pkt = data(opcode(FINAL_SKIP), 74, 0, [0])
continue_at(pkt)
got = process_packet(cpu, bytes(pkt), reply_base=0x0B00)
report(got == reply(BAD_PACKING, 74, 0), "HID path: data transfers always -> BAD_PACKING", hexlist(got))
check("expected a", var("expected_a"), A_BIT)

# -----------------------------------------------------------------------------
group("Simulated Busy and BUSY_TIMEOUT in loopback")
cpu.iram[CKCON] = CKCON_T0M | 0x01      # T0M set before: entering must clear it
t("enter loopback", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])
check("timer 0 running", cpu.bit(TR0_BIT), 1)
check("timer 0 in mode 1", cpu.iram[TMOD] & 0x0F, 1)
check("timer 0 from CLKOUT/12; other CKCON bits kept", cpu.iram[CKCON], 0x01)
t("LoopbackBusyDuration 1000 us", config(LOOPBACK_BUSY, 2, 1000), [SUCCESS, 2])
check("  = 1000 / 64 + 2 steps", var("loopback_busy_steps", 2), 17)
t("LoopbackBusyDuration 64 us", config(LOOPBACK_BUSY, 3, 64), [SUCCESS, 3])
check("  = 3 steps", var("loopback_busy_steps", 2), 3)
t("LoopbackBusyDuration FFFFh: never clears", config(LOOPBACK_BUSY, 4, 0xFFFF), [SUCCESS, 4])
check("  kept as FFFFh", var("loopback_busy_steps", 2), 0xFFFF)
t("LoopbackBusyDuration FFFEh", config(LOOPBACK_BUSY, 5, 0xFFFE), [SUCCESS, 5])
check("  = 1023 + 2 steps", var("loopback_busy_steps", 2), 1025)
t("HOWFN before LoopbackBusyDuration -> BAD_PARAMETER",
  config(HOWFN, 6, 1) + config(LOOPBACK_BUSY, 7, 0), [SUCCESS, 6, BAD_PARAMETER, 7])
check("  unchanged", var("loopback_busy_steps", 2), 1025)
t("BusyDurationTimeout 100", config(BUSY | A_BIT, 8, 100), [SUCCESS, 8])
check("  = 100 / 16 + 1 steps", var("busy_timeout_steps", 4), 7)
t("BusyDurationTimeout 0", config(BUSY | A_BIT, 9, 0), [SUCCESS, 9])
check("  = 1 step", var("busy_timeout_steps", 4), 1)
t("BusyDurationTimeout FFFFFFFFh", config(HOWFN | A_BIT, 10, 0xFFFF) + config(BUSY | A_BIT, 11, 0xFFFF),
  [SUCCESS, 10, SUCCESS, 11])
check("  = 0FFFFFFFh + 1 steps", var("busy_timeout_steps", 4), 0x10000000)

t("re-enter (a = 1 after the error): defaults", config(CHANGE_MODE | A_BIT, 12, ENTER_LOOPBACK), [SUCCESS, 12])
check_defaults("after re-entering")
timed("no simulated Busy: ArrayRead of 200 strobes is quick",
      data(opcode(ARRAY_READ), 13, 200, [0x10]), reply(SUCCESS, 13, 200, [0x10] * 200), 0, 2500)
t("LoopbackBusyDuration 500 us", config(LOOPBACK_BUSY, 14, 500), [SUCCESS, 14])
timed("FinalWait, one strobe: waits >= 500 us",
      data(opcode(FINAL_WAIT), 15, 1, [0x11]), reply(SUCCESS, 15, 1), 500, 500 + 200)
timed("ArrayRead, 3 strobes: 3 waits",
      data(opcode(ARRAY_READ), 16, 3, [1, 2, 3]), reply(SUCCESS, 16, 3, [1, 2, 3]), 1500, 1500 + 600)
timed("FinalSkip does not wait",
      data(opcode(FINAL_SKIP), 17, 1, [0x12]), reply(SUCCESS, 17, 1), 0, 60)
check("  Busy left pending", var("busy_pending"), 1)
cpu.idle(10000)
timed("the next operation's 'over' waits for it (time between packets not counted)",
      data(opcode(OVERLAPPED_SKIP), 18, 0, []), reply(SUCCESS, 18, 0, [0x12]), 500, 700)
timed("no strobe, no pending Busy: no wait",
      data(opcode(OVERLAPPED_WAIT), 19, 0, []), reply(SUCCESS, 19, 0, [0x12]), 0, 60)
t("strobe and leave Busy pending", data(opcode(FINAL_SKIP), 0x40, 1, [0x14]), reply(SUCCESS, 0x40, 1))
timed("FinalRead without strobes: waits for Busy, then reads the over byte",
      data(opcode(FINAL_READ), 0x41, 0, []), reply(SUCCESS, 0x41, 0, [0x14]), 500, 700)
t("strobe and leave Busy pending", data(opcode(FINAL_SKIP), 0x42, 1, [0x15]), reply(SUCCESS, 0x42, 1))
timed("FinalSkip without strobes still waits for Busy",
      data(opcode(FINAL_SKIP), 0x43, 0, []), reply(SUCCESS, 0x43, 0), 500, 700)

t("BusyDurationTimeout 2500: 10 ms", config(BUSY, 20, 2500), [SUCCESS, 20])
t("LoopbackBusyDuration 9900 us: within the timeout", config(LOOPBACK_BUSY, 21, 9900), [SUCCESS, 21])
timed("FinalRead succeeds after ~10 ms",
      data(opcode(FINAL_READ), 22, 1, [0x13]), reply(SUCCESS, 22, 1, [0x13]), 9900, 10100)
t("LoopbackBusyDuration 20000 us: longer than the timeout", config(LOOPBACK_BUSY, 23, 20000), [SUCCESS, 23])
timed("BUSY_TIMEOUT after >= 10 ms, at the first strobe's wait; rest discarded",
      data(opcode(ARRAY_READ), 24, 3, [1, 2, 3]) + config(HOWFN, 25, 0),
      reply(BUSY_TIMEOUT, 24, 1), 10000, 10000 + 128 + 60)
check("  expected a toggled", var("expected_a"), A_BIT)
check("  simulated Busy still high", var("busy_pending"), 1)
check("  last sent byte", var("last_sent_byte"), 1)

t("BusyDurationTimeout 50: >= 200 us", config(BUSY | A_BIT, 26, 50), [SUCCESS, 26])
timed("still busy: OverlappedSkip times out at 'over', StrobeCount 0, nothing read",
      data(opcode(OVERLAPPED_SKIP, a=1), 27, 2, [5, 6]), reply(BUSY_TIMEOUT, 27, 0), 200, 200 + 128 + 60)
check("  nothing sent", var("last_sent_byte"), 1)
t("LoopbackBusyDuration 100 clears the pending Busy", config(LOOPBACK_BUSY, 28, 100), [SUCCESS, 28])
check("  no Busy pending", var("busy_pending"), 0)
timed("resume: the rest of the ArrayRead, with InBytes read in the middle",
      data(opcode(ARRAY_READ), 29, 2, [2, 3]), reply(SUCCESS, 29, 2, [2, 3]), 200, 600)

t("ArrayRead times out in the middle: InBytes so far returned",
  config(LOOPBACK_BUSY, 30, 100) + data(opcode(OVERLAPPED_WAIT), 31, 2, [0x21, 0x22])
  + config(LOOPBACK_BUSY, 32, 1000) + data(opcode(ARRAY_READ), 33, 4, [0x31, 0x32, 0x33, 0x34]),
  [SUCCESS, 30] + reply(SUCCESS, 31, 2, [0x03, 0x21]) + [SUCCESS, 32] + reply(BUSY_TIMEOUT, 33, 1))
t("an ArrayTest that times out keeps its strobe count",
  config(LOOPBACK_BUSY | A_BIT, 34, 0) + config(PERIOD | A_BIT, 35, 10)
  + data(opcode(ARRAY_TEST, a=1), 36, 3, [1]) + config(LOOPBACK_BUSY | A_BIT, 37, 1000)
  + data(opcode(ARRAY_TEST, a=1), 38, 3, [1]),
  [SUCCESS, 34, SUCCESS, 35] + reply(SUCCESS, 36, 3, [0x00]) + [SUCCESS, 37]
  + reply(BUSY_TIMEOUT, 38, 1, [0x00]))
check("  counter: 3 + 1 strobes", check_counter(), 4)

t("LoopbackBusyDuration FFFFh, timeout 1000 (>= 4 ms)",
  config(LOOPBACK_BUSY, 39, 0xFFFF) + config(BUSY, 40, 1000), [SUCCESS, 39, SUCCESS, 40])
timed("Busy never clears: BUSY_TIMEOUT after >= 4 ms",
      data(opcode(FINAL_TEST), 41, 1, [0x00]), reply(BUSY_TIMEOUT, 41, 1), 4000, 4000 + 128 + 60)
timed("and again at the next wait",
      data(opcode(FINAL_WAIT, a=1), 42, 0, []), reply(BUSY_TIMEOUT, 42, 0), 4000, 4000 + 128 + 60)
t("RECOVERY_RESYNC clears it", config(CHANGE_MODE, 43, ENTER_LOOPBACK | RESYNC), [SUCCESS, 43])
check_defaults("after RESYNC")
timed("then quick again", data(opcode(FINAL_WAIT), 44, 1, [0x00]), reply(SUCCESS, 44, 1), 0, 60)
t("leave", config(CHANGE_MODE, 45, LEAVE), [SUCCESS, 45])
check("timer 0 stopped", cpu.bit(TR0_BIT), 0)


# -----------------------------------------------------------------------------
# The pin mode. The model's LT48 answers a data byte with byte + 1 and a
# command byte (nCommand low) with its complement, unless a test sets
# hw.response; it stays busy 3 us per byte.
STOCK = Hardware()


def check_stock_pins(when):
    """The stock firmware's output enables and driven levels are back. (The
    output latch of a pin that is an input cannot be restored exactly: the
    firmware reads the pins. It has no effect.)"""
    for port, oe, name in ((IOA, OEA, "A"), (IOB, OEB, "B"), (IOD, OED, "D")):
        mask = STOCK.oe_reset[oe]
        check(when + ": port %s as before" % name, (cpu.iram[oe], hw.latch[port] & mask),
              (mask, STOCK.latch[port] & mask))
    check(when + ": GPIF idle state as before", hw.idlectl, STOCK.idlectl)
    check(when + ": missed SOFs made up again (NOSYNSOF clear)", cpu.nosynsof, False)


def check_idle_signals(when):
    o = hw.out
    check(when + ": signals idle (nStrobe nReset nCommand BackMux data)",
          (o["nstrobe"], o["nreset"], o["ncommand"], o["backmux"], o["data"]), (1, 1, 1, 1, 0xFF))


def main_loop_for(us):
    end = cpu.cycles + us * 12
    while cpu.cycles < end:
        main_loop_pass(cpu)


group("The pin mode with the Driver Board unpowered", touches_pins=True)
t("enter on the pins", config(CHANGE_MODE, 1, ENTER), [SUCCESS, 1])
check("mode flags", var("mode_flags"), ENTER)
check("configuration defaults", (var("busy_timeout", 4), var("check_period", 2)), (20000, 1))
check("PA0..PA3 outputs; LEDs as the stock set them: Led on (driving low), Led2 off (input)",
      (cpu.iram[OEA] & 0x3F, hw.latch[IOA] & 0x30), (0x1F, 0))
check("CTL0..CTL2 off", hw.idlectl & 0x70, 0)
check("data lines driven", cpu.iram[OEB], 0xFF)
check("port D all inputs", cpu.iram[OED], 0)
check_idle_signals("after entering")
check("Driver Board unpowered", hw.out["power"], 0)
check("timer 0 running", cpu.bit(TR0_BIT), 1)
t("data transfer -> NO_DRIVER_BOARD, nothing strobed",
  data(opcode(FINAL_READ), 2, 1, [0x10]), reply(NO_DRIVER_BOARD, 2, 0))
check("nothing reached the LT48", len(hw.received), 0)
check("expected a toggled", var("expected_a"), A_BIT)
t("LoopbackBusyDuration on the pins -> BAD_PARAMETER", config(LOOPBACK_BUSY | A_BIT, 3, 0), [BAD_PARAMETER, 3])
main_loop_for(3000)
check("the main-loop hook does nothing while unpowered", hw.checks, 0)
t("leave", config(CHANGE_MODE, 4, LEAVE), [SUCCESS, 4])
check_stock_pins("after leaving")
check("timer 0 stopped", cpu.bit(TR0_BIT), 0)
t("pins, then loopback", config(CHANGE_MODE, 5, ENTER) + config(CHANGE_MODE, 6, ENTER_LOOPBACK), [SUCCESS, 5, SUCCESS, 6])
check_stock_pins("in loopback after the pins")
t("loopback, then pins", config(CHANGE_MODE, 7, ENTER), [SUCCESS, 7])
check("PA0..PA3 outputs again", cpu.iram[OEA] & 0x0F, 0x0F)
t("re-enter on the pins", config(CHANGE_MODE, 8, ENTER), [SUCCESS, 8])
t("leave with RESYNC and the wrong a", config(CHANGE_MODE | A_BIT, 9, LEAVE | RESYNC), [SUCCESS, 9])
check_stock_pins("after leaving again")

# -----------------------------------------------------------------------------
group("Powering the Driver Board", touches_pins=True)
timed("enter with DRIVER_POWER: detection, power on, 2 ms to settle",
      config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1], 2000, 2600)
check("mode flags", var("mode_flags"), ENTER | POWER)
check("PD1 powers the board", hw.out["power"], 1)
check("only PD1 is an output on port D", cpu.iram[OED], 0x02)
check("the detection strobes did not reach the LT48", len(hw.received), 0)
check_idle_signals("after the power-up")
t("re-enter with DRIVER_POWER: stays powered", config(CHANGE_MODE, 2, ENTER | POWER), [SUCCESS, 2])
check("never switched off", hw.power_offs, 0)
timed("re-enter without DRIVER_POWER: powered down, 2 ms",
      config(CHANGE_MODE, 3, ENTER), [SUCCESS, 3], 2000, 2300)
check("switched off", (hw.power_offs, hw.out["power"]), (1, 0))
check("port D all inputs", cpu.iram[OED], 0)
t("power up again", config(CHANGE_MODE, 4, ENTER | POWER), [SUCCESS, 4])
timed("leave: powered down, then the pins handed back",
      config(CHANGE_MODE, 5, LEAVE), [SUCCESS, 5], 2000, 2300)
check("switched off", hw.out["power"], 0)
check_stock_pins("after leaving")
t("power up, then loopback", config(CHANGE_MODE, 6, ENTER | POWER) + config(CHANGE_MODE, 7, ENTER_LOOPBACK),
  [SUCCESS, 6, SUCCESS, 7])
check("switched off", hw.out["power"], 0)
check_stock_pins("in loopback")
t("leave", config(CHANGE_MODE, 8, LEAVE), [SUCCESS, 8])
check("powered three times, switched off three times", (hw.power_ons, hw.power_offs), (3, 3))

group("No Driver Board", board="absent", touches_pins=True)
t("enter with DRIVER_POWER -> NO_DRIVER_BOARD, rest discarded",
  config(CHANGE_MODE, 1, ENTER | POWER) + config(HOWFN, 2, 0), [NO_DRIVER_BOARD, 1])
check("in the mode, unpowered", var("mode_flags"), ENTER)
check("PD1 never driven high", hw.power_ons, 0)
check("expected a toggled by the error", var("expected_a"), A_BIT)
check_idle_signals("after the failed detection")
t("data transfer -> NO_DRIVER_BOARD", data(opcode(FINAL_READ, a=1), 3, 1, [1]), reply(NO_DRIVER_BOARD, 3, 0))
t("leave", config(CHANGE_MODE, 4, LEAVE), [SUCCESS, 4])
check_stock_pins("after leaving")

group("Another parallel device instead of the Driver Board", board="shorted", touches_pins=True)
t("enter with DRIVER_POWER -> NO_DRIVER_BOARD", config(CHANGE_MODE, 1, ENTER | POWER), [NO_DRIVER_BOARD, 1])
check("PD1 never driven high", hw.power_ons, 0)
t("leave", config(CHANGE_MODE | A_BIT, 2, LEAVE), [SUCCESS, 2])

group("Driver Board without a powered LT48", lt48_powered=False, touches_pins=True)
t("enter with DRIVER_POWER -> LT48_UNPOWERED", config(CHANGE_MODE, 1, ENTER | POWER), [LT48_UNPOWERED, 1])
check("PD1 never driven high", hw.power_ons, 0)
check("in the mode, unpowered", var("mode_flags"), ENTER)
hw.lt48_powered = True
t("LT48 switched on: power up with RESYNC", config(CHANGE_MODE, 2, ENTER | POWER | RESYNC), [SUCCESS, 2])
check("powered", hw.out["power"], 1)
t("leave", config(CHANGE_MODE, 3, LEAVE), [SUCCESS, 3])

# -----------------------------------------------------------------------------
group("Data transfers on the pins", touches_pins=True)
t("enter with DRIVER_POWER", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
t("FinalRead, one data byte: the LT48 returns byte + 1",
  data(opcode(FINAL_READ), 2, 1, [0x10]), reply(SUCCESS, 2, 1, [0x11]))
check("the LT48 got 10h with nCommand high", hw.received, [(0x10, 1)])
t("ArrayRead, three strobes", data(opcode(ARRAY_READ), 3, 3, [1, 2, 3]), reply(SUCCESS, 3, 3, [2, 3, 4]))
t("OverlappedSkip: the over byte, then mid", data(opcode(OVERLAPPED_SKIP), 4, 2, [5, 6]), reply(SUCCESS, 4, 2, [4, 6]))
t("OverlappedWait without strobes: the byte left by the last strobe",
  data(opcode(OVERLAPPED_WAIT), 5, 0, []), reply(SUCCESS, 5, 0, [7]))
hw.received.clear()
t("One_Command_Byte: a command byte, then data bytes",
  data(opcode(FINAL_READ, command=ONE_COMMAND), 6, 3, [0x4C, 0x5A, 0xD0]), reply(SUCCESS, 6, 3, [0xD1]))
check("nCommand low for the first byte only", hw.received, [(0x4C, 0), (0x5A, 1), (0xD0, 1)])
hw.received.clear()
t("All_Command_Bytes", data(opcode(ARRAY_READ, command=ALL_COMMAND), 7, 2, [0x0F, 0xF0]),
  reply(SUCCESS, 7, 2, [0xF0, 0x0F]))
check("nCommand low for both", hw.received, [(0x0F, 0), (0xF0, 0)])
hw.received.clear()
t("Not_Command_Bytes after commands: nCommand high again",
  data(opcode(FINAL_READ), 8, 1, [0x22]), reply(SUCCESS, 8, 1, [0x23]))
check("nCommand high", hw.received, [(0x22, 1)])
t("Receive Nibble options",
  data(opcode(FINAL_READ, NIBBLE_LOW), 9, 1, [0x5A]) + data(opcode(FINAL_READ, NIBBLE_HIGH), 10, 1, [0x5A])
  + data(opcode(FINAL_READ, NIBBLES_NONE), 11, 1, [0x5A]),
  reply(SUCCESS, 9, 1, [0xFB]) + reply(SUCCESS, 10, 1, [0x5F]) + reply(SUCCESS, 11, 1, [0xFF]))
hw.received.clear()
t("more strobes than OutBytes: the last one is sent again",
  data(opcode(ARRAY_READ), 12, 3, [0x30]), reply(SUCCESS, 12, 3, [0x31] * 3))
check("sent three times", hw.received, [(0x30, 1)] * 3)
# Version 0.9: each byte and its nCommand level go out while nStrobe is
# held low, never while it rises after a release (crosstalk in long cables).
# Version 0.10: data bits going high are released early (head start); only
# falling data bits and nCommand are checked.
# Version 0.12: nCommand going high (One_Command_Byte: the first byte low,
# the rest high) gets the same head start, once, after the first strobe.
hw.released_changes.clear()
hw.early_rises.clear()
hw.early_command_rises.clear()
t("bytes change only while nStrobe is low: FinalWait, nCommand changing",
  data(opcode(FINAL_WAIT, command=ONE_COMMAND), 40, 4, [0x00, 0xFF, 0x0F, 0xF0]), reply(SUCCESS, 40, 4))
t("and ArrayRead", data(opcode(ARRAY_READ, command=ONE_COMMAND), 41, 3, [0x00, 0xFF, 0x0F]),
  reply(SUCCESS, 41, 3, [0xFF, 0x00, 0x10]))
check("no data or nCommand falling while nStrobe was released", hw.released_changes, [])
check("head start: the bits going high released right after the previous strobe",
      [bits for _, bits in hw.early_rises], [0xFF, 0xF0, 0xFF])
check("head start: nCommand released after the first strobe, once per operation",
      len(hw.early_command_rises), 2)
hw.received.clear()
t("fewer strobes: the next OutByte pre-conditions the data lines",
  data(opcode(FINAL_WAIT), 13, 1, [0x40, 0x41, 0x42]), reply(SUCCESS, 13, 1))
check("only the first one strobed", hw.received, [(0x40, 1)])
check("the data lines hold the second", hw.out["data"], 0x41)
t("FinalSkip, then OverlappedSkip: the over byte waits for Busy",
  data(opcode(FINAL_SKIP), 14, 1, [0x50]) + data(opcode(OVERLAPPED_SKIP), 15, 0, []),
  reply(SUCCESS, 14, 1) + reply(SUCCESS, 15, 0, [0x51]))
check("BackMux left high", hw.out["backmux"], 1)
hw.received.clear()
t("FinalRead without strobes: the byte the LT48 presents, nothing sent",
  data(opcode(FINAL_READ), 0x35, 0, []), reply(SUCCESS, 0x35, 0, [0x51]))
check("no strobe", hw.received, [])

hw.response = lambda byte, command: byte    # echo: bit 0 is the pass/fail bit
hw.released_changes.clear()
t("FinalTest passes", data(opcode(FINAL_TEST), 16, 2, [0x00, 0x01]), reply(SUCCESS, 16, 2))
t("FinalTest fails: the errant byte", data(opcode(FINAL_TEST), 17, 1, [0xF6]), reply(ASSERT_FAILED, 17, 1, [0xF6]))
t("ArrayTest, vectors of 3 bytes: only the third byte of each is tested",
  config(PERIOD | A_BIT, 18, 3) + data(opcode(ARRAY_TEST, a=1), 19, 6, [0, 0, 1, 0, 0, 1]),
  [SUCCESS, 18] + reply(SUCCESS, 19, 6, [0x01]))
t("ArrayTest fails exactly at the end of the second vector",
  data(opcode(ARRAY_TEST, a=1), 20, 6, [1, 1, 1, 0, 0, 0]), reply(ASSERT_FAILED, 20, 6, [0]))
t("a vector split across operations is tested at its end",
  config(COUNTER, 21, 1) + data(opcode(ARRAY_TEST), 22, 1, [0]) + data(opcode(ARRAY_TEST), 23, 2, [0x11, 0x00]),
  [SUCCESS, 21] + reply(SUCCESS, 22, 1, [0x00]) + reply(SUCCESS, 23, 2, [0x11]))
check("counter: one byte into the next vector", check_counter(), 1)
check("ArrayTest and FinalTest: no data or nCommand falling while released", hw.released_changes, [])
t("FinalTest without strobes tests the byte the LT48 presents",
  data(opcode(FINAL_SKIP), 0x36, 1, [0x01]) + data(opcode(FINAL_TEST), 0x37, 0, []),
  reply(SUCCESS, 0x36, 1) + reply(SUCCESS, 0x37, 0))

# Version 0.21: the ArrayTest loop on the pins tests each nibble as read
# (test_mask_lo/hi) and counts strobes_left down.
# The opcode "a" bit changes with every abort (failed test, timeout).
t("ArrayTest, period 1, only bit 7 tested: passes",
  config(PERIOD, 0x60, 1) + config(IGNORE, 0x61, 0x7F)
  + data(opcode(ARRAY_TEST), 0x62, 3, [0x80, 0x81, 0xFF]),
  [SUCCESS, 0x60, SUCCESS, 0x61] + reply(SUCCESS, 0x62, 3, [0xFF]))
check("  period 1: the last strobe counted (1), then tested by \"last\" (0)", check_counter(), 0)
t("only bit 7 tested: fails in bits 7..4, the errant byte unmasked",
  data(opcode(ARRAY_TEST), 0x63, 3, [0x80, 0x7E, 0x80]), reply(ASSERT_FAILED, 0x63, 2, [0x7E]))
t("only bit 3 tested: fails in bits 3..0",
  config(IGNORE | A_BIT, 0x64, 0xF7) + data(opcode(ARRAY_TEST, a=1), 0x65, 3, [0x08, 0xF7, 0x08]),
  [SUCCESS, 0x64] + reply(ASSERT_FAILED, 0x65, 2, [0xF7]))
t("every bit tested, bits 3..0 read: bits 7..4 count as 1s",
  config(IGNORE, 0x66, 0x00)
  + data(opcode(ARRAY_TEST, nibbles=NIBBLE_LOW), 0x67, 2, [0x0F, 0x3F]),
  [SUCCESS, 0x66] + reply(SUCCESS, 0x67, 2, [0xFF]))
t("bits 3..0 read: a 0 there fails, the errant byte with 1s in 7..4",
  data(opcode(ARRAY_TEST, nibbles=NIBBLE_LOW), 0x68, 2, [0x0F, 0x0E]),
  reply(ASSERT_FAILED, 0x68, 2, [0xFE]))
t("bits 7..4 read: bits 3..0 count as 1s",
  data(opcode(ARRAY_TEST, nibbles=NIBBLE_HIGH, a=1), 0x69, 2, [0xF0, 0xF1]), reply(SUCCESS, 0x69, 2, [0xFF]))
t("period 300, counter from 0: no test in 200 strobes",
  config(IGNORE | A_BIT, 0x6A, 0xFE) + config(PERIOD | A_BIT, 0x6B, 300)
  + data(opcode(ARRAY_TEST, a=1), 0x6C, 200, [0x00] * 200),
  [SUCCESS, 0x6A, SUCCESS, 0x6B] + reply(SUCCESS, 0x6C, 200, [0x00]))
check("  counter 200 (past 255 in the count's low byte)", check_counter(), 200)
t("then the 100th strobe is tested, and only that one",
  data(opcode(ARRAY_TEST, a=1), 0x6D, 120, [0x00] * 99 + [0x01] + [0x00] * 20),
  reply(SUCCESS, 0x6D, 120, [0x01]))
check("  counter 20", check_counter(), 20)
t("counter 299: the next strobe is tested and fails there",
  config(COUNTER | A_BIT, 0x6E, 299) + data(opcode(ARRAY_TEST, a=1), 0x6F, 3, [0x00, 0x01, 0x01]),
  [SUCCESS, 0x6E] + reply(ASSERT_FAILED, 0x6F, 1, [0x00]))
check("  counter reset by the test", check_counter(), 0)
hw.busy_us = 5000
t("ArrayTest timing out on the pins keeps its strobe count",
  config(BUSY, 0x70, 250) + data(opcode(ARRAY_TEST), 0x71, 3, [0x00]),
  [SUCCESS, 0x70] + reply(BUSY_TIMEOUT, 0x71, 1, [0x00]))
check("  counter 1", check_counter(), 1)
cpu.idle(6000)
hw.busy_us = 3.0
t("defaults again, then period 1 fails at the second byte",
  config(BUSY | A_BIT, 0x72, 20000) + config(PERIOD | A_BIT, 0x73, 1)
  + data(opcode(ARRAY_TEST, a=1), 0x74, 3, [0x01, 0x00, 0x01]),
  [SUCCESS, 0x72, SUCCESS, 0x73] + reply(ASSERT_FAILED, 0x74, 2, [0x00]))
check("  counter reset by the test", check_counter(), 0)

# Version 0.26: every ArrayTest reply carries the byte of its last test, as
# received (ignored bits too), or 00h; after a timeout that is the byte of
# the last vector that passed. The LT48 hangs on the strobe after the
# trigger byte.
def hang_after(trigger):
    def response(byte, command):
        if byte == trigger:
            hw.busy_us = 5000.0
        return byte
    return response


check("  expected a is 0 here", var("expected_a"), 0)
hw.response = hang_after(0x61)
t("ArrayTest, vectors of 3, timeout in the third: the second vector's byte",
  config(BUSY, 0x7B, 250) + config(PERIOD, 0x7C, 3)
  + data(opcode(ARRAY_TEST), 0x7D, 9, [0x10, 0x20, 0x31, 0x40, 0x50, 0x61, 0x70, 0x80, 0x91]),
  [SUCCESS, 0x7B, SUCCESS, 0x7C] + reply(BUSY_TIMEOUT, 0x7D, 7, [0x61]))
cpu.idle(6000)
hw.busy_us = 3.0
hw.response = hang_after(0x05)
t("ArrayTest, period 1, timeout at the fourth byte: the third byte (loop_every)",
  config(PERIOD | A_BIT, 0x7E, 1)
  + data(opcode(ARRAY_TEST, a=1), 0x7F, 6, [0x01, 0x03, 0x05, 0x07, 0x09, 0x0B]),
  [SUCCESS, 0x7E] + reply(BUSY_TIMEOUT, 0x7F, 4, [0x05]))
cpu.idle(6000)
hw.busy_us = 3.0
hw.response = lambda byte, command: byte
t("ArrayTest without strobes and no test due: 00h",
  config(BUSY, 0x80, 20000) + config(PERIOD, 0x81, 1) + data(opcode(ARRAY_TEST), 0x82, 0, []),
  [SUCCESS, 0x80, SUCCESS, 0x81] + reply(SUCCESS, 0x82, 0, [0x00]))
t("ArrayTest, bits 7..4 read: the byte with 1s in 3..0",
  data(opcode(ARRAY_TEST, nibbles=NIBBLE_HIGH), 0x83, 2, [0x20, 0x41]), reply(SUCCESS, 0x83, 2, [0x4F]))

# Version 0.23: the byte loops per kind of read (loop_low, loop_high, and
# loop_both above), and take_out_bytes across a multiple of 256.
t("ArrayRead, bits 3..0 only: they come with the Busy sample (loop_low)",
  data(opcode(ARRAY_READ, nibbles=NIBBLE_LOW), 0x75, 3, [0x12, 0x34, 0x56]),
  reply(SUCCESS, 0x75, 3, [0xF2, 0xF4, 0xF6]))
t("ArrayRead, bits 7..4 only: BackMux low in the strobe (loop_high)",
  data(opcode(ARRAY_READ, nibbles=NIBBLE_HIGH), 0x76, 3, [0x12, 0x34, 0x56]),
  reply(SUCCESS, 0x76, 3, [0x1F, 0x3F, 0x5F]))
t("ArrayRead, no nibble: all 1s",
  data(opcode(ARRAY_READ, nibbles=NIBBLES_NONE), 0x77, 2, [0x12, 0x34]),
  reply(SUCCESS, 0x77, 2, [0xFF, 0xFF]))
t("OverlappedWait: the over byte (the last reply, 34h), then both nibbles",
  data(opcode(OVERLAPPED_WAIT), 0x78, 3, [0x5A]), reply(SUCCESS, 0x78, 3, [0x34, 0x5A, 0x5A]))
check("BackMux left high", hw.out["backmux"], 1)
long1 = [(i * 7) & 0xFE for i in range(150)]
long2 = [(i * 11 + 1) & 0xFF for i in range(120)]
t("two operations in a 278-byte packet: the OutBytes taken across 256",
  data(opcode(FINAL_WAIT), 0x79, 150, long1) + data(opcode(ARRAY_READ), 0x7A, 120, long2),
  reply(SUCCESS, 0x79, 150) + reply(SUCCESS, 0x7A, 120, long2))

hw.busy_us = 5000
t("BusyDurationTimeout 250 (1 ms)", config(BUSY, 24, 250), [SUCCESS, 24])
timed("the LT48 stays busy 5 ms: BUSY_TIMEOUT after >= 1 ms",
      data(opcode(FINAL_READ), 25, 2, [1, 2]), reply(BUSY_TIMEOUT, 25, 1), 1000, 1000 + 128 + 60)
check("the Driver Board was checked during the wait and is still powered",
      (hw.checks > 0, var("mode_flags")), (True, ENTER | POWER))
hw.busy_us = 3.0
cpu.idle(5000)
t("resume once Busy has cleared", data(opcode(FINAL_READ, a=1), 26, 1, [2]), reply(SUCCESS, 26, 1, [2]))

hw.response = lambda byte, command: (byte + 1) & 0xFF
start = cpu.cycles
t("ArrayRead of 254 strobes", data(opcode(ARRAY_READ, a=1), 27, 254, list(range(254))),
  reply(SUCCESS, 27, 254, [(i + 1) & 0xFF for i in range(254)]))
per_strobe = (cpu.cycles - start) / 12 / 254
# v0.5 (one routine per read opportunity) took ~20 us; v0.7's tight loops
# ~9.4 us, of which 3.9 us are the LT48 (T_rise, T_send, busy 3 us).
report(per_strobe < 10, "time per strobe with the LT48 busy 3 us", "%.2f us" % per_strobe)
t("leave", config(CHANGE_MODE | A_BIT, 28, LEAVE), [SUCCESS, 28])
check_stock_pins("after leaving")

# -----------------------------------------------------------------------------
group("Monitoring the powered Driver Board", touches_pins=True)
t("enter with DRIVER_POWER", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
main_loop_for(5000)
report(4 <= hw.checks <= 6, "checked about once a millisecond from the main loop", "%d checks in 5 ms" % hw.checks)
check("still powered", hw.out["power"], 1)
hw.board = "absent"
main_loop_for(1100)
check("board unplugged: switched off within ~1 ms", hw.out["power"], 0)
check("DRIVER_POWER cleared", var("mode_flags"), ENTER)
check_idle_signals("after losing the board")
t("data transfer -> NO_DRIVER_BOARD", data(opcode(FINAL_READ), 2, 1, [1]), reply(NO_DRIVER_BOARD, 2, 0))
hw.board = "present"
t("DRIVER_POWER again", config(CHANGE_MODE | A_BIT, 3, ENTER | POWER), [SUCCESS, 3])
t("works again", data(opcode(FINAL_READ), 4, 1, [5]), reply(SUCCESS, 4, 1, [6]))
hw.board = "shorted"
main_loop_for(1100)
check("another device plugged in: switched off within ~1 ms", hw.out["power"], 0)
hw.board = "present"
t("DRIVER_POWER again", config(CHANGE_MODE, 5, ENTER | POWER), [SUCCESS, 5])
hw.lt48_powered = False
main_loop_for(1100)
check("LT48 switched off: noticed", var("lt48_unpowered"), 1)
check("the Driver Board stays powered", hw.out["power"], 1)
hw.received.clear()
t("data transfer -> LT48_UNPOWERED, nothing strobed", data(opcode(FINAL_READ), 6, 1, [1]),
  reply(LT48_UNPOWERED, 6, 0))
check("nothing strobed", hw.received, [])
check("hold set while unpowered", var("lt48_power_hold", 2), sym["POWER_GOOD_CHECKS"])
hw.lt48_powered = True
main_loop_for(1100)
hw.received.clear()
t("LT48 back on: still LT48_UNPOWERED during the hold", data(opcode(FINAL_READ, a=1), 7, 1, [1]),
  reply(LT48_UNPOWERED, 7, 0))
check("nothing strobed during the hold", hw.received, [])
held = var("lt48_power_hold", 2)
main_loop_for(10000)
report(9 <= held - var("lt48_power_hold", 2) <= 11, "the hold counts about one check per ms",
       "%d checks in 10 ms" % (held - var("lt48_power_hold", 2)))
check("still unpowered", var("lt48_unpowered"), 1)
report(sym["POWER_GOOD_CHECKS"] * 15 * 64 >= 500000, "the hold is at least 500 ms",
       "%d checks x 960 us" % sym["POWER_GOOD_CHECKS"])
# The rest of the hold, shortened: two checks left.
cpu.iram[sym["LT48_POWER_HOLD"]:sym["LT48_POWER_HOLD"] + 2] = bytes([2, 0])
main_loop_for(4000)
check("hold over: powered", (var("lt48_unpowered"), var("lt48_power_hold", 2)), (0, 0))
# (each error reply flips the expected a bit; a success keeps it)
t("LT48 back on: works again", data(opcode(FINAL_READ), 0x17, 1, [7]), reply(SUCCESS, 0x17, 1, [8]))
hw.lt48_powered = False
main_loop_for(1100)
hw.lt48_powered = True
main_loop_for(1100)
check("switched off again: the hold starts again", var("lt48_unpowered"), 1)
t("during the new hold: LT48_UNPOWERED", data(opcode(FINAL_READ), 0x18, 1, [1]), reply(LT48_UNPOWERED, 0x18, 0))
cpu.iram[sym["LT48_POWER_HOLD"]:sym["LT48_POWER_HOLD"] + 2] = bytes([1, 0])
main_loop_for(3000)
check("a hold over after one more check", var("lt48_unpowered"), 0)
hw.busy_us = 20000
hw.at.append((cpu.cycles / 12 + 3000, lambda: setattr(hw, "board", "shorted")))
timed("board replaced during a long Busy wait: NO_DRIVER_BOARD within ~1 ms",
      data(opcode(FINAL_READ, a=1), 8, 1, [1]), reply(NO_DRIVER_BOARD, 8, 1), 3000, 4300)
check("switched off", hw.out["power"], 0)
hw.board = "present"
hw.busy_us = 3.0
t("leave", config(CHANGE_MODE, 9, LEAVE), [SUCCESS, 9])
check_stock_pins("after leaving")

# -----------------------------------------------------------------------------
# CHECK_EXTENSION: the CRC over the version block, the hook jumps and the
# code, which ends with the CRC stored by tools/add_crc.py.
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import add_crc                                                   # noqa: E402

crc_end = sym["EXTENSION_CRC"] + 2
checked = (bytes(code[0x0008:0x000B]) + bytes(code[0x002F:0x0031]) + bytes(code[0x0026:0x0029])
           + bytes(code[0x0036:0x0039]) + bytes(code[0x2800:crc_end]))

# -----------------------------------------------------------------------------
# The adapter's LEDs. The stock state of the model: Led (PA4) on, Led2 (PA5)
# off, both outputs.
LED_SHADOW, LED2_SHADOW = sym["LED_SHADOW"], sym["LED2_SHADOW"]
SHADOW_OPERANDS = [LED_SHADOW if op == 0x84 else LED2_SHADOW for _, _, op in STOCK_LED_INSTRUCTIONS]
STOCK_OPERANDS = [op for _, _, op in STOCK_LED_INSTRUCTIONS]


def led_pins():
    """(Led on, Led2 on) as the pins show them: driving low = on."""
    oea, latch = cpu.iram[OEA], hw.latch[IOA]
    return tuple(int(bool(oea & m) and not latch & m) for m in (0x10, 0x20))


group("The adapter's LEDs in the pin mode", touches_pins=True)
t("enter on the pins", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
check("the stock LED instructions point at the shadow bits", led_operands(), SHADOW_OPERANDS)
check("their opcodes untouched", [cpu.code[a] for a, _, _ in STOCK_LED_INSTRUCTIONS],
      [o for _, o, _ in STOCK_LED_INSTRUCTIONS])
check("shadow bits = the stock levels (Led on, Led2 off)", (cpu.bit(LED_SHADOW), cpu.bit(LED2_SHADOW)), (0, 1))
check("LEDs as before: Led on, Led2 off", led_pins(), (1, 0))
check("neither LED pin drives high", cpu.iram[OEA] & hw.latch[IOA] & 0x30, 0)
for led, led2 in ((1, 0), (0, 1), (1, 1), (0, 0)):
    cpu.set_bit(LED_SHADOW, led)            # what the stock instructions do
    cpu.set_bit(LED2_SHADOW, led2)
    main_loop_pass(cpu)
    check("stock writes Led=%d Led2=%d: shown after one main-loop pass" % (led, led2),
          led_pins(), (1 - led, 1 - led2))
cpu.set_bit(LED_SHADOW, 0)
cpu.set_bit(LED2_SHADOW, 1)
main_loop_pass(cpu)
t("data transfer on the pins", data(opcode(FINAL_READ), 2, 3, [1, 2, 3]), reply(SUCCESS, 2, 3, [4]))
check("LEDs unchanged by a transfer", led_pins(), (1, 0))
t("re-enter on the pins (stays powered)", config(CHANGE_MODE, 3, ENTER | POWER), [SUCCESS, 3])
check("still taken, still shown", (var("mode_flags"), led_operands(), led_pins()), (ENTER | POWER, SHADOW_OPERANDS, (1, 0)))
cpu.set_bit(LED_SHADOW, 1)                  # Led off, Led2 on at the hand-back
cpu.set_bit(LED2_SHADOW, 0)
t("leave", config(CHANGE_MODE, 4, LEAVE), [SUCCESS, 4])
check("stock operands back", led_operands(), STOCK_OPERANDS)
check("stock output enables back, levels as the stock last set them (Led off = high, Led2 on = low)",
      (cpu.iram[OEA] & 0x30, hw.latch[IOA] & 0x30), (0x30, 0x10))
t("enter loopback", config(CHANGE_MODE, 5, ENTER_LOOPBACK), [SUCCESS, 5])
check("loopback: operands not touched", led_operands(), STOCK_OPERANDS)
t("pins again, then loopback", config(CHANGE_MODE, 6, ENTER) + config(CHANGE_MODE, 7, ENTER_LOOPBACK),
  [SUCCESS, 6, SUCCESS, 7])
check("operands back after the pins", led_operands(), STOCK_OPERANDS)
t("leave", config(CHANGE_MODE, 8, LEAVE), [SUCCESS, 8])

group("The adapter's LEDs with an unknown firmware", touches_pins=True)
cpu.code[STOCK_LED_INSTRUCTIONS[3][0]] = 0xA2   # one instruction differs
before = bytes(cpu.code)
t("enter on the pins", config(CHANGE_MODE, 1, ENTER), [SUCCESS, 1])
check("nothing written", bytes(cpu.code[0x1000:0x2000]) == before[0x1000:0x2000], True)
check("LEDs off (inputs), not taken", (cpu.iram[OEA] & 0x30, cpu.bit(sym["LEDS_TAKEN"])), (0, 0))
main_loop_for(2000)
check("the main loop leaves them off", cpu.iram[OEA] & 0x30, 0)
t("leave", config(CHANGE_MODE, 2, LEAVE), [SUCCESS, 2])
check("nothing written", bytes(cpu.code[0x1000:0x2000]) == before[0x1000:0x2000], True)
check_stock_pins("after leaving")

group("The adapter's LEDs already taken (extension reloaded in the pin mode)", touches_pins=True)
for (a, _, _), op in zip(STOCK_LED_INSTRUCTIONS, SHADOW_OPERANDS):
    cpu.code[a + 1] = op
cpu.set_bit(LED_SHADOW, 1)
cpu.set_bit(LED2_SHADOW, 0)
t("enter on the pins", config(CHANGE_MODE, 1, ENTER), [SUCCESS, 1])
check("taken; the shadow bits kept (Led off, Led2 on)", (cpu.bit(sym["LEDS_TAKEN"]), led_pins()), (1, (0, 1)))
t("leave", config(CHANGE_MODE, 2, LEAVE), [SUCCESS, 2])
check("stock operands", led_operands(), STOCK_OPERANDS)

group("CHECK_EXTENSION outside the mode")
check("the hex file carries the CRC (CRC over everything = 0)", add_crc.crc16(checked), 0)
# The CRC runs over all of the extension's code: the time grows with it
# (version 0.23: about 35 ms).
timed("pure check: CRC matches", config(CHANGE_MODE, 1, LEAVE | CHECK), [SUCCESS, 1], 10000, 50000)
t("check, then loopback", config(CHANGE_MODE, 2, ENTER_LOOPBACK | CHECK), [SUCCESS, 2])
check("in loopback", var("mode_flags"), ENTER_LOOPBACK)
t("leave with the check", config(CHANGE_MODE, 3, LEAVE | CHECK), [SUCCESS, 3])
check("out of the mode", var("mode_flags"), 0)

group("CHECK_EXTENSION with a damaged extension", touches_pins=True)
t("enter with DRIVER_POWER and the check", config(CHANGE_MODE, 1, ENTER | POWER | CHECK), [SUCCESS, 1])
# Only bytes the ChangeOperatingMode request does not run itself: a damaged
# opcode hook, or damaged code on the request's own path, cannot be tried.
places = [("version block", 0x0008), ("main-loop hook", 0x0038),
          ("data transfer code", sym["STROBES_ON_PINS"]), ("monitoring code", sym["MONITOR_CHECK"]),
          ("stored CRC", crc_end - 1)]
seq = 2
for i, (where, address) in enumerate(places):
    for bit in (0x01, 0x80):
        code[address] ^= bit
        flags = ENTER | POWER | CHECK | RESYNC
        t("bit %02Xh flipped in the %s -> EXTENSION_CORRUPT, rest discarded" % (bit, where),
          config(CHANGE_MODE, seq, flags) + config(HOWFN, seq + 1, 0), [EXTENSION_CORRUPT, seq])
        code[address] ^= bit
        if i == 0 and bit == 0x01:
            check("Driver Board switched off", (hw.out["power"], hw.power_offs), (0, 1))
            check("DRIVER_POWER cleared, still in the mode on the pins", var("mode_flags"), ENTER)
            check_idle_signals("after EXTENSION_CORRUPT")
        seq += 2
code[sym["STROBES_ON_PINS"]] ^= 0x01
code[sym["STROBES_ON_PINS"] + 1] ^= 0x01
t("two bits flipped -> EXTENSION_CORRUPT", config(CHANGE_MODE, seq, ENTER | CHECK | RESYNC), [EXTENSION_CORRUPT, seq])
code[sym["STROBES_ON_PINS"]] ^= 0x01
code[sym["STROBES_ON_PINS"] + 1] ^= 0x01
check("never powered again while damaged", hw.power_ons, 1)
t("repaired: power up with the check", config(CHANGE_MODE, 40, ENTER | POWER | CHECK | RESYNC), [SUCCESS, 40])
check("powered", hw.out["power"], 1)
t("leave", config(CHANGE_MODE, 41, LEAVE), [SUCCESS, 41])
check_stock_pins("after leaving")

# -----------------------------------------------------------------------------
# LT48_RESET (ChangeOperatingMode bit 5): nReset pulses, a wait for the
# LT48's peripherals to come out of reset, then a NOP whose Busy time shows
# whether the MCU restarted; then a soft reset (50, AA, 55) and a NOP whose
# Busy time shows that the bootstrap ran again. The model (sim_hw.py) is as
# measured: strobes lost for 37 ms after a pulse, Busy until 326 ms after
# it; 240 ms for the soft reset.
RESET = 0x20
LT48_RESET_FAILED = 0x0A
RESET_DIAG = 0x3F00
SETTLE_US = sym["RESET_SETTLE_UNITS"] * 65 * 64   # x 65 timer steps, at most


def reset_diag():
    """Attempts made, ReturnCode, Busy time per attempt (64 us steps)."""
    d = code[RESET_DIAG:RESET_DIAG + 8]
    return d[0], d[1], [d[2 + 2 * i] | d[3 + 2 * i] << 8 for i in range(3)]


def soft_diag():
    """Busy time after the soft reset's NOP (64 us steps), FFFEh: refused."""
    return code[RESET_DIAG + 8] | code[RESET_DIAG + 9] << 8


SOFT_RESET_BYTES = [(0x50, 0), (0xAA, 1), (0x55, 1), (0x00, 0)]


def busy_after(us_since_first_pulse, steps, slack_us=6000):
    """Busy time that ends at the MCU's boot end, the NOP sent some time after
    the first effective pulse."""
    expected = (hw.boot_us - us_since_first_pulse) / 64
    return abs(steps - expected) <= slack_us / 64


group("LT48_RESET: parameters")
t("without DRIVER_POWER -> BAD_PARAMETER", config(CHANGE_MODE, 1, ENTER | RESET), [BAD_PARAMETER, 1])
t("without USB2LT48_MODE -> BAD_PARAMETER", config(CHANGE_MODE, 2, POWER | RESET), [BAD_PARAMETER, 2])
t("with LOOPBACK -> BAD_PARAMETER", config(CHANGE_MODE, 3, ENTER_LOOPBACK | RESET), [BAD_PARAMETER, 3])
t("bit 6 is still reserved -> BAD_PARAMETER", config(CHANGE_MODE, 4, ENTER | 0x40), [BAD_PARAMETER, 4])
check("still out of the mode", var("mode_flags"), 0)

group("LT48_RESET: the MCU restarts at the first attempt", touches_pins=True)
timed("enter, power up, reset", config(CHANGE_MODE, 1, ENTER | POWER | RESET), [SUCCESS, 1],
      hw.boot_us + hw.sreset_us, hw.boot_us + hw.sreset_us + 10000)
attempts, rc, steps = reset_diag()
check("diagnostics: 1 attempt, SUCCESS", (attempts, rc), (1, SUCCESS))
report(busy_after(SETTLE_US, steps[0]), "Busy until the boot is done", "%d steps" % steps[0])
check("one pulse, MCU reset", (hw.reset_pulses, hw.mcu_resets), (1, 1))
check("the NOP, then 50 AA 55 and a NOP (command, parameter, parameter, command)",
      (hw.lost_strobes, hw.received[-5:]), (0, [(0x00, 0)] + SOFT_RESET_BYTES))
check("one soft reset", hw.soft_resets, 1)
report(abs(soft_diag() - hw.sreset_us / 64) <= 6000 / 64, "Busy after the soft reset until its bootstrap is done",
       "%d steps" % soft_diag())
check("powered, in the mode", (var("mode_flags"), hw.out["power"]), (ENTER | POWER, 1))
check_idle_signals("after the reset")
t("a byte after the reset", data(opcode(FINAL_WAIT), 2, 1, [0x10]), reply(SUCCESS, 2, 1))

group("LT48_RESET: the first attempt resets only the peripherals", touches_pins=True)
hw.mcu_reset = lambda n: n > 1           # the second attempt's pulses reset the MCU
t("enter, power up, reset", config(CHANGE_MODE, 1, ENTER | POWER | RESET), [SUCCESS, 1])
attempts, rc, steps = reset_diag()
check("diagnostics: 2 attempts, SUCCESS", (attempts, rc), (2, SUCCESS))
report(steps[0] < 2, "attempt 1: Busy cleared at once (MCU kept running)", "%d steps" % steps[0])
report(busy_after(SETTLE_US, steps[1]), "attempt 2: Busy until the boot is done", "%d steps" % steps[1])

group("LT48_RESET: the peripherals stay in reset longer than the wait", touches_pins=True)
hw.periph_us = 80000.0                   # attempt 1's NOP is lost, attempt 2's pulses too
t("enter, power up, reset", config(CHANGE_MODE, 1, ENTER | POWER | RESET), [SUCCESS, 1])
attempts, rc, steps = reset_diag()
check("diagnostics: 2 attempts, SUCCESS", (attempts, rc), (2, SUCCESS))
check("attempt 1: the NOP was lost, Busy never rose", (hw.lost_strobes, steps[0]), (1, 0))
report(busy_after(2 * SETTLE_US, steps[1], 10000), "attempt 2: Busy until the first pulse's boot is done",
       "%d steps" % steps[1])
check("one effective pulse", hw.reset_pulses, 1)

group("LT48_RESET: the soft reset does not happen", touches_pins=True)
hw.soft_reset_works = False              # its NOP is taken at once
t("enter, power up, reset -> LT48_RESET_FAILED", config(CHANGE_MODE, 1, ENTER | POWER | RESET),
  [LT48_RESET_FAILED, 1])
attempts, rc, steps = reset_diag()
check("diagnostics: 3 attempts, LT48_RESET_FAILED", (attempts, rc), (3, LT48_RESET_FAILED))
report(all(busy_after(SETTLE_US, s, 10000) for s in steps), "every hard reset confirmed", str(steps))
report(soft_diag() < 2, "the soft reset's NOP: Busy cleared at once", "%d steps" % soft_diag())
check("3 pulses, 3 MCU resets", (hw.reset_pulses, hw.mcu_resets), (3, 3))
check("still powered, in the mode", (var("mode_flags"), hw.out["power"]), (ENTER | POWER, 1))

group("LT48_RESET: the MCU never restarts", touches_pins=True)
hw.mcu_reset = lambda n: False
t("enter, power up, reset -> LT48_RESET_FAILED", config(CHANGE_MODE, 1, ENTER | POWER | RESET),
  [LT48_RESET_FAILED, 1])
attempts, rc, steps = reset_diag()
check("diagnostics: 3 attempts, LT48_RESET_FAILED", (attempts, rc), (3, LT48_RESET_FAILED))
report(max(steps) < 2, "every attempt: Busy cleared at once", str(steps))
check("no soft reset tried", (hw.soft_resets, soft_diag()), (0, 0))
check("3 effective pulses, one per attempt", hw.reset_pulses, 3)
check("still powered, in the mode", (var("mode_flags"), hw.out["power"]), (ENTER | POWER, 1))
hw.mcu_reset = lambda n: True
t("again with power kept (RECOVERY_RESYNC) -> SUCCESS",
  config(CHANGE_MODE, 2, ENTER | POWER | RESET | RESYNC), [SUCCESS, 2])
check("the board was not power-cycled", (hw.power_ons, hw.power_offs), (1, 0))
check("diagnostics: 1 attempt", reset_diag()[:2], (1, SUCCESS))
t("leave", config(CHANGE_MODE, 3, LEAVE), [SUCCESS, 3])
check_stock_pins("after leaving")
# -----------------------------------------------------------------------------
# Reconnecting: the PC sets DISCON; the main-loop hook clears it after the hold
HOLD_US = (sym["RECONNECT_HOLD_STEPS"] - 1) * 64


def reconnect_pass():
    """Set DISCON as the PC does, with the stock firmware configured at high
    speed, and run one main-loop pass. Returns the microseconds until DISCON
    was cleared, or None."""
    cpu.iram[sym["STOCK_CONFIGURATION"]] = 1
    cpu.set_bit(sym["STOCK_HIGH_SPEED"], 1)
    cpu.usbcs_writes.clear()
    cpu.usbirq_writes.clear()
    cpu.discon = True
    start = cpu.cycles
    main_loop_pass(cpu, gap_us=0)
    if cpu.discon or not cpu.usbcs_writes:
        return None
    return (cpu.usbcs_writes[-1][0] - start) / 12


def check_reconnected(us):
    report(us is not None and HOLD_US <= us <= HOLD_US + 200,
           "connected again after the hold (%d us)" % HOLD_US, "%s us" % us)
    check("one USBCS write: DISCON cleared, RENUM kept",
          [v for _, v in cpu.usbcs_writes], [0x82])
    check("old USB interrupt requests cleared first",
          ([v for _, v in cpu.usbirq_writes],
           cpu.usbirq_writes and cpu.usbirq_writes[0][0] <= cpu.usbcs_writes[0][0]), ([0xFF], True))
    check("stock firmware not configured, full speed until HSGRANT",
          (cpu.iram[sym["STOCK_CONFIGURATION"]], cpu.bit(sym["STOCK_HIGH_SPEED"])), (0, 0))


group("Reconnecting outside the mode")
main_loop_for(200)
check("no USBCS write while DISCON is clear", cpu.usbcs_writes, [])
check_reconnected(reconnect_pass())
main_loop_for(200)
check("nothing more on the next passes", (cpu.usbcs_writes[1:], cpu.usbirq_writes[1:]), ([], []))
t("still answers", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])

group("Reconnecting in the pin mode with the Driver Board powered", touches_pins=True)
t("enter, power up", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
checks_before = hw.checks
check_reconnected(reconnect_pass())
report(hw.checks - checks_before >= HOLD_US // 1100,
       "the Driver Board checked about once a millisecond while off the bus",
       "%d checks" % (hw.checks - checks_before))
check("still powered, in the mode", (var("mode_flags"), hw.out["power"], hw.power_offs), (ENTER | POWER, 1, 0))
check_idle_signals("after reconnecting")
t("a transfer after reconnecting (NOP)", data(opcode(FINAL_WAIT, command=ALL_COMMAND), 2, 1, [0x00]),
  reply(SUCCESS, 2, 1))
t("leave", config(CHANGE_MODE, 3, LEAVE), [SUCCESS, 3])
check_stock_pins("after leaving")

group("Reconnecting: the Driver Board goes while off the bus", touches_pins=True)
t("enter, power up", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
cpu.iram[sym["STOCK_CONFIGURATION"]] = 1
cpu.discon = True
hw.board = "absent"
main_loop_pass(cpu, gap_us=0)
check("switched off at once, DISCON cleared after the hold",
      (hw.out["power"], var("mode_flags"), cpu.discon), (0, ENTER, False))
check_idle_signals("after the board went")
# -----------------------------------------------------------------------------
# USB suspend: the Driver Board off before the stock firmware sleeps (its
# sleep makes every port pin an input), on again when the bus is back
NOP = data(opcode(FINAL_WAIT, command=ALL_COMMAND), 2, 1, [0x00])


def suspend_off():
    return cpu.bit(sym["SUSPEND_OFF"])


group("USB suspend: switched off on the suspend request, on again at the next SOF",
      touches_pins=True)
t("enter, power up", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
check("the pull-up transistor off: PA6, PA7 inputs", cpu.iram[OEA] & 0xC0, 0)
main_loop_for(5000)
check("powered while SOFs come", (hw.out["power"], hw.power_offs, suspend_off()), (1, 0, 0))
cpu.usbirq_writes.clear()
cpu.stop_sofs()
cpu.suspend_request = True
main_loop_pass(cpu)
check("one pass: switched off, SUSPEND_OFF set",
      (hw.out["power"], var("mode_flags"), suspend_off()), (0, ENTER, 1))
check("the suspend request left for the stock firmware", cpu.usbirq_writes, [])
check_idle_signals("switched off for the suspend")
main_loop_for(3000)
check("stays off while suspended", (hw.out["power"], hw.power_ons), (0, 1))
cpu.suspend_request = False                     # woken (resume), no SOF yet
main_loop_for(500)
check("stays off until a SOF comes", hw.out["power"], 0)
cpu.start_sofs()
main_loop_for(1100)
check("on again after the SOF, with the detection checks",
      (hw.out["power"], var("mode_flags"), suspend_off(), hw.power_ons), (1, ENTER | POWER, 0, 2))
t("a transfer after the suspend (NOP)", NOP, reply(SUCCESS, 2, 1))
t("leave", config(CHANGE_MODE, 3, LEAVE), [SUCCESS, 3])
check_stock_pins("after leaving (the pull-up transistor on again)")

group("USB suspend: suspended again during the power-up", touches_pins=True)
t("enter, power up", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
cpu.stop_sofs()
cpu.suspend_request = True
main_loop_pass(cpu)
cpu.suspend_request = False                     # a short resume: SOFs come


def suspend_again():
    cpu.stop_sofs()
    cpu.suspend_request = True


cpu.start_sofs()
cpu.idle(1100)                                  # a SOF has come
hw.at.append((cpu.cycles / 12 + 1000, suspend_again))  # 1 ms into the power-up
offs = hw.power_offs
main_loop_pass(cpu, gap_us=0)                   # the pass that powers up
check("powered up, then off again in the same pass: the stock firmware finds it off",
      (hw.power_ons, hw.power_offs - offs, hw.out["power"], suspend_off()), (2, 1, 0, 1))

group("USB suspend: switched off when SOFs stop, before the request", touches_pins=True)
t("enter, power up", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
main_loop_for(2000)
check("missed SOFs not made up in the pin mode (NOSYNSOF set)", cpu.nosynsof, True)
cpu.stop_sofs()
start = cpu.cycles
pass_start = start
while hw.out["power"] and cpu.cycles - start < 6000 * 12:
    pass_start = cpu.cycles                     # the pass that switches off
    main_loop_pass(cpu)                         # includes the 2 ms afterwards
us = (pass_start - start) / 12
gap = (sym["SOF_GAP_STEPS"] - 1) * 64
report(not hw.out["power"] and gap - 1000 <= us <= gap + 200,
       "off %d..%d us after the last SOF (frames 1 ms apart)" % (gap - 1000, gap + 200),
       "%.0f us" % us)
check("SUSPEND_OFF set", suspend_off(), 1)
cpu.start_sofs()
main_loop_for(1100)
check("on again when SOFs come back", (hw.out["power"], suspend_off()), (1, 0))

group("USB suspend: a transfer before the first SOF powers the board", touches_pins=True)
t("enter, power up", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
cpu.stop_sofs()
cpu.suspend_request = True
main_loop_pass(cpu)
check("off", (hw.out["power"], suspend_off()), (0, 1))
cpu.suspend_request = False
t("NOP: powered again first, then strobed", NOP, reply(SUCCESS, 2, 1))
check("powered, SUSPEND_OFF clear", (hw.out["power"], suspend_off(), hw.power_ons), (1, 0, 2))

group("USB suspend: the Driver Board gone when the bus is back", touches_pins=True)
t("enter, power up", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
cpu.stop_sofs()
cpu.suspend_request = True
main_loop_pass(cpu)
hw.board = "absent"
cpu.suspend_request = False
cpu.start_sofs()
main_loop_for(1100)
check("not powered, SUSPEND_OFF clear", (hw.out["power"], var("mode_flags"), suspend_off()),
      (0, ENTER, 0))
t("a transfer -> NO_DRIVER_BOARD", NOP, reply(NO_DRIVER_BOARD, 2, 0))

group("USB suspend: leaving the mode while switched off", touches_pins=True)
t("enter, power up", config(CHANGE_MODE, 1, ENTER | POWER), [SUCCESS, 1])
cpu.stop_sofs()
cpu.suspend_request = True
main_loop_pass(cpu)
t("leave", config(CHANGE_MODE, 2, LEAVE), [SUCCESS, 2])
check("SUSPEND_OFF clear", suspend_off(), 0)
check_stock_pins("after leaving while switched off")
cpu.suspend_request = False
cpu.start_sofs()
main_loop_for(1100)
check("nothing powered after leaving", (hw.out["power"], hw.power_ons), (0, 1))

group("USB suspend: loopback and the unpowered pin mode are left alone", touches_pins=True)
t("loopback", config(CHANGE_MODE, 1, ENTER_LOOPBACK), [SUCCESS, 1])
cpu.stop_sofs()
cpu.suspend_request = True
main_loop_for(3000)
check("loopback: nothing changes", (var("mode_flags"), suspend_off()), (ENTER_LOOPBACK, 0))
t("pins, unpowered", config(CHANGE_MODE, 2, ENTER), [SUCCESS, 2])
main_loop_for(3000)
cpu.suspend_request = False
cpu.start_sofs()
main_loop_for(1100)
check("unpowered: stays unpowered", (hw.out["power"], suspend_off(), hw.power_ons), (0, 0, 0))
check_hardware()
print("ALL PASS" if failures == 0 else "%d FAILED" % failures)
sys.exit(0 if failures == 0 else 1)
