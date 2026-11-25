"""Minimal 8051 emulator for testing the USB2LT48 opcode hook on a PC.

It runs the assembled extension (Intel HEX) and models the part of the stock
USB2LPT firmware that calls it: the ProcessInOut loop, which reads opcodes
from a packet, handles opcodes below 21h itself and calls the hook at 002Fh
for the others. Only the 8051 instructions the extension uses are
implemented; anything else stops with an error, so a new instruction in the
extension shows up immediately.
"""
import sys
def load_hex(path):
    mem=bytearray([0xA5]*0x10000)
    for line in open(path):
        line=line.strip()
        if not line.startswith(':'): continue
        b=bytes.fromhex(line[1:]); n=b[0]; a=(b[1]<<8)|b[2]; t=b[3]
        if t==0: mem[a:a+n]=b[4:4+n]
    return mem
class CPU:
    def __init__(s,code):
        s.code=code; s.iram=bytearray(256); s.C=0; s.sp=0x7F
        s.xin=[]; s.xout=[]; s.cycles=0
    def r(s,n): return s.iram[n]
    @property
    def A(s): return s.iram[0xE0]
    @A.setter
    def A(s,v): s.iram[0xE0]=v&0xFF
    def push(s,v): s.sp+=1; s.iram[s.sp]=v&0xFF
    def pop(s): v=s.iram[s.sp]; s.sp-=1; return v
    def rel(s,pc,o): return (pc+(o-256 if o>127 else o))&0xFFFF
    def call(s,addr):
        # push sentinel return 0xFFFF and run until ret pops it
        s.push(0xFF); s.push(0xFF); pc=addr
        while True:
            pc=s.step(pc)
            if pc==0xFFFF: return
    def movx_r(s):
        r0=s.iram[0]  # only @R0 used
        if r0==0x7B:
            return s.xin.pop(0) if s.xin else 0xEE
        raise Exception("movx read %02x"%r0)
    def movx_w(s,v):
        if s.iram[0]==0x7C: s.xout.append(v)
        else: raise Exception("movx write %02x"%s.iram[0])
    def step(s,pc):
        c=s.code; op=c[pc]; b1=c[pc+1]; b2=c[pc+2]; I=s.iram
        if op&0x1F==0x01:  # ajmp
            return ((pc+2)&0xF800)|((op>>5)<<8)|b1
        if op&0x1F==0x11:  # acall
            ret=pc+2; s.push(ret&0xFF); s.push(ret>>8); return ((pc+2)&0xF800)|((op>>5)<<8)|b1
        if op==0x22: hi=s.pop(); lo=s.pop(); return (hi<<8)|lo
        if 0xF8<=op<=0xFF: I[op-0xF8]=s.A; return pc+1          # mov Rn,A
        if 0xE8<=op<=0xEF: s.A=I[op-0xE8]; return pc+1          # mov A,Rn
        if 0x78<=op<=0x7F: I[op-0x78]=b1; return pc+2           # mov Rn,#
        if 0x88<=op<=0x8F: I[b1]=I[op-0x88]; return pc+2         # mov dir,Rn
        if op==0x85: I[b2]=I[b1]; return pc+3                    # mov dir,dir (src,dst)
        if op==0x75: I[b1]=b2; return pc+3                       # mov dir,#
        if op==0x74: s.A=b1; return pc+2
        if op==0xE4: s.A=0; return pc+1
        if op==0xB4:  # cjne A,#,rel
            s.C=1 if s.A<b1 else 0; return s.rel(pc+3,b2) if s.A!=b1 else pc+3
        if op==0x40: return s.rel(pc+2,b1) if s.C else pc+2
        if op==0x50: return s.rel(pc+2,b1) if not s.C else pc+2
        if op==0x70: return s.rel(pc+2,b1) if s.A else pc+2
        if op==0x80: return s.rel(pc+2,b1)
        if op==0x54: s.A=s.A&b1; return pc+2
        if 0x48<=op<=0x4F: s.A=s.A|I[op-0x48]; return pc+1     # orl A,Rn
        if op==0x45: s.A=s.A|I[b1]; return pc+2                  # orl A,dir
        if op==0x24: t=s.A+b1; s.C=1 if t>255 else 0; s.A=t; return pc+2
        if op==0xD5: I[b1]=(I[b1]-1)&0xFF; return s.rel(pc+3,b2) if I[b1] else pc+3
        if op==0xE2: s.A=s.movx_r(); return pc+1
        if op==0xF2: s.movx_w(s.A); return pc+1
        if op==0xC3: s.C=0; return pc+1
        if op==0xD3: s.C=1; return pc+1
        raise Exception("unimplemented opcode %02X at %04X"%(op,pc))

def process_packet(cpu,pkt):
    """Model of the stock ProcessInOut: returns reply bytes."""
    cpu.xin=list(pkt); cpu.xout=[]
    n=len(pkt)
    if n==0: return []
    I=cpu.iram
    I[0x5C]=n&0xFF; I[0x5D]=((n-1)>>8)+1 if n else 0   # double-djnz form
    I[0x5D]=(n>>8)+(1 if n&0xFF else 0)
    def dec():
        I[0x5C]=(I[0x5C]-1)&0xFF
        if I[0x5C]: return True
        I[0x5D]=(I[0x5D]-1)&0xFF
        return I[0x5D]!=0
    while True:
        op=cpu.xin.pop(0) if cpu.xin else None
        if op is None: raise Exception("ran past packet")
        if op>=0x21:
            cpu.A=op; I[0]=0x7B; cpu.call(0x002F)
            if cpu.C: break
        elif op&0x10 and op<0x20:
            cpu.xout.append(0x55)   # stock read: fake value
        else:
            if not dec(): break      # missing second byte (stock: PendingByte)
            cpu.xin.pop(0)
        if not dec(): break
    return cpu.xout
