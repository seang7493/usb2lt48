"""Compare the transfers of two USB2LT48 captures, e.g. the real driver against the shim.

  python tools\\u48_capture_compare.py A.pcapng B.pcapng [--section-a N] [--section-b N]
                                       [--ignore FIELD,...] [--max N]

A capture from a PC with the original driver and a parallel port
(usb2lt48_run --passthrough --capture A.pcapng) and one through the shim
(usb2lt48_run --capture B.pcapng), each running the same steps in the
application. The transfers (TT_BEGIN / TT_END pairs) of one section of
each (default: the last; sections are numbered from 1, one per run of a
program) are lined up by what the application asked for: the TT, its
LtTransfer_t fields and the buffer bytes going in (difflib). For each pair
lined up, what came back is compared: dwResult, the fields after the call,
how far BufferPtr moved, and the buffer bytes after. Pointer values
(BufferPtr, VersionInfoPtr) are never compared, only the movement.

Fields for --ignore: result, ret, rs, cf, cba, moved, buffer (e.g.
--ignore cba: CheckBitsActual, which a shim with extension 0.25 or older
left unchanged after a timeout). Transfers only one side made are listed as such:
timing (a timeout on one side only) changes what the application does next.
Exit code 0 if no differences, 1 otherwise.
"""
import difflib
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from u48_capture_dump import blocks, Reader  # noqa: E402

FIELDS = ('cfg', 'verptr', 'ret', 'pad', 'op', 'p1', 'p2', 'p3', 'unused', 'bufptr', 'vs', 'rs', 'cf', 'cba', 'cbi')


def lt_fields(b):
    if len(b) < 52:
        return None
    v = struct.unpack_from('<IIIIIIIIIIHHIBB', b)
    d = dict(zip(FIELDS, v))
    for k in ('pad', 'op', 'p1', 'p2', 'p3'):
        d[k] &= 0xFF
    return d


def sections(path):
    """[(header text, [transfer, ...])]; a transfer is a dict"""
    out = []
    linktypes = []
    pending = {}
    for btype, body, e in blocks(open(path, 'rb').read()):
        if btype == 0x0A0D0D0A:
            at, text = 16, ''
            while at + 4 <= len(body):
                code, n = struct.unpack_from(e + 'HH', body, at)
                if code == 0:
                    break
                if code == 4:
                    text = body[at + 4:at + 4 + n].decode('utf-8', 'replace')
                at += 4 + ((n + 3) & ~3)
            out.append((text, []))
            linktypes, pending = [], {}
        elif btype == 1:
            linktypes.append(struct.unpack_from(e + 'H', body)[0])
        elif btype == 6 and out:
            iface, _, _, caplen = struct.unpack_from(e + 'IIII', body)
            pkt = body[20:20 + caplen]
            if iface >= len(linktypes) or linktypes[iface] != 147 or len(pkt) < 12:
                continue
            kind = pkt[0]
            r = Reader(pkt)
            r.at = 4
            call = r.u32()
            r.u32()
            if kind == 5:
                r.u32()
                tt, cls = r.u32(), r.u32()
                lt = lt_fields(r.sized())
                r.u32()
                pending[call] = dict(tt=tt, cls=cls, lt_in=lt)
            elif kind == 6 and call in pending:
                t = pending.pop(call)
                r.u32()
                t['result'] = r.u32()
                t['lt_out'] = lt_fields(r.sized())
                t['extent'] = r.u32()
                n = r.u32()
                t['before'], t['after'] = r.raw(n), r.raw(n)
                out[-1][1].append(t)
    return out


def request_key(t):
    lt = t['lt_in'] or {}
    fields = tuple(lt.get(k) for k in FIELDS if k not in ('verptr', 'bufptr', 'unused'))
    return (t['tt'], fields, bytes(t['before']))


def result_of(t):
    a, b = t['lt_in'] or {}, t['lt_out'] or {}
    return {
        'result': t['result'],
        'ret': b.get('ret'), 'rs': b.get('rs'), 'cf': b.get('cf'), 'cba': b.get('cba'),
        'moved': (b.get('bufptr', 0) - a.get('bufptr', 0)) & 0xFFFFFFFF,
        'buffer': bytes(t['after']),
    }


def show(v):
    if isinstance(v, bytes):
        s = ' '.join('%02X' % x for x in v[:24])
        return s + (' ... (%d bytes)' % len(v) if len(v) > 24 else '') if v else '(none)'
    if isinstance(v, int) and v > 9:
        return '%d (%Xh)' % (v, v)
    return str(v)


def describe(t):
    lt = t['lt_in'] or {}
    return 'TT %02X op %02X p %02X %02X %02X pad %02X rs %d vs %d' % (
        t['tt'], lt.get('op', 0), lt.get('p1', 0), lt.get('p2', 0), lt.get('p3', 0), lt.get('pad', 0),
        lt.get('rs', 0), lt.get('vs', 0))


def main():
    args, opts = [], {}
    argv = sys.argv[1:]
    i = 0
    while i < len(argv):
        if argv[i] in ('--section-a', '--section-b', '--ignore', '--max') and i + 1 < len(argv):
            opts[argv[i]] = argv[i + 1]
            i += 2
        elif argv[i].startswith('--'):
            print(__doc__)
            return 2
        else:
            args.append(argv[i])
            i += 1
    if len(args) != 2:
        print(__doc__)
        return 2
    ignore = set(x for x in opts.get('--ignore', '').split(',') if x)
    limit = int(opts.get('--max', '20'))
    picked = []
    for path, key in zip(args, ('--section-a', '--section-b')):
        secs = sections(path)
        if not secs:
            print('%s: no sections' % path)
            return 2
        k = int(opts.get(key, len(secs)))
        if not 1 <= k <= len(secs):
            print('%s: %d sections, no section %d' % (path, len(secs), k))
            return 2
        head, trs = secs[k - 1]
        print('%s, section %d of %d: %s; %d transfers' % (path, k, len(secs), head, len(trs)))
        picked.append(trs)
    a, b = picked
    sm = difflib.SequenceMatcher(None, [request_key(t) for t in a], [request_key(t) for t in b], autojunk=False)
    same = differ = only = 0
    shown = 0
    for op, i1, i2, j1, j2 in sm.get_opcodes():
        if op == 'equal':
            for x, y in zip(range(i1, i2), range(j1, j2)):
                ra, rb = result_of(a[x]), result_of(b[y])
                diffs = [k for k in ra if k not in ignore and ra[k] != rb[k]]
                if not diffs:
                    same += 1
                    continue
                differ += 1
                if shown < limit:
                    shown += 1
                    print('\nDIFFERENT  A #%d / B #%d: %s' % (x + 1, y + 1, describe(a[x])))
                    for k in diffs:
                        va, vb = ra[k], rb[k]
                        if isinstance(va, bytes) and isinstance(vb, bytes):
                            at = next((i for i in range(min(len(va), len(vb))) if va[i] != vb[i]),
                                      min(len(va), len(vb)))
                            lo = max(0, at - 8)
                            print('  %-7s first difference at byte %d (A %d bytes, B %d bytes); from byte %d:'
                                  % (k, at, len(va), len(vb), lo))
                            va, vb = va[lo:], vb[lo:]
                            k = ''
                        print('  %-7s A %s\n  %-7s B %s' % (k, show(va), '', show(vb)))
        else:
            only += (i2 - i1) + (j2 - j1)
            if shown < limit:
                shown += 1
                print('\nONLY ON ONE SIDE (%s): A #%d..%d, B #%d..%d' % (op, i1 + 1, i2, j1 + 1, j2))
                for x in range(i1, min(i2, i1 + 3)):
                    print('  A: ' + describe(a[x]))
                for y in range(j1, min(j2, j1 + 3)):
                    print('  B: ' + describe(b[y]))
    if shown >= limit:
        print('\n(more not shown: --max N)')
    print('\n%d transfers lined up and the same, %d lined up but different, %d only on one side%s'
          % (same, differ, only, ' (ignoring %s)' % ', '.join(sorted(ignore)) if ignore else ''))
    return 0 if differ == 0 and only == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
