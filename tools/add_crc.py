"""add_crc.py - store the extension's CRC in its hex file (CHECK_EXTENSION).

Usage:  py tools\\add_crc.py build\\usb2lt48.hex [more.hex ...]

The firmware's check_extension computes a CRC-16 (CCITT polynomial 1021h,
MSB first, initial value FFFFh, no final XOR) over
  - the version block  0008h..000Ah
  - the hook jumps     002Fh..0030h (AJMP), 0026h..0028h (LJMP on_opcode)
                       and 0036h..0038h (LJMP on_main_loop)
  - the code           2800h up to and including extension_crc,
and expects 0000h. extension_crc is the last two bytes of the code, so this
script puts the CRC of everything before it there, high byte first. The
assembler leaves them 0000h; a file whose last two bytes are not 0000h has
already been through this script and is left alone if its CRC is right.

The hex file is patched in place: only the record holding the CRC changes.
"""
import sys

VERSION_BLOCK = (0x0008, 3)
HOOKS = ((0x002F, 2), (0x0026, 3), (0x0036, 3))   # in check_extension's order
CODE_START = 0x2800
POLYNOMIAL = 0x1021
INITIAL = 0xFFFF


def crc16(data, crc=INITIAL):
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ POLYNOMIAL) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def read_hex(lines):
    """Returns {address: byte} for the data records."""
    memory = {}
    for line in lines:
        line = line.strip()
        if not line.startswith(":"):
            continue
        raw = bytes.fromhex(line[1:])
        count, address, kind = raw[0], (raw[1] << 8) | raw[2], raw[3]
        if kind == 0:
            for i in range(count):
                memory[address + i] = raw[4 + i]
    return memory


def checked_bytes(memory, crc_address):
    def span(start, length):
        try:
            return bytes(memory[a] for a in range(start, start + length))
        except KeyError as e:
            sys.exit("add_crc: address %04Xh is not in the hex file" % e.args[0])
    data = span(*VERSION_BLOCK)
    for hook in HOOKS:
        data += span(*hook)
    return data + span(CODE_START, crc_address - CODE_START)


def add_crc(path):
    """Stores the CRC in the hex file at path. Returns the CRC."""
    with open(path, newline="") as f:
        lines = f.readlines()
    memory = read_hex(lines)
    crc_address = max(memory) - 1
    stored = (memory[crc_address] << 8) | memory[crc_address + 1]
    crc = crc16(checked_bytes(memory, crc_address))
    if stored == crc:
        return crc
    if stored != 0:
        sys.exit("add_crc: %s: the last two bytes (%04Xh) are neither 0000h nor the CRC %04Xh"
                 % (path, stored, crc))
    patch = {crc_address: crc >> 8, crc_address + 1: crc & 0xFF}
    out = []
    for line in lines:
        text = line.rstrip("\r\n")
        ending = line[len(text):]
        if text.startswith(":"):
            raw = bytearray(bytes.fromhex(text[1:]))
            count, address, kind = raw[0], (raw[1] << 8) | raw[2], raw[3]
            if kind == 0 and any(address <= a < address + count for a in patch):
                for a, value in patch.items():
                    if address <= a < address + count:
                        raw[4 + a - address] = value
                raw[-1] = (-sum(raw[:-1])) & 0xFF
                text = ":" + raw.hex().upper()
        out.append(text + ending)
    with open(path, "w", newline="") as f:
        f.writelines(out)
    # The firmware's view: the CRC over everything including the stored CRC.
    check = crc16(checked_bytes(read_hex(out), crc_address + 2))
    if check != 0:
        sys.exit("add_crc: %s: check over the patched file gives %04Xh, not 0000h" % (path, check))
    return crc


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    for path in argv[1:]:
        crc = add_crc(path)
        print("%s: CRC %04Xh" % (path, crc))


if __name__ == "__main__":
    main(sys.argv)
