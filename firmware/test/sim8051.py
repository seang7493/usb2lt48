"""Minimal 8051 emulator for testing the USB2LT48 opcode hook on a PC.

It runs the assembled extension (Intel HEX) and models the part of the stock
USB2LPT firmware that calls it: the ProcessInOut loop, which reads opcodes
from a packet, handles opcodes below 21h itself and calls the hook at 002Fh
for the others. Only the 8051 instructions the extension uses are
implemented; anything else stops with an error, so a new instruction in the
extension shows up immediately.

Not modelled: flags other than C, register banks other than 0, most SFRs.
The reply goes through autopointer 2 into XDATA, as in the FX2: EP6FIFOBUF
for the bulk path.

Port pins: with a sim_hw.Hardware attached (cpu.hw), ports A, B and D have
an output latch and pins. An instruction that reads a port sees the pins
(the latch where the bit is an output). So do read-modify-write
instructions: unlike the 8051, the FX2 writes the pin level of an input
back into its latch (measured: v0.20 drove an LED pin high this way). The
model sees every change of the outputs.

Time: every instruction adds its FX2 cycle count (4 clocks = 83.3 ns at
48 MHz) to cpu.cycles, and timer 0 counts in mode 1 when TR0 is set, from
CLKOUT/12 (one tick per 3 cycles) or CLKOUT/4 if CKCON.T0M is set.
"""
import re

# Internal RAM addresses
ACC = 0xE0
B = 0xF0
DPL, DPH = 0x82, 0x83
AUTOPTRH2, AUTOPTRL2 = 0x9D, 0x9E
TCON, TMOD, TL0, TH0, CKCON = 0x88, 0x89, 0x8A, 0x8C, 0x8E
TR0_BIT = 0x8C          # bit address of TCON.4
CKCON_T0M = 0x08
CYCLES_PER_US = 12      # 48 MHz / 4 clocks per cycle
EP2LL = 0x5C            # stock firmware: bytes left in the packet (low)
EP2LH = 0x5D            # (high), "double djnz" form
# Low bytes of the FX2 registers reached with "movx @R0" (MPAGE = E6h)
XAUTODAT1_LOW = 0x7B    # packet bytes in
XAUTODAT2_LOW = 0x7C    # reply bytes out

RETURN_SENTINEL = 0xFFFF

# Ports (with a sim_hw.Hardware attached)
PORTS = (0x80, 0x90, 0xB0)      # IOA, IOB, IOD
PIN_BUSY_BIT = 0xB7             # IOD.7

# XDATA
USBCS = 0xE680
GPIFIDLECTL = 0xE6C2
USBCS_HSM = 0x80
USBCS_DISCON = 0x08
USBCS_RENUM = 0x02
USBCS_NOSYNSOF = 0x04
USBIRQ = 0xE65D
USBIRQ_SUSP = 0x08
USBFRAMEL = 0xE685
EP6FIFOBUF = 0xF800
RESET_DIAG = 0x3F00          # extension: LT48_RESET diagnostics in XRAM
RESET_DIAG_LEN = 10
BUSY_PROBE = 0x3F30          # extension test builds (SET_BUSY_PROBE): two 32-bit counts
BUSY_PROBE_LEN = 8


def load_hex(path):
    """Code memory from an Intel HEX file; unwritten bytes are A5h."""
    mem = bytearray([0xA5] * 0x10000)
    for line in open(path):
        line = line.strip()
        if not line.startswith(':'):
            continue
        b = bytes.fromhex(line[1:])
        count, addr, rectype = b[0], (b[1] << 8) | b[2], b[3]
        if rectype == 0:
            mem[addr:addr + count] = b[4:4 + count]
    return mem


def load_symbols(lst_path):
    """DATA, CODE, BIT and NUMBER (EQU) symbols from the ASEM-51 listing's
    symbol table: {NAME: address or value}."""
    symbols = {}
    for line in open(lst_path):
        m = re.match(r'^(\w+)\s+(?:DATA|CODE|BIT|NUMBER)\s+([0-9A-F]+)\s+\d+\s*$', line.strip())
        if m:
            symbols[m.group(1)] = int(m.group(2), 16)
    return symbols


class CPU:
    def __init__(self, code):
        self.code = code
        self.iram = bytearray(256)      # cleared, as the stock firmware does
        self.C = 0
        self.sp = 0x7F
        self.stack_ram = bytearray(256)
        self.packet_in = []             # bytes read through XAUTODAT1
        self.xdata = bytearray(0x10000)
        self.high_speed = True
        self.discon = False             # USBCS.DISCON: off the bus
        self.nosynsof = False           # USBCS.NOSYNSOF: no SOFs made up for missed ones
        self.usbcs_writes = []          # (cycles, value) of every USBCS write
        self.usbirq_writes = []         # (cycles, value) of every USBIRQ write
        self.suspend_request = False    # USBIRQ.SUSP: the bus has been idle 3 ms
        self.sof_stopped_frame = None   # frame number while no SOFs come (bus
                                        # idle); None: a SOF every millisecond
        self.cycles = 0
        self.timer_cycles = 0           # cycles not yet counted by timer 0
        self.hw = None                  # sim_hw.Hardware, if the pins are modelled
        self.writable_code = set()      # program RAM bytes the extension may write
                                        # besides RESET_DIAG (the stock LED operands)

    @property
    def A(self):
        return self.iram[ACC]

    @A.setter
    def A(self, v):
        self.iram[ACC] = v & 0xFF

    # The stack lives in indirect RAM. Above 7Fh that is not the SFR space,
    # which self.iram models at 80h..FFh, so it gets its own memory here.
    def push(self, v):
        self.sp += 1
        self.stack_ram[self.sp] = v & 0xFF

    def pop(self):
        v = self.stack_ram[self.sp]
        self.sp -= 1
        return v

    @staticmethod
    def rel(pc, offset):
        return (pc + (offset - 256 if offset > 127 else offset)) & 0xFFFF

    @staticmethod
    def bit_byte(addr):
        """Address of the byte holding a bit-addressable bit."""
        return 0x20 + (addr >> 3) if addr < 0x80 else addr & 0xF8

    def bit(self, addr):
        """Value of a bit-addressable bit."""
        return (self.iram[self.bit_byte(addr)] >> (addr & 7)) & 1

    def set_bit(self, addr, v):
        byte = self.bit_byte(addr)
        if v:
            self.iram[byte] |= 1 << (addr & 7)
        else:
            self.iram[byte] &= ~(1 << (addr & 7)) & 0xFF

    @property
    def microseconds(self):
        return self.cycles / CYCLES_PER_US

    def run_timer(self, cycles):
        """Let timer 0 count for the given number of cycles."""
        if not self.bit(TR0_BIT):
            return
        if self.iram[TMOD] & 0x0F != 0x01:
            raise Exception("timer 0 runs in a mode other than 1: TMOD %02X" % self.iram[TMOD])
        self.timer_cycles += cycles
        per_tick = 1 if self.iram[CKCON] & CKCON_T0M else 3
        ticks, self.timer_cycles = divmod(self.timer_cycles, per_tick)
        t = ((self.iram[TH0] << 8) | self.iram[TL0]) + ticks
        self.iram[TH0] = (t >> 8) & 0xFF
        self.iram[TL0] = t & 0xFF

    def idle(self, microseconds):
        """Time passing outside the extension (between USB packets)."""
        cycles = int(microseconds * CYCLES_PER_US)
        self.cycles += cycles
        self.run_timer(cycles)

    def call(self, addr):
        """Call a subroutine and run until it returns."""
        self.push(RETURN_SENTINEL & 0xFF)
        self.push(RETURN_SENTINEL >> 8)
        pc = addr
        while pc != RETURN_SENTINEL:
            pc = self.step(pc)

    @property
    def autoptr2(self):
        return (self.iram[AUTOPTRH2] << 8) | self.iram[AUTOPTRL2]

    @autoptr2.setter
    def autoptr2(self, a):
        self.iram[AUTOPTRH2] = (a >> 8) & 0xFF
        self.iram[AUTOPTRL2] = a & 0xFF

    @property
    def dptr(self):
        return (self.iram[DPH] << 8) | self.iram[DPL]

    @dptr.setter
    def dptr(self, a):
        self.iram[DPH] = (a >> 8) & 0xFF
        self.iram[DPL] = a & 0xFF

    def movx_read(self, ri=0):
        """movx A,@Ri (register bank 0): only XAUTODAT1 is used."""
        if self.iram[ri] != XAUTODAT1_LOW:
            raise Exception("movx read from %02X" % self.iram[ri])
        return self.packet_in.pop(0) if self.packet_in else 0xEE

    def movx_write(self, v, ri=0):
        """movx @Ri,A (register bank 0): only XAUTODAT2 is used."""
        if self.iram[ri] != XAUTODAT2_LOW:
            raise Exception("movx write to %02X" % self.iram[ri])
        self.xdata[self.autoptr2] = v
        self.autoptr2 = self.autoptr2 + 1

    def movx_read_dptr(self):
        if self.dptr < 0x4000:                     # the FX2's program RAM (16 KB)
            return self.code[self.dptr]
        if self.dptr == USBCS:          # RENUM: the stock firmware answers requests
            return ((USBCS_HSM if self.high_speed else 0) | USBCS_RENUM
                    | (USBCS_DISCON if self.discon else 0)
                    | (USBCS_NOSYNSOF if self.nosynsof else 0))
        if self.dptr == GPIFIDLECTL and self.hw:
            return self.hw.idlectl
        if self.dptr == USBIRQ:
            return USBIRQ_SUSP if self.suspend_request else 0
        if self.dptr == USBFRAMEL:
            return self.frame() & 0xFF
        raise Exception("movx read from %04X" % self.dptr)

    def frame(self):
        """The USB frame number: one more every millisecond while SOFs come.
        While none come, the FX2 makes them up (frame number too) unless
        USBCS.NOSYNSOF is set (seen on the adapter: the gap never showed)."""
        if self.sof_stopped_frame is not None and self.nosynsof:
            return self.sof_stopped_frame
        return self.cycles // 12000

    def stop_sofs(self):
        """The bus goes idle: no more SOFs (the frame number stays)."""
        self.sof_stopped_frame = self.frame()

    def start_sofs(self):
        self.sof_stopped_frame = None

    def movx_write_dptr(self, v):
        if self.dptr == USBCS:
            self.usbcs_writes.append((self.cycles, v))
            self.discon = bool(v & USBCS_DISCON)
            self.nosynsof = bool(v & USBCS_NOSYNSOF)
            return
        if self.dptr == USBIRQ:
            self.usbirq_writes.append((self.cycles, v))
            return
        if self.dptr == GPIFIDLECTL and self.hw:
            self.hw.idlectl = v
            return
        if (RESET_DIAG <= self.dptr < RESET_DIAG + RESET_DIAG_LEN
                or BUSY_PROBE <= self.dptr < BUSY_PROBE + BUSY_PROBE_LEN
                or self.dptr in self.writable_code):
            self.code[self.dptr] = v            # program/data RAM
            return
        if not EP6FIFOBUF <= self.dptr < EP6FIFOBUF + 0x400:
            raise Exception("movx write to %04X" % self.dptr)
        self.xdata[self.dptr] = v

    # Instructions that write a direct byte (its address from the operands),
    # and the read-modify-write ones among them
    WRITES_DIRECT = {0x75, 0xF5, 0x53, 0x43, 0x63, 0x52, 0x42, 0x62, 0x05, 0x15, 0xD5,
                     0xC5} | set(range(0x88, 0x90))
    WRITES_BIT = {0xD2, 0xC2, 0xB2, 0x92, 0x10}

    def destination(self, op, b1, b2):
        if op in self.WRITES_DIRECT:
            return b1
        if op == 0x85:
            return b2
        if op in self.WRITES_BIT:
            return self.bit_byte(b1)
        return None

    # FX2 cycles of the instructions whose count is not simply their length
    # in bytes (EZ-USB TRM, instruction set table)
    SPECIAL_CYCLES = {
        0x22: 4,                                    # ret
        0x02: 4,                                    # ljmp (the hooks' way up)
        0x12: 4,                                    # lcall (between code pages)
        0xB4: 4, 0xB5: 4,                           # cjne
        0xB8: 4, 0xB9: 4, 0xBA: 4, 0xBB: 4, 0xBC: 4, 0xBD: 4, 0xBE: 4, 0xBF: 4,
        0x80: 3, 0x40: 3, 0x50: 3, 0x60: 3, 0x70: 3,    # sjmp jc jnc jz jnz
        0x20: 4, 0x30: 4,                           # jb jnb
        0xD5: 4,                                    # djnz direct
        0x93: 3, 0xA3: 3,                           # movc, inc DPTR
        0xE0: 2, 0xF0: 2, 0xE2: 2, 0xF2: 2, 0xE3: 2, 0xF3: 2,     # movx
    }

    def step(self, pc):
        """Execute one instruction at pc; return the next pc."""
        op = self.code[pc]
        hw = self.hw
        if hw:
            b1, b2 = self.code[pc + 1], self.code[pc + 2]
            dest = self.destination(op, b1, b2)
            hw.before(self, (op in (0x20, 0x30, 0xA2, 0x10) and b1 == PIN_BUSY_BIT)
                      or (op == 0xE5 and b1 == 0xB0))     # mov A,IOD reads Busy too
            for port in PORTS:                      # pins, also for read-modify-write
                self.iram[port] = hw.view(self, port)
        next_pc = self.execute(pc)
        if hw and dest in PORTS:
            hw.latch[dest] = self.iram[dest]
        if op & 0x0F == 0x01:                       # ajmp, acall
            cycles = 3
        elif 0xD8 <= op <= 0xDF:                    # djnz Rn
            cycles = 3
        else:
            cycles = self.SPECIAL_CYCLES.get(op, (next_pc - pc) & 0xFFFF)
        self.cycles += cycles
        self.run_timer(cycles)
        if hw:
            hw.after(self)
        return next_pc

    def execute(self, pc):
        c, I = self.code, self.iram
        op, b1, b2 = c[pc], c[pc + 1], c[pc + 2]

        # Jumps and calls
        if op & 0x1F == 0x01:                       # ajmp addr11
            return ((pc + 2) & 0xF800) | ((op >> 5) << 8) | b1
        if op & 0x1F == 0x11:                       # acall addr11
            ret = pc + 2
            self.push(ret & 0xFF)
            self.push(ret >> 8)
            return ((pc + 2) & 0xF800) | ((op >> 5) << 8) | b1
        if op == 0x02:                              # ljmp addr16
            return (b1 << 8) | b2
        if op == 0x12:                              # lcall addr16
            ret = pc + 3
            self.push(ret & 0xFF)
            self.push(ret >> 8)
            return (b1 << 8) | b2
        if op == 0x22:                              # ret
            hi = self.pop()
            lo = self.pop()
            return (hi << 8) | lo
        if op == 0xB5:                              # cjne A,direct,rel
            self.C = 1 if self.A < I[b1] else 0
            return self.rel(pc + 3, b2) if self.A != I[b1] else pc + 3
        if op == 0x80:                              # sjmp rel
            return self.rel(pc + 2, b1)
        if op == 0x40:                              # jc rel
            return self.rel(pc + 2, b1) if self.C else pc + 2
        if op == 0x50:                              # jnc rel
            return self.rel(pc + 2, b1) if not self.C else pc + 2
        if op == 0x60:                              # jz rel
            return self.rel(pc + 2, b1) if self.A == 0 else pc + 2
        if op == 0x70:                              # jnz rel
            return self.rel(pc + 2, b1) if self.A else pc + 2
        if op == 0x20:                              # jb bit,rel
            return self.rel(pc + 3, b2) if self.bit(b1) else pc + 3
        if op == 0x30:                              # jnb bit,rel
            return self.rel(pc + 3, b2) if not self.bit(b1) else pc + 3
        if op == 0xB4:                              # cjne A,#data,rel
            self.C = 1 if self.A < b1 else 0
            return self.rel(pc + 3, b2) if self.A != b1 else pc + 3
        if 0xB8 <= op <= 0xBF:                      # cjne Rn,#data,rel
            r = I[op - 0xB8]
            self.C = 1 if r < b1 else 0
            return self.rel(pc + 3, b2) if r != b1 else pc + 3
        if op == 0xD5:                              # djnz direct,rel
            I[b1] = (I[b1] - 1) & 0xFF
            return self.rel(pc + 3, b2) if I[b1] else pc + 3
        if 0xD8 <= op <= 0xDF:                      # djnz Rn,rel
            n = op - 0xD8
            I[n] = (I[n] - 1) & 0xFF
            return self.rel(pc + 2, b1) if I[n] else pc + 2

        # Moves
        if 0xF8 <= op <= 0xFF: I[op - 0xF8] = self.A; return pc + 1     # mov Rn,A
        if 0xE8 <= op <= 0xEF: self.A = I[op - 0xE8]; return pc + 1     # mov A,Rn
        if 0x78 <= op <= 0x7F: I[op - 0x78] = b1; return pc + 2         # mov Rn,#data
        if 0x88 <= op <= 0x8F: I[b1] = I[op - 0x88]; return pc + 2      # mov direct,Rn
        if op == 0x85: I[b2] = I[b1]; return pc + 3                     # mov direct,direct (src, dst)
        if op == 0x75: I[b1] = b2; return pc + 3                        # mov direct,#data
        if op == 0xE5: self.A = I[b1]; return pc + 2                    # mov A,direct
        if op == 0xF5: I[b1] = self.A; return pc + 2                    # mov direct,A
        if op == 0x74: self.A = b1; return pc + 2                       # mov A,#data
        if op == 0xE4: self.A = 0; return pc + 1                        # clr A
        if 0xA8 <= op <= 0xAF: I[op - 0xA8] = I[b1]; return pc + 2      # mov Rn,direct
        if op == 0x90: self.dptr = (b1 << 8) | b2; return pc + 3        # mov DPTR,#data16
        if op == 0x93: self.A = c[(self.A + self.dptr) & 0xFFFF]; return pc + 1   # movc A,@A+DPTR
        if op == 0xE0: self.A = self.movx_read_dptr(); return pc + 1    # movx A,@DPTR
        if op == 0xF0: self.movx_write_dptr(self.A); return pc + 1      # movx @DPTR,A
        if op == 0xE2: self.A = self.movx_read(); return pc + 1         # movx A,@R0
        if op == 0xF2: self.movx_write(self.A); return pc + 1           # movx @R0,A
        if op == 0xE3: self.A = self.movx_read(1); return pc + 1        # movx A,@R1
        if op == 0xF3: self.movx_write(self.A, 1); return pc + 1        # movx @R1,A

        # Logic and arithmetic (only C is modelled)
        if op == 0x54: self.A &= b1; return pc + 2                      # anl A,#data
        if op == 0x55: self.A &= I[b1]; return pc + 2                   # anl A,direct
        if 0x58 <= op <= 0x5F: self.A &= I[op - 0x58]; return pc + 1    # anl A,Rn
        if op == 0x53: I[b1] &= b2; return pc + 3                       # anl direct,#data
        if op == 0x43: I[b1] |= b2; return pc + 3                       # orl direct,#data
        if op == 0xD2: self.set_bit(b1, 1); return pc + 2               # setb bit
        if op == 0xC2: self.set_bit(b1, 0); return pc + 2               # clr bit
        if op == 0x13:                                                  # rrc A
            a = self.A
            self.A = (a >> 1) | (self.C << 7)
            self.C = a & 1
            return pc + 1
        if op == 0x44: self.A |= b1; return pc + 2                      # orl A,#data
        if 0x48 <= op <= 0x4F: self.A |= I[op - 0x48]; return pc + 1    # orl A,Rn
        if op == 0x45: self.A |= I[b1]; return pc + 2                   # orl A,direct
        if op == 0x64: self.A ^= b1; return pc + 2                      # xrl A,#data
        if op == 0x65: self.A ^= I[b1]; return pc + 2                   # xrl A,direct
        if op == 0x63: I[b1] ^= b2; return pc + 3                       # xrl direct,#data
        if op == 0xF4: self.A ^= 0xFF; return pc + 1                    # cpl A
        if op == 0xC4: self.A = ((self.A << 4) | (self.A >> 4)); return pc + 1   # swap A
        if op == 0x23: self.A = ((self.A << 1) | (self.A >> 7)); return pc + 1   # rl A
        if op == 0x03: self.A = ((self.A >> 1) | (self.A << 7)); return pc + 1   # rr A
        if op == 0x04: self.A += 1; return pc + 1                       # inc A
        if op == 0x14: self.A -= 1; return pc + 1                       # dec A
        if 0x08 <= op <= 0x0F: I[op - 0x08] = (I[op - 0x08] + 1) & 0xFF; return pc + 1   # inc Rn
        if 0x18 <= op <= 0x1F: I[op - 0x18] = (I[op - 0x18] - 1) & 0xFF; return pc + 1   # dec Rn
        if op == 0x05: I[b1] = (I[b1] + 1) & 0xFF; return pc + 2        # inc direct
        if op == 0x15: I[b1] = (I[b1] - 1) & 0xFF; return pc + 2        # dec direct
        if op == 0xA3: self.dptr = self.dptr + 1; return pc + 1         # inc DPTR
        if op in (0x24, 0x25, 0x34, 0x35):          # add/addc A,#data / A,direct
            t = self.A + (b1 if op & 1 == 0 else I[b1]) + (self.C if op >= 0x34 else 0)
            self.C = 1 if t > 255 else 0
            self.A = t
            return pc + 2
        if 0x98 <= op <= 0x9F:                                          # subb A,Rn
            t = self.A - I[op - 0x98] - self.C
            self.C = 1 if t < 0 else 0
            self.A = t
            return pc + 1
        if op in (0x94, 0x95):                                          # subb A,#data / A,direct
            t = self.A - (b1 if op == 0x94 else I[b1]) - self.C
            self.C = 1 if t < 0 else 0
            self.A = t
            return pc + 2
        if op == 0xC3: self.C = 0; return pc + 1                        # clr C
        if op == 0xB3: self.C ^= 1; return pc + 1                       # cpl C
        if op == 0xA2: self.C = self.bit(b1); return pc + 2             # mov C,bit
        if op == 0x92: self.set_bit(b1, self.C); return pc + 2          # mov bit,C
        if op == 0x82: self.C &= self.bit(b1); return pc + 2            # anl C,bit
        if op == 0x33:                                                  # rlc A
            a = self.A
            self.A = (a << 1) | self.C
            self.C = a >> 7
            return pc + 1
        if op == 0x52: I[b1] &= self.A; return pc + 2                   # anl direct,A
        if op == 0x42: I[b1] |= self.A; return pc + 2                   # orl direct,A
        if op == 0xC5:                                                  # xch A,direct
            self.A, I[b1] = I[b1], self.A
            return pc + 2
        if op == 0xD3: self.C = 1; return pc + 1                        # setb C
        if op == 0x00: return pc + 1                                    # nop
        if 0x68 <= op <= 0x6F: self.A ^= I[op - 0x68]; return pc + 1    # xrl A,Rn
        if 0xC8 <= op <= 0xCF:                                          # xch A,Rn
            self.A, I[op - 0xC8] = I[op - 0xC8], self.A
            return pc + 1
        if op in (0x76, 0x77): I[I[op - 0x76]] = b1; return pc + 2      # mov @Ri,#data
        if op in (0xE6, 0xE7): self.A = I[I[op - 0xE6]]; return pc + 1  # mov A,@Ri
        if op in (0xF6, 0xF7): I[I[op - 0xF6]] = self.A; return pc + 1  # mov @Ri,A
        if op == 0xC0: self.push(I[b1]); return pc + 2                  # push direct
        if op == 0xD0: I[b1] = self.pop(); return pc + 2                # pop direct
        if 0x28 <= op <= 0x2F:                                          # add A,Rn
            t = self.A + I[op - 0x28]
            self.C = 1 if t > 255 else 0
            self.A = t
            return pc + 1
        if 0x38 <= op <= 0x3F:                                          # addc A,Rn
            t = self.A + I[op - 0x38] + self.C
            self.C = 1 if t > 255 else 0
            self.A = t
            return pc + 1

        raise Exception("unimplemented opcode %02X at %04X" % (op, pc))


STOCK_READ_VALUE = 0x55     # what the model returns for stock read opcodes


def process_packet(cpu, pkt, reply_base=EP6FIFOBUF):
    """Model of the stock ProcessInOut loop for one OUT packet.
    Returns the reply bytes. reply_base is where autopointer 2 starts:
    EP6FIFOBUF on the bulk path; give another address to model the HID path."""
    cpu.packet_in = list(pkt)
    cpu.autoptr2 = reply_base
    n = len(pkt)
    if n == 0:
        return []
    def stock_reply(v):
        cpu.xdata[cpu.autoptr2] = v
        cpu.autoptr2 = cpu.autoptr2 + 1
    I = cpu.iram
    I[EP2LL] = n & 0xFF                          # double-djnz form of n
    I[EP2LH] = (n >> 8) + (1 if n & 0xFF else 0)

    def count_down():
        """Stock firmware: one byte consumed; False when none are left."""
        I[EP2LL] = (I[EP2LL] - 1) & 0xFF
        if I[EP2LL]:
            return True
        I[EP2LH] = (I[EP2LH] - 1) & 0xFF
        return I[EP2LH] != 0

    while True:
        if not cpu.packet_in:
            raise Exception("ran past the end of the packet")
        op = cpu.packet_in.pop(0)
        if op >= 0x21:
            cpu.A = op
            I[0] = XAUTODAT1_LOW
            cpu.call(0x002F)
            if cpu.C:
                break
        elif 0x10 <= op <= 0x1F:
            stock_reply(STOCK_READ_VALUE)
        else:
            if not count_down():                 # missing second byte
                break
            cpu.packet_in.pop(0)
        if not count_down():
            break
    return list(cpu.xdata[reply_base:cpu.autoptr2])


def main_loop_pass(cpu, gap_us=20):
    """One pass of the stock main loop: the main-loop hook at 0036h, then
    some time for the rest of the loop."""
    cpu.call(0x0036)
    cpu.idle(gap_us)
