"""Tests for extension version 0.1, run on the PC with the 8051 emulator.

Usage: python firmware/test/test_v01.py [build/usb2lt48.hex]
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim8051 import load_hex, CPU, process_packet
code = load_hex(sys.argv[1] if len(sys.argv) > 1 else os.path.join("build", "usb2lt48.hex"))
cpu=CPU(code)
def t(name,pkt,exp):
    got=process_packet(cpu,bytes(pkt))
    ok = got==exp
    print(("PASS" if ok else "FAIL"), name, [hex(x) for x in got], "" if ok else "expected %s"%[hex(x) for x in exp])
    return ok
allok=True
allok&=t("HOWFN success",[0x30,1,0x34,0x12],[0,1])
allok&=t("HOWFN with a-bit",[0x38,2,0,0],[0,2])
allok&=t("ChangeMode leave",[0x31,3,0,0],[0,3])
allok&=t("ChangeMode enter -> BAD_PARAMETER",[0x31,4,1,0],[3,4])
allok&=t("HOWFN then ChangeMode 0 -> high word nonzero -> BAD_PARAMETER",[0x30,5,1,0, 0x31,6,0,0],[0,5,3,6])
allok&=t("HOWFN cleared by next op",[0x30,7,1,0, 0x30,8,0,0, 0x31,9,0,0],[0,7,0,8,0,9])
allok&=t("HOWFN applies to next only (special fn clears)",[0x30,10,1,0, 0x21,0xAA, 0x31,11,0,0],[0,10,0,11])
allok&=t("config 32h -> BAD_MODE, rest discarded",[0x32,12,0,0, 0x30,13,0,0],[6,12])
allok&=t("config 3Dh -> BAD_MODE",[0x3D,14,0,0],[6,14])
allok&=t("config 36h -> BAD_OPCODE",[0x36,15,0,0],[2,15])
allok&=t("config 3Fh -> BAD_OPCODE",[0x3F,16,0,0],[2,16])
allok&=t("special fns no reply, continue",[0x21,1,0x2F,2,0x24,3, 0x30,17,0,0],[0,17])
allok&=t("stock ops mixed",[0x10, 0x30,18,0,0, 0x00,0x55, 0x11],[0x55,0,18,0x55])
allok&=t("data op -> BAD_MODE",[0x40,19,1,0, 0x30,20,0,0],[6,19,1,0])
allok&=t("data op FFh",[0xFF,21,5,3,1,2,3,4],[6,21,1,0])
allok&=t("truncated config (no seq)",[0x30],[4,0])
allok&=t("truncated config (seq, no params)",[0x30,22],[4,22])
allok&=t("truncated config (one param)",[0x30,23,0],[4,23])
allok&=t("truncated data (no seq)",[0x40],[4,0,1,0])
allok&=t("truncated special fn",[0x30,24,0,0,0x22],[0,24])
# long packet > 256 bytes: 70 config ops (280 bytes)
pkt=[];exp=[]
for i in range(70): pkt+= [0x30,i,0,0]; exp+=[0,i]
allok&=t("280-byte packet of 70 config ops",pkt,exp)
pkt=[0x21,0]*130+[0x30,99,0,0]
allok&=t("264 bytes special fns then config",pkt,[0,99])
print("ALL PASS" if allok else "SOME FAILED")
sys.exit(0 if allok else 1)
