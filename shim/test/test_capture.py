"""The capture in both LtTransfer_t layouts, LT48 and LabTool-48XP (no hardware).

  python shim\\test\\test_capture.py [BUILD_DIR]

Runs BUILD_DIR\\test_capture.exe (default build) in pass-through, with
\\\\.\\NUL standing in for the driver, and checks every field and the buffer
bytes as tools\\u48_capture_dump.py and u48_capture_compare.py read them.
"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import u48_capture_compare as compare  # noqa: E402

SHIM = '\\\\.\\WINDRVR'     # the shim answers itself, recording only

failures = 0


def check(ok, what):
    global failures
    if not ok:
        failures += 1
        print('FAIL', what)


def run(build, plugin, device='\\\\.\\NUL', layout=None, ecr=None, status=None):
    """(exit code, transfers, log text)"""
    with tempfile.TemporaryDirectory() as d:
        cap, log = os.path.join(d, 'c.pcapng'), os.path.join(d, 'l.txt')
        env = {k: v for k, v in os.environ.items() if not k.startswith('USB2LT48_')}
        env.update(USB2LT48_CAPTURE=cap, USB2LT48_LOG=log)
        if device != SHIM:
            env['USB2LT48_PASSTHROUGH'] = device
        if layout:
            env['USB2LT48_LAYOUT'] = layout
        if ecr:
            env['USB2LT48_ECR'] = ecr
        if status:
            env['USB2LT48_STATUS'] = status
        exe = os.path.join(build, 'test_capture.exe')
        p = subprocess.run([exe, plugin, device], env=env, timeout=120)
        return p.returncode, compare.sections(cap)[-1][1], open(log, encoding='utf-8', errors='replace').read()


def check_fields(name, transfers, extents):
    check([t['tt'] for t in transfers] == [0x2C, 0x34, 0x46, 0x47, 0x48], name + ': transfers')
    for t in transfers:
        what = '%s TT %02X' % (name, t['tt'])
        for side in ('lt_in', 'lt_out'):
            lt = t[side] or {}
            got = [lt.get(k) for k in ('pad', 'op', 'p1', 'vs', 'rs', 'cf', 'cba', 'cbi')]
            check(got == [0xD0, 0x3B, 0x11, 4, 3, 0x12345678, 0x5A, 0xC3], '%s %s: %s' % (what, side, got))
        n = extents[t['tt']]
        check(t['extent'] == n, '%s: extent %d, not %d' % (what, t['extent'], n))
        check(t['before'] == bytes(0xA0 + i for i in range(n)), what + ': buffer')


def main():
    build = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'build'))
    # 47h resumes as 41h: ResumeData 0 leaves 3 bytes of that vector, then 3
    # vectors of 4, all one byte further on
    xp = {0x2C: 3, 0x34: 12, 0x46: 12, 0x47: 1 + 3 + 12, 0x48: 0}
    lt48 = {0x2C: 3, 0x34: 12, 0x46: 0, 0x47: 0, 0x48: 0}
    for plugin in ('LTKPB1', 'LTKPE1'):
        code, transfers, log = run(build, plugin)
        check(code == 0, plugin + ': exit code %d' % code)
        check_fields(plugin, transfers, xp)
        check('KP_OPEN %s (real driver)' % plugin in log, plugin + ': name in the log')
        check(all(t['cls'] == 1 for t in transfers), plugin + ': class of the new TTs')
    code, transfers, log = run(build, 'LTKPE1', SHIM)
    check(code == 0, 'LTKPE1 without a driver: exit code %d' % code)
    check_fields('LTKPE1 without a driver', [t for t in transfers if t['tt'] != 0x2F], xp)
    check('record only' in log and 'adapter ' not in log.split('record only')[1].split('\n', 1)[1],
          'LTKPE1 without a driver: the adapter left alone')
    code, transfers, log = run(build, 'LTKPE1', SHIM, ecr='15')
    check(code == 0 and 'the ECR: 15' in log, 'USB2LT48_ECR=15: exit code %d' % code)
    code, transfers, log = run(build, 'LTKPE1', SHIM, status='A0')
    check(code == 0 and 'status register reads A0' in log, 'USB2LT48_STATUS=A0: exit code %d' % code)
    code, transfers, log = run(build, 'LTKP1')
    check(code == 0, 'LTKP1: exit code %d' % code)
    check_fields('LTKP1', transfers, lt48)
    check([t['cls'] for t in transfers] == [1, 1, 0, 0, 0], 'LTKP1: classes')
    # the setting wins over the plug-in's name: read in the wrong layout on purpose
    code, transfers, log = run(build, 'LTKPB1', layout='LT48')
    check((transfers[0]['lt_in'] or {}).get('vs') == 0, 'USB2LT48_LAYOUT=LT48')
    print('FAILED: %d' % failures if failures else 'ALL PASS')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
