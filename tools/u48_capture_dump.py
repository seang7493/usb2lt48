"""Print a USB2LT48 capture (USB2LT48_CAPTURE, pcapng) as text, without Wireshark.

  python tools\\u48_capture_dump.py CAPTURE.pcapng [--usb] [--notes] [--all]

By default: opens, closes, IOCTLs and transfers (TT_BEGIN/END with their
buffer bytes). --usb adds the USB packets (decoded as USB2LT48 packets),
--notes the text log lines, --all both. The record format is described in
shim/u48_capture.h; Wireshark reads the same file with
tools/wireshark/usb2lt48.lua.
"""
import struct
import sys
import time

KINDS = {1: 'OPEN', 2: 'CLOSE', 3: 'IOCTL_BEGIN', 4: 'IOCTL_END', 5: 'TT_BEGIN', 6: 'TT_END', 7: 'NOTE'}
IOCTLS = {0x02: 'INOUT_PORT', 0x03: 'INOUT_PORT_MACRO', 0x0F: 'WINDRIVER_VERSION', 0x1A: 'KP_OPEN',
          0x1B: 'KP_CLOSE', 0x1C: 'KP_CALL', 0x26: 'SLEEP', 0x2A: 'CARD_UNLOCK_V40', 0x51: 'DO_LICENSE',
          0x55: 'CARD_LOCK_V50'}
RCS = {0: 'SUCCESS', 1: 'ASSERT_FAILED', 2: 'BAD_OPCODE', 3: 'BAD_PARAMETER', 4: 'BAD_PACKING',
       5: 'BUSY_TIMEOUT', 6: 'BAD_MODE', 7: 'NO_DRIVER_BOARD', 8: 'LT48_UNPOWERED',
       9: 'EXTENSION_CORRUPT', 10: 'LT48_RESET_FAILED', 11: 'SEQUENCE_ERROR'}
CONFIG = ['HighOrderWordForNext', 'ChangeOperatingMode', 'BusyDurationTimeout', 'AssertionCheckIgnoreBits',
          'AssertionCheckPeriod', 'AssertionCheckCounter', 'LoopbackBusyDuration', '(undefined)']
SCHEDULES = ['FinalSkip', 'FinalWait', 'FinalTest', 'FinalRead', 'OverlappedSkip', 'OverlappedWait',
             'ArrayTest', 'ArrayRead']
CLASSES = {0: 'not defined', 1: 'hardware', 2: 'configuration'}


def hexs(b, limit=48):
    s = ' '.join('%02X' % x for x in b[:limit])
    return s + (' ... (%d bytes)' % len(b) if len(b) > limit else '')


def blocks(data):
    """(type, body) of every pcapng block"""
    at, little = 0, True
    while at + 12 <= len(data):
        btype = struct.unpack_from('<I', data, at)[0]
        if btype == 0x0A0D0D0A:
            little = struct.unpack_from('<I', data, at + 8)[0] == 0x1A2B3C4D
        e = '<' if little else '>'
        blen = struct.unpack_from(e + 'I', data, at + 4)[0]
        if blen < 12 or at + blen > len(data):
            print('(cut off at byte %d)' % at)
            return
        yield btype, data[at + 8:at + blen - 4], e
        at += blen


def options(body, at, e):
    out = {}
    while at + 4 <= len(body):
        code, n = struct.unpack_from(e + 'HH', body, at)
        if code == 0:
            break
        out.setdefault(code, []).append(body[at + 4:at + 4 + n])
        at += 4 + ((n + 3) & ~3)
    return out


class Reader:
    def __init__(self, b):
        self.b, self.at = b, 0

    def u32(self):
        v = struct.unpack_from('<I', self.b, self.at)[0]
        self.at += 4
        return v

    def raw(self, n):
        v = self.b[self.at:self.at + n]
        self.at += n
        return v

    def sized(self):
        return self.raw(self.u32())

    def rest(self):
        return self.b[self.at:]


LT48XP_SIZE = 54    # the LabTool-48XP's LtTransfer_t; the LT48's is 52


def lt_unpack(b):
    """The fields of an LtTransfer_t in the LT48's order, from either layout
    (the 48XP's BufferPtr is 64 bits, its upper half dropped), or None"""
    if len(b) == LT48XP_SIZE:
        return struct.unpack('<IIIIIIIIIIxxxxHHIBB', b)
    return struct.unpack_from('<IIIIIIIIIIHHIBB', b) if len(b) >= 52 else None


def lt_transfer(b):
    f = lt_unpack(b)
    if not f:
        return 'LtTransfer_t (%d bytes): %s' % (len(b), hexs(b))
    return ('[48XP] ' if len(b) == LT48XP_SIZE else '') + ('cfg/base %X ret/resume %08X pad %02X op %02X p %02X %02X %02X buf %08X vs %u rs %u cf %u cba %02X cbi %02X'
            % (f[0], f[2], f[3] & 0xFF, f[4] & 0xFF, f[5] & 0xFF, f[6] & 0xFF, f[7] & 0xFF, f[9], f[10], f[11],
               f[12], f[13], f[14]))


def ioctl_name(code):
    fn = (code >> 2) & 0xFFF
    if (code >> 16) == 0x8000 + 5432 and fn >= 0x901:
        n = fn - 0x901
        return 'WINDRVR %02X %s' % (n, IOCTLS.get(n, '(not known to the shim)'))
    return 'device %04X function %03X' % (code >> 16, fn)


def driver_record(b, show_notes):
    r = Reader(b)
    kind, version, _ = struct.unpack_from('<BBH', b)
    r.at = 4
    call, thread = r.u32(), r.u32()
    name = KINDS.get(kind, 'kind %d' % kind)
    if kind == 7:
        return ('NOTE %s' % r.rest().decode('utf-8', 'replace').rstrip()) if show_notes else None
    head = '%-11s #%-5d' % (name, call)
    if kind == 1:
        h, taken, access, err = r.u32(), r.u32(), r.u32(), r.u32()
        return '%s %s -> %08X %s%s' % (head, r.rest().decode('utf-8', 'replace'), h,
                                       'shim' if taken else 'to Windows', ', error %d' % err if err else '')
    if kind == 2:
        h, taken = r.u32(), r.u32()
        return '%s %08X %s' % (head, h, 'shim' if taken else 'to Windows')
    if kind == 3:
        h, code, n_in, n_out, taken = r.u32(), r.u32(), r.u32(), r.u32(), r.u32()
        return '%s %08X %08X %s, in %d out %d%s: %s' % (head, h, code, ioctl_name(code), n_in, n_out,
                                                         '' if taken else ' (to Windows)', hexs(r.sized()))
    if kind == 4:
        h, code, ok, err, ret = r.u32(), r.u32(), r.u32(), r.u32(), r.u32()
        i, o = r.sized(), r.sized()
        return '%s %08X %08X %s, error %d, returned %d; in %s; out %s' % (
            head, h, code, 'ok' if ok else 'FAILED', err, ret, hexs(i, 24), hexs(o[:ret] if ret else o, 24))
    if kind == 5:
        hk, tt, cls = r.u32(), r.u32(), r.u32()
        t = r.sized()
        extent = r.u32()
        peek = r.sized()
        s = '%s TT %02X (%s) %s, extent %d' % (head, tt, CLASSES.get(cls, cls), lt_transfer(t), extent)
        if cls == 0:
            s += '\n%20s at BufferPtr (may never have been set): %s' % ('', hexs(peek) if peek else
                                                                      'nothing (NULL or not readable)')
        return s
    if kind == 6:
        tt, result = r.u32(), r.u32()
        t = r.sized()
        extent = r.u32()
        n = r.u32()
        before, after = r.raw(n), r.raw(n)
        s = '%s TT %02X -> %u  %s' % (head, tt, result, lt_transfer(t))
        if n:
            s += '\n%20s buffer before: %s\n%20s buffer after:  %s' % ('', hexs(before), '', hexs(after))
        if n < extent:
            s += '\n%20s (extent %d bytes, %d recorded: cut at 64 KB or not readable)' % ('', extent, n)
        return s
    return '%s %s' % (head, hexs(r.rest()))


SENT = {}      # SequenceNumber -> 'config' or 'data', from the requests


def usb2lt48_request(d):
    out, at = [], 0
    while at < len(d):
        op = d[at]
        if op < 0x10 or 0x20 <= op < 0x30:
            out.append('%02X %02X' % (op, d[at + 1] if at + 1 < len(d) else 0)); at += 2
        elif op < 0x20:
            out.append('read %02X' % op); at += 1
        elif op < 0x40:
            if at + 4 > len(d):
                break
            SENT[d[at + 1]] = 'config'
            out.append('%s%s seq %02X = %04X' % (CONFIG[op & 7], ' a' if op & 8 else '', d[at + 1],
                                                  d[at + 2] | d[at + 3] << 8)); at += 4
        else:
            if at + 4 > len(d):
                break
            ln, strobes = d[at + 2], d[at + 3]
            SENT[d[at + 1]] = 'data'
            out.append('data %02X (cc%d nn%d%s %s) seq %02X strobes %d out %s' % (
                op, op >> 6, (op >> 4) & 3, ' a' if op & 8 else '', SCHEDULES[op & 7], d[at + 1], strobes,
                hexs(d[at + 4:at + 3 + ln], 16)))
            at += 3 + ln
    return '; '.join(out)


def usb2lt48_reply(d):
    out, at = [], 0
    while at + 2 <= len(d):
        rc, seq = d[at], d[at + 1]
        if SENT.get(seq) == 'data' and at + 4 <= len(d):
            ln = d[at + 2]
            out.append('%s seq %02X strobes %d in %s' % (RCS.get(rc, '%02X' % rc), seq, d[at + 3],
                                                       hexs(d[at + 4:at + 3 + ln], 16)))
            at += 3 + ln
        else:
            out.append('%s seq %02X' % (RCS.get(rc, '%02X' % rc), seq))
            at += 2
    return '; '.join(out)


def usb_record(b):
    hl = struct.unpack_from('<H', b)[0]
    info, ep = b[16], b[21]
    data = b[hl:]
    if ep & 0x80:
        return 'USB IN  EP%X %3d: %s' % (ep & 0x7F, len(data), usb2lt48_reply(data))
    return 'USB OUT EP%X %3d: %s' % (ep & 0x7F, len(data), usb2lt48_request(data))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    flags = [a for a in sys.argv[1:] if a.startswith('--')]
    if len(args) != 1:
        print(__doc__)
        return 2
    show_usb = '--usb' in flags or '--all' in flags
    show_notes = '--notes' in flags or '--all' in flags
    data = open(args[0], 'rb').read()
    linktypes, t0 = [], None
    for btype, body, e in blocks(data):
        if btype == 0x0A0D0D0A:
            linktypes = []
            o = options(body, 16, e)
            print('==== section: %s; %s' % (b''.join(o.get(4, [b'?'])).decode('utf-8', 'replace'),
                                           b''.join(o.get(3, [b'?'])).decode('utf-8', 'replace')))
        elif btype == 1:
            linktypes.append(struct.unpack_from(e + 'H', body)[0])
        elif btype == 6:
            iface, th, tl, caplen = struct.unpack_from(e + 'IIII', body)
            us = th << 32 | tl
            if t0 is None:
                t0 = us
                print('     (time 0 = %s.%06d)' % (time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(us // 10**6)),
                                                   us % 10**6))
            pkt = body[20:20 + caplen]
            lt = linktypes[iface] if iface < len(linktypes) else None
            line = driver_record(pkt, show_notes) if lt == 147 else usb_record(pkt) if (lt == 249 and show_usb) else None
            if line:
                print('%12.6f %s' % ((us - t0) / 1e6, line))
    return 0


if __name__ == '__main__':
    sys.exit(main())
