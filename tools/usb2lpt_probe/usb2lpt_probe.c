/*
 * usb2lpt_probe.c - USB2LT48 step 1: probe the stock USB2LPT stack
 *
 * Talks to USB2LPT.SYS (haftmann#software) through its user-mode IOCTLs and
 * checks what the rest of the USB2LT48 design depends on:
 *
 *   0. Find the adapter with SetupAPI: enumerate parallel port device
 *      interfaces and keep only those whose device node is served by the
 *      "usb2lpt" driver. No other port is ever opened, so no
 *      IOCTL is ever sent to a real parallel port or another driver.
 *   1. The device is really USB2LPT.SYS            (IOCTL_VLPT_UserCfg, read only)
 *   2. XRAM can be read over EP0                   (IOCTL_VLPT_XramRead, vendor req A3h)
 *      -> firmware date, main entry, user hook stubs at 002Fh/0031h/0036h
 *   3. Current port registers                      (IOCTL_VLPT_OutIn, microcode 10h-1Fh)
 *   4. Timing: USB round trip, per-command cost on the FX2, real length of
 *      the 20h wait opcode (source says both n*4 us and n+1 us)
 *
 * READ-ONLY BY DEFAULT. Nothing is written to the port pins unless --out is
 * given. The only OUT-type command used for timing is the 20h wait opcode,
 * which touches no pins. Opcode 0Fh (feature register, port+407h) is refused
 * because the firmware burns it into the boot EEPROM on every change.
 *
 * Runs on Windows XP and later. Only XP-era APIs are linked; CancelIoEx
 * (Vista+) is looked up at run time and skipped if absent.
 *
 * Build (32- or 64-bit, either works), from the repository root:
 *   MSVC : cl /W4 /O2 /I tools\common tools\usb2lpt_probe\usb2lpt_probe.c
 *          tools\common\usb2lpt_dev.c          (setupapi.lib via #pragma)
 *   MinGW: gcc -O2 -Wall -I tools/common -o usb2lpt_probe.exe
 *          tools/usb2lpt_probe/usb2lpt_probe.c tools/common/usb2lpt_dev.c -lsetupapi
 * For XP the executable must be built with an XP-capable toolset (MSVC
 * v141_xp, or MinGW with msvcrt): current MSVC toolsets produce programs
 * that need Windows 7 or later.
 *
 * Usage:
 *   usb2lpt_probe [--list] [--index K] [--accept-hwid ID] [--force-firmware] [-n N]
 *                 [--no-timing] [--overlapped | --overlapped-abort] [--out OP VAL]
 *     --list        list the USB2LPT adapters found, then exit
 *     --index K     use the K-th adapter listed (default: first supported one)
 *     --accept-hwid ID
 *                   also accept this hardware ID (may be repeated); see below
 *
 * Only the FX2 (CY7C68013A) USB2LPT is supported. Adapters are filtered in
 * three steps, each with its own error message: driver service "usb2lpt",
 * hardware ID, then the firmware fingerprint in XRAM (excludes the older
 * EZ-USB AN2131 firmware, which shares the hardware ID).
 *
 * Discovery, the hardware ID check and the firmware fingerprint are the
 * ones all USB2LT48 tools use (tools/common/usb2lpt_dev.c): hardware IDs
 * are compared as whole strings (ignoring case), never taken apart; extra
 * ones are accepted from USB2LT48_ACCEPT_HWID (separated by ';') or
 * --accept-hwid. --force-firmware (or USB2LT48_FORCE_FIRMWARE=1) goes on
 * with an unrecognised firmware, at your own risk.
 *     -n N          iterations per timing test, default 300
 *     --no-timing   skip the timing tests
 *     --force-firmware
 *                   go on even if the firmware fingerprint does not match
 *     --overlapped  test OVERLAPPED I/O: asynchronous completion, several
 *                   requests in flight (reply pairing), throughput by depth,
 *                   and decoupled OUT-only writes with a pool of IN-only reads
 *     --overlapped-abort
 *                   as --overlapped, plus a request whose reply never comes,
 *                   recovered with IOCTL_VLPT_AbortPipe. If that recovery
 *                   fails, the program may hang on exit until the adapter
 *                   is unplugged.
 *     --out OP VAL  send one OUT microcode command first (OP 00h-0Eh, hex),
 *                   e.g. "--out 00 55" writes 55h to the data port
 *
 * Rules this tool follows, taken from USB2LPT2.A51 and Usb2lpt.c:
 *   - One OutIn call stays within one bulk packet (<= 64 bytes, safe on
 *     full speed as well as high speed). The firmware processes and answers
 *     each EP2 packet separately; a short EP6 packet ends the driver's IN
 *     read, so a multi-packet call that makes several replies loses all but
 *     the first one, and they turn up in the next call instead.
 *   - The IN length asked for always equals the number of IN commands sent.
 *     If ilen > 0 but the packet makes no reply, the IN read never completes.
 */

#include "usb2lpt_dev.h"   /* discovery, IOCTL codes, XRAM, error report: shared */
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- from Usb2lpt.h ------------------------------------------------------ */
typedef struct {
    USHORT LptBase;
    USHORT TimeOut;
    UCHAR  flags;
    UCHAR  Mode;
} TUserCfg;                       /* 6 bytes, natural alignment matches driver */

/* ---- microcode opcodes, from the "upv" table in USB2LPT2.A51 ------------- */
enum {
    OP_OUT_DATA = 0x00, OP_OUT_STATUS = 0x01, OP_OUT_CTRL = 0x02,
    OP_OUT_FEATURE = 0x0F,                       /* +407h: burns EEPROM! */
    OP_IN_DATA  = 0x10, OP_IN_STATUS  = 0x11, OP_IN_CTRL  = 0x12,
    OP_IN_ECR   = 0x1A,                          /* +402h */
    OP_IN_DIR0  = 0x1C, OP_IN_DIR1    = 0x1D, OP_IN_DIR2  = 0x1E,
    OP_IN_FEATURE = 0x1F,                        /* +407h */
    OP_WAIT     = 0x20                           /* arg n: busy-wait */
};

#define MAX_PKT 64   /* stay within one full-speed packet */

static LARGE_INTEGER g_freq;

static double now_us(void)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e6 / (double)g_freq.QuadPart;
}

/* One synchronous OutIn with the exact IN length: the call this tool probes
   (the other tools use usb2lpt_transact: OUT-only writes, posted reads). The
   handle is opened without FILE_FLAG_OVERLAPPED for it. */
static BOOL out_in(HANDLE h, const BYTE *out, DWORD olen, BYTE *in, DWORD ilen, DWORD *got)
{
    DWORD n = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_VLPT_OutIn, (LPVOID)out, olen, in, ilen, &n, NULL);
    if (got) *got = n;
    return ok;
}

/* ---- 1. driver identity -------------------------------------------------- */
static int check_driver(HANDLE h)
{
    TUserCfg uc;
    DWORD n = 0;
    memset(&uc, 0, sizeof uc);
    /* Input length 0: a non-empty input would reconfigure the port traps. */
    if (!DeviceIoControl(h, IOCTL_VLPT_UserCfg, NULL, 0, &uc, sizeof uc, &n, NULL) || n != sizeof uc) {
        usb2lpt_report_error(h, "IOCTL_VLPT_UserCfg");
        fprintf(stderr, "  -> This does not look like USB2LPT.SYS (a real parport, or a different driver?)\n");
        return 0;
    }
    printf("[1] Driver: USB2LPT.SYS answers\n");
    printf("    LptBase=%03Xh  WriteCache timeout=%u ms  flags=%02Xh  mode=%u\n",
           uc.LptBase, uc.TimeOut, uc.flags, uc.Mode);
    printf("    flags:%s%s%s%s%s\n",
           (uc.flags & 0x01) ? " DebugregTrap" : "",
           (uc.flags & 0x02) ? " PortFuncHook" : "",
           (uc.flags & 0x04) ? " WriteCache" : "",
           (uc.flags & 0x08) ? " ReadCache0" : "",
           (uc.flags & 0x10) ? " ReadCache2" : "");
    printf("    (Traps and caches only affect trapped IN/OUT instructions, not this tool.)\n\n");
    return 1;
}

/* ---- 2. XRAM: firmware fingerprint and user hooks ------------------------ */
/* Shows the vector area and the hooks. Returns 0 if XRAM cannot be read;
   whether the firmware is the one supported is usb2lpt_check_firmware's
   verdict (main). */
static int check_xram(HANDLE h)
{
    BYTE m[64];
    int i;

    printf("[2] XRAM 0000h-003Fh via vendor request A3h\n");
    if (!usb2lpt_xram_read(h, 0x0000, m, sizeof m)) {
        usb2lpt_report_error(h, "IOCTL_VLPT_XramRead");
        printf("    -> Runtime code upload would NOT be possible this way.\n\n");
        return 0;
    }
    for (i = 0; i < 64; i++)
        printf("%s%02X", (i % 16) ? " " : (i ? "\n    " : "    "), m[i]);
    printf("\n");

    if (m[0] == 0x02)
        printf("    0000h: LJMP %02X%02Xh (main)\n", m[1], m[2]);
    else
        printf("    0000h: %02Xh - expected LJMP (02h)\n", m[0]);

    {
        unsigned d = m[6] | (m[7] << 8);   /* dwi (Y-1980)*512 + M*32 + D */
        printf("    0006h: firmware date %04u-%02u-%02u\n", 1980 + (d >> 9), (d >> 5) & 15, d & 31);
    }

    /* Stubs as assembled: RETC = SETB C (D3) / RET (22); RESUME ISR at 0033h
       = CLR EICON.4 (C2 DC) / RETI (32); usr36 = RET (22). */
    {
        int s2f = (m[0x2F] == 0xD3 && m[0x30] == 0x22);
        int s31 = (m[0x31] == 0xD3 && m[0x32] == 0x22);
        int isr = (m[0x33] == 0xC2 && m[0x34] == 0xDC && m[0x35] == 0x32);
        int s36 = (m[0x36] == 0x22);
        printf("    002Fh usr2f (opcodes >=21h): %02X %02X  %s\n", m[0x2F], m[0x30],
               s2f ? "stock RETC stub" : (m[0x2F] & 0x1F) == 0x01 ? "patched (AJMP)" : "UNEXPECTED");
        printf("    0031h usr31 (EP0 requests):  %02X %02X  %s\n", m[0x31], m[0x32],
               s31 ? "stock RETC stub" : "patched/unexpected");
        printf("    0033h RESUME ISR:            %02X %02X %02X  %s\n", m[0x33], m[0x34], m[0x35],
               isr ? "matches source" : "DIFFERENT from source");
        printf("    0036h usr36 (main loop):     %02X  %s\n", m[0x36],
               s36 ? "stock RET stub" : "patched/unexpected");
        int date_ok = (m[6] == 0x36 && m[7] == 0x3F);   /* 2011-09-22 */
        int fx2_ok = (m[0] == 0x02 && date_ok && isr);
        if (fx2_ok && s2f && s31 && s36)
            printf("    -> Firmware matches USB2LPT2.A51; the extension hooks are free.\n");
        else if (fx2_ok)
            printf("    -> Firmware is USB2LPT2.A51, but hooks are already patched (extension loaded?).\n");
        printf("\n");
        return 1;
    }
}

/* ---- 3. registers -------------------------------------------------------- */
static int read_registers(HANDLE h)
{
    static const BYTE cmd[] = { OP_IN_DATA, OP_IN_STATUS, OP_IN_CTRL, OP_IN_ECR,
                                OP_IN_DIR0, OP_IN_DIR1, OP_IN_DIR2, OP_IN_FEATURE };
    BYTE r[sizeof cmd];
    DWORD got = 0;
    static const char *ecr_mode[8] = { "SPP", "PS/2 (bidir)", "SPP-FIFO", "ECP",
                                       "EPP", "reserved", "test", "config" };

    printf("[3] Port registers (one OutIn, %u commands)\n", (unsigned)sizeof cmd);
    if (!out_in(h, cmd, sizeof cmd, r, sizeof r, &got) || got != sizeof r) {
        usb2lpt_report_error(h, "IOCTL_VLPT_OutIn");
        fprintf(stderr, "    got %lu of %u reply bytes\n", (unsigned long)got, (unsigned)sizeof r);
        return 0;
    }
    printf("    +0   data      %02Xh\n", r[0]);
    printf("    +1   status    %02Xh  BUSY%c ACK%c PE%c SEL%c ERR%c (raw bits 7..3)\n", r[1],
           (r[1] & 0x80) ? '1' : '0', (r[1] & 0x40) ? '1' : '0', (r[1] & 0x20) ? '1' : '0',
           (r[1] & 0x10) ? '1' : '0', (r[1] & 0x08) ? '1' : '0');
    printf("    +2   control   %02Xh  STB%c AF%c INI%c SEL%c IRQ%c DIR%c (raw bits 0..5)\n", r[2],
           (r[2] & 0x01) ? '1' : '0', (r[2] & 0x02) ? '1' : '0', (r[2] & 0x04) ? '1' : '0',
           (r[2] & 0x08) ? '1' : '0', (r[2] & 0x10) ? '1' : '0', (r[2] & 0x20) ? '1' : '0');
    printf("    +402 ECR       %02Xh  mode %s\n", r[3], ecr_mode[r[3] >> 5]);
    printf("    +404 dir data  %02Xh  (1 = output)\n", r[4]);
    printf("    +405 dir stat  %02Xh\n", r[5]);
    printf("    +406 dir ctrl  %02Xh\n", r[6]);
    printf("    +407 feature   %02Xh %s%s%s%s%s%s\n", r[7],
           (r[7] & 0x01) ? " OCData" : "", (r[7] & 0x02) ? " TPControl" : "",
           (r[7] & 0x04) ? " OCControl" : "", (r[7] & 0x20) ? " DarkBlue" : "",
           (r[7] & 0x40) ? " DirectIo" : "", (r[7] & 0x80) ? " PullUpsOff" : "");
    if (r[7] & 0x40)
        printf("    DirectIo is ON: no inversions, raw pin levels above.\n");
    else
        printf("    DirectIo is OFF: BUSY/STB/AF/SEL read inverted as on a PC parport.\n");
    printf("\n");
    return 1;
}

/* ---- 4. timing ----------------------------------------------------------- */
typedef struct { double min, med, p99, max; int ok, fails; } Stats;

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static Stats measure(HANDLE h, const BYTE *out, DWORD olen, DWORD ilen, int n)
{
    Stats s;
    double *t = (double *)malloc(sizeof(double) * (size_t)n);
    BYTE in[MAX_PKT];
    int i;

    memset(&s, 0, sizeof s);
    if (!t) return s;
    for (i = 0; i < n; i++) {
        DWORD got = 0;
        double t0 = now_us();
        BOOL ok = out_in(h, out, olen, ilen ? in : NULL, ilen, &got);
        double t1 = now_us();
        if (!ok || got != ilen) {
            if (s.fails++ == 0) usb2lpt_report_error(h, "OutIn during timing");
            if (s.fails > 5) break;   /* probably out of sync - stop */
            continue;
        }
        t[s.ok++] = t1 - t0;
    }
    if (s.ok) {
        qsort(t, (size_t)s.ok, sizeof(double), cmp_double);
        s.min = t[0];
        s.med = t[s.ok / 2];
        s.p99 = t[(int)((s.ok - 1) * 0.99)];
        s.max = t[s.ok - 1];
    }
    free(t);
    return s;
}

static void print_stats(const char *name, Stats s)
{
    printf("    %-34s min %7.1f  med %7.1f  p99 %7.1f  max %7.1f us", name, s.min, s.med, s.p99, s.max);
    if (s.fails) printf("  (%d FAILED)", s.fails);
    printf("\n");
}

static void timing(HANDLE h, int n)
{
    BYTE one_in[1]  = { OP_IN_STATUS };
    BYTE many_in[60];
    BYTE out_only[60];
    BYTE waits[9]   = { OP_WAIT, 250, OP_WAIT, 250, OP_WAIT, 250, OP_WAIT, 250, OP_IN_STATUS };
    Stats a, b, c, d;
    int i;

    for (i = 0; i < 60; i++) many_in[i] = OP_IN_STATUS;
    for (i = 0; i < 60; i += 2) { out_only[i] = OP_WAIT; out_only[i + 1] = 0; }

    printf("[4] Timing, %d iterations each (thread priority raised)\n", n);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    a = measure(h, one_in, sizeof one_in, 1, n);
    print_stats("1 IN (round trip)", a);
    b = measure(h, many_in, sizeof many_in, sizeof many_in, n);
    print_stats("60 IN in one packet", b);
    c = measure(h, out_only, sizeof out_only, 0, n);
    print_stats("30 x wait(0), OUT only, no reply", c);
    d = measure(h, waits, sizeof waits, 1, n);
    print_stats("4 x wait(250) + 1 IN", d);

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);

    if (a.ok && b.ok)
        printf("    -> FX2 cost per IN-status command: ~%.2f us  (59 extra commands)\n",
               (b.med - a.med) / 59.0);
    if (a.ok && d.ok) {
        double per = (d.med - a.med) / 1000.0;   /* 4 x 250 counts */
        printf("    -> wait opcode: ~%.2f us per count  (source: 1 us in routine, 4 us in table)\n", per);
    }
    if (a.ok)
        printf("    -> Every decision that needs a reply from the LT48 costs ~%.0f us (median)\n"
               "       unless the loop runs on the FX2 as an extension opcode.\n", a.med);
    printf("\n");
}

/* ---- 5. OVERLAPPED I/O tests (--overlapped, --overlapped-abort) ---------- */
/* What the driver source (Usb2lpt.c) leads us to expect:
 *  - IOCTL_VLPT_OutIn calls IoMarkIrpPending() and returns STATUS_PENDING,
 *    completing the IRP from the URB completion routine. So OVERLAPPED calls
 *    should return ERROR_IO_PENDING and complete later.
 *  - The mutex is only held while the URBs are submitted, so several calls
 *    can be in flight at once. OUT and IN URBs queue per endpoint, so replies
 *    should pair with requests in order, as long as every request that asks
 *    for a reply gets exactly one reply packet.
 *  - There is no cancel routine: CancelIoEx() should have no effect. The only
 *    way to finish a request whose reply never comes is IOCTL_VLPT_AbortPipe
 *    on the IN pipe (index 1). The driver does NOT range-check the pipe index,
 *    so only 0 or 1 may ever be passed. It also wrongly checks the OUTPUT
 *    buffer length (>= 4) for this IOCTL, so a dummy output buffer is needed.
 *  - Until the stuck request is aborted, the next reply that arrives goes to
 *    it (the oldest pending IN), so all later replies are one request late. */

#define OVL_DEPTH 8

typedef struct {
    OVERLAPPED ov;
    BYTE out[MAX_PKT];
    BYTE in[MAX_PKT];
    DWORD olen, ilen;
} OvlReq;

/* Starts one OutIn. Returns 1 if pending or already complete, 0 on error. */
static int ovl_start(HANDLE h, OvlReq *r)
{
    DWORD n = 0;
    ResetEvent(r->ov.hEvent);
    r->ov.Internal = r->ov.InternalHigh = 0;
    r->ov.Offset = r->ov.OffsetHigh = 0;
    if (DeviceIoControl(h, IOCTL_VLPT_OutIn, r->out, r->olen, r->ilen ? r->in : NULL, r->ilen,
                        &n, &r->ov))
        return 1;                              /* completed synchronously */
    return GetLastError() == ERROR_IO_PENDING;
}

/* Waits for completion. Returns bytes received, or -1 on error. */
static long ovl_finish(HANDLE h, OvlReq *r)
{
    DWORD n = 0;
    if (!GetOverlappedResult(h, &r->ov, &n, TRUE)) return -1;
    return (long)n;
}

static void overlapped_tests(const Usb2lptAdapter *adapter, int abort_test, int n)
{
    /* stable, read-only registers: control, ECR, three direction regs, feature */
    static const BYTE regs[6] = { OP_IN_CTRL, OP_IN_ECR, OP_IN_DIR0, OP_IN_DIR1, OP_IN_DIR2, OP_IN_FEATURE };
    BYTE snap[6];
    OvlReq req[OVL_DEPTH];
    HANDLE h;
    int k, j, round, depth;
    long got;
    DWORD dummy;

    printf("[5] OVERLAPPED I/O\n");
    h = usb2lpt_open(adapter);                 /* FILE_FLAG_OVERLAPPED */
    if (h == INVALID_HANDLE_VALUE) {
        printf("    CreateFile with FILE_FLAG_OVERLAPPED failed: Win32 error %lu\n\n",
               (unsigned long)GetLastError());
        return;
    }
    memset(req, 0, sizeof req);
    for (k = 0; k < OVL_DEPTH; k++) {
        req[k].ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!req[k].ov.hEvent) { printf("    CreateEvent failed\n\n"); goto done; }
    }

    /* A: one request, is it really asynchronous? Also takes the snapshot. */
    memcpy(req[0].out, regs, 6);
    req[0].olen = req[0].ilen = 6;
    if (!ovl_start(h, &req[0])) {
        usb2lpt_report_error(h, "A: DeviceIoControl (OVERLAPPED)");
        goto done;
    }
    printf("    A  single request: %s\n",
           HasOverlappedIoCompleted(&req[0].ov) ? "completed at once" : "returned ERROR_IO_PENDING (asynchronous)");
    got = ovl_finish(h, &req[0]);
    if (got != 6) {
        printf("       FAILED: GetOverlappedResult gave %ld bytes, expected 6\n\n", got);
        goto done;
    }
    memcpy(snap, req[0].in, 6);
    printf("       completed, 6 bytes: %02X %02X %02X %02X %02X %02X  OK\n",
           snap[0], snap[1], snap[2], snap[3], snap[4], snap[5]);

    /* B: OVL_DEPTH requests in flight at once. Request k reads k+1 registers
       starting at a different register, so a reply paired with the wrong
       request shows up as a wrong length or wrong contents. */
    {
        int bad = 0, rounds = n / OVL_DEPTH;
        if (rounds < 10) rounds = 10;
        for (round = 0; round < rounds && bad < 5; round++) {
            for (k = 0; k < OVL_DEPTH; k++) {
                req[k].olen = req[k].ilen = (DWORD)(k + 1);
                for (j = 0; j <= k; j++) req[k].out[j] = regs[(k + j) % 6];
                if (!ovl_start(h, &req[k])) {
                    usb2lpt_report_error(h, "B: DeviceIoControl");
                    bad++;
                    req[k].ilen = 0xFFFF;       /* mark: not started */
                }
            }
            for (k = 0; k < OVL_DEPTH; k++) {
                if (req[k].ilen == 0xFFFF) continue;
                got = ovl_finish(h, &req[k]);
                if (got != (long)(k + 1)) {
                    if (bad++ < 5) printf("       round %d request %d: %ld bytes, expected %d\n", round, k, got, k + 1);
                    continue;
                }
                for (j = 0; j <= k; j++)
                    if (req[k].in[j] != snap[(k + j) % 6]) {
                        if (bad++ < 5) printf("       round %d request %d byte %d: %02X, expected %02X\n",
                                              round, k, j, req[k].in[j], snap[(k + j) % 6]);
                        break;
                    }
            }
        }
        printf("    B  %d requests in flight, %d rounds: %s\n", OVL_DEPTH, round,
               bad ? "MISMATCHES - replies do not pair reliably" : "all replies paired correctly");
    }

    /* C: throughput by number of requests in flight, for a small packet
       (1 status read) and a large one (60 status reads, ~360 us of FX2 work) */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    {
        static const int sizes[2] = { 1, 60 };
        int si;
        for (si = 0; si < 2; si++) {
            int cmds = sizes[si];
            printf("    C%d throughput, %d packets of %d status read%s each:\n",
                   si + 1, n, cmds, cmds > 1 ? "s" : "");
            for (depth = 1; depth <= OVL_DEPTH; depth *= 2) {
                int issued = 0, done_n = 0, errors = 0;
                double t0, t1;
                for (k = 0; k < depth; k++) {
                    memset(req[k].out, OP_IN_STATUS, (size_t)cmds);
                    req[k].olen = req[k].ilen = (DWORD)cmds;
                }
                t0 = now_us();
                for (k = 0; k < depth && issued < n; k++, issued++)
                    if (!ovl_start(h, &req[k])) errors++;
                while (done_n < issued) {
                    k = done_n % depth;         /* complete in submission order */
                    if (ovl_finish(h, &req[k]) != (long)cmds) errors++;
                    done_n++;
                    if (issued < n) { if (!ovl_start(h, &req[k])) errors++; issued++; }
                }
                t1 = now_us();
                printf("       depth %d: %7.1f us per packet, %5.2f us per command%s\n", depth,
                       (t1 - t0) / n, (t1 - t0) / n / cmds, errors ? "  (ERRORS)" : "");
                if (errors) break;
            }
        }
    }
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);

    /* E: requests and replies decoupled. Writes are OUT-only calls; replies are
       collected by a pool of IN-only reads, each one max-size (512-byte) buffer
       posted in advance. With USBD_SHORT_TRANSFER_OK (always set by the driver
       on this path) a read must complete on the first short packet, or when a
       full 512-byte packet fills it, without waiting for more data. */
    {
        static const int sizes[] = { 1, 60, 7, 512, 33, 2, 64, 511, 3, 256 };
        enum { NSIZES = sizeof sizes / sizeof sizes[0], POOL = 4, ROUNDS = 20 };
        typedef struct { OVERLAPPED ov; BYTE buf[512]; } Big;
        Big rd[POOL], wr;
        BYTE feat = snap[5];                    /* feature register, read in test A */
        int posted = 0, next_rd = 0, w, bad = 0, hung = 0, total = 0;
        DWORD pipe = 1, unused = 0;

        memset(rd, 0, sizeof rd);
        memset(&wr, 0, sizeof wr);
        wr.ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        for (k = 0; k < POOL; k++) rd[k].ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

        printf("    E  decoupled: OUT-only writes, pool of %d IN-only 512-byte reads\n", POOL);
        /* post the read pool */
        for (k = 0; k < POOL; k++) {
            ResetEvent(rd[k].ov.hEvent);
            if (!DeviceIoControl(h, IOCTL_VLPT_OutIn, NULL, 0, rd[k].buf, 512, &dummy, &rd[k].ov)
                && GetLastError() != ERROR_IO_PENDING) {
                usb2lpt_report_error(h, "E: posting IN-only read");
                bad++;
                break;
            }
            posted++;
        }
        for (round = 0; round < ROUNDS && !bad && !hung; round++) {
            for (w = 0; w < NSIZES && !bad && !hung; w++) {
                int sz = sizes[w];
                DWORD n2 = 0;
                Big *r = &rd[next_rd];

                /* OUT-only write: sz feature-register reads -> sz reply bytes */
                memset(wr.buf, OP_IN_FEATURE, (size_t)sz);
                ResetEvent(wr.ov.hEvent);
                if (!DeviceIoControl(h, IOCTL_VLPT_OutIn, wr.buf, (DWORD)sz, NULL, 0, &dummy, &wr.ov)
                    && GetLastError() != ERROR_IO_PENDING) {
                    usb2lpt_report_error(h, "E: OUT-only write");
                    bad++;
                    break;
                }
                if (!GetOverlappedResult(h, &wr.ov, &n2, TRUE)) {
                    usb2lpt_report_error(h, "E: OUT-only write completion");
                    bad++;
                    break;
                }
                /* the oldest posted read must now complete with exactly sz bytes */
                if (WaitForSingleObject(r->ov.hEvent, 2000) != WAIT_OBJECT_0) {
                    printf("       round %d, reply of %d bytes: read did NOT complete within 2 s\n", round, sz);
                    hung = 1;
                    break;
                }
                if (!GetOverlappedResult(h, &r->ov, &n2, FALSE)) {
                    printf("       round %d, reply of %d bytes: read failed, Win32 error %lu\n",
                           round, sz, (unsigned long)GetLastError());
                    bad++;
                    break;
                }
                if ((int)n2 != sz) {
                    printf("       round %d: read returned %lu bytes, expected %d\n", round, (unsigned long)n2, sz);
                    bad++;
                } else {
                    for (j = 0; j < sz; j++)
                        if (r->buf[j] != feat) {
                            printf("       round %d, %d-byte reply: byte %d is %02X, expected %02X\n",
                                   round, sz, j, r->buf[j], feat);
                            bad++;
                            break;
                        }
                }
                total++;
                /* re-post this read at the back of the queue */
                ResetEvent(r->ov.hEvent);
                memset(&r->ov.Internal, 0, sizeof r->ov.Internal);
                if (!DeviceIoControl(h, IOCTL_VLPT_OutIn, NULL, 0, r->buf, 512, &dummy, &r->ov)
                    && GetLastError() != ERROR_IO_PENDING) {
                    usb2lpt_report_error(h, "E: re-posting read");
                    posted--;
                    bad++;
                }
                next_rd = (next_rd + 1) % POOL;
            }
        }
        if (!bad && !hung)
            printf("       %d replies of 1..512 bytes, each completed alone with the exact length: OK\n", total);
        else
            printf("       after %d good replies: %s\n", total, hung ? "a read waited for more data" : "errors");

        /* shutdown path: the reads still posted are collected with AbortPipe(IN) */
        if (posted > 0) {
            int finished = 0;
            if (!DeviceIoControl(h, IOCTL_VLPT_AbortPipe, &pipe, sizeof pipe, &unused, sizeof unused, &dummy, NULL)
                && GetLastError() != ERROR_IO_PENDING)
                usb2lpt_report_error(h, "E: IOCTL_VLPT_AbortPipe");
            for (k = 0; k < POOL; k++)
                if (WaitForSingleObject(rd[k].ov.hEvent, 2000) == WAIT_OBJECT_0) finished++;
            printf("       shutdown: AbortPipe(IN) finished %d of %d posted reads%s\n", finished, POOL,
                   finished == POOL ? "" : " - closing may hang until the adapter is unplugged");
        }
        CloseHandle(wr.ov.hEvent);
        for (k = 0; k < POOL; k++) CloseHandle(rd[k].ov.hEvent);
    }

    /* D (opt-in): a request whose reply never comes, and recovery from it */
    if (abort_test) {
        DWORD pipe = 1;                         /* IN pipe. Never pass anything but 0 or 1! */
        DWORD unused = 0;                       /* driver bug: needs an output buffer >= 4 bytes */
        BYTE wait0[2] = { OP_WAIT, 0 };
        memcpy(req[0].out, wait0, 2);
        req[0].olen = 2;
        req[0].ilen = 1;                        /* asks for a reply that will never be sent */
        printf("    D  request without reply (as the stock firmware does for opcodes >= 21h)\n");
        if (!ovl_start(h, &req[0])) { usb2lpt_report_error(h, "D: DeviceIoControl"); goto done; }
        Sleep(200);
        printf("       after 200 ms: %s\n", HasOverlappedIoCompleted(&req[0].ov) ? "completed (unexpected)" : "still pending (expected)");
        if (!HasOverlappedIoCompleted(&req[0].ov)) {
            /* CancelIoEx is Vista+: look it up so the program still loads on XP */
            typedef BOOL (WINAPI *CancelIoEx_t)(HANDLE, LPOVERLAPPED);
            CancelIoEx_t pCancelIoEx = (CancelIoEx_t)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CancelIoEx");
            if (pCancelIoEx) {
                pCancelIoEx(h, &req[0].ov);
                Sleep(200);
                printf("       CancelIoEx: %s\n", HasOverlappedIoCompleted(&req[0].ov)
                       ? "request cancelled" : "no effect (driver has no cancel routine)");
            } else
                printf("       CancelIoEx: not available (Windows XP), skipped\n");
        }
        if (!HasOverlappedIoCompleted(&req[0].ov)) {
            /* Usb2lpt.c checks OutputBufferLength >= 4 although it reads the pipe
               number from the input buffer (and Usb2lpt.h says the output buffer is
               unused). So the pipe number goes in, and a 4-byte dummy output buffer
               must be supplied as well, or the call fails with error 87. */
            if (!DeviceIoControl(h, IOCTL_VLPT_AbortPipe, &pipe, sizeof pipe, &unused, sizeof unused, &dummy, NULL)
                && GetLastError() != ERROR_IO_PENDING)
                usb2lpt_report_error(h, "IOCTL_VLPT_AbortPipe");
            if (WaitForSingleObject(req[0].ov.hEvent, 2000) == WAIT_OBJECT_0) {
                got = ovl_finish(h, &req[0]);
                printf("       AbortPipe(IN): request finished, %s (Win32 error %lu)\n",
                       got < 0 ? "with an error as expected" : "with data (unexpected)",
                       (unsigned long)(got < 0 ? GetLastError() : 0));
            } else {
                printf("       AbortPipe(IN): request STILL pending. Closing the handle may hang\n"
                       "       until the adapter is unplugged.\n");
            }
        }
        /* is the pipe still usable? */
        req[1].out[0] = OP_IN_FEATURE;
        req[1].olen = req[1].ilen = 1;
        if (ovl_start(h, &req[1]) && WaitForSingleObject(req[1].ov.hEvent, 2000) == WAIT_OBJECT_0
            && ovl_finish(h, &req[1]) == 1)
            printf("       afterwards: normal request works (feature = %02Xh)\n", req[1].in[0]);
        else
            printf("       afterwards: normal request FAILED or timed out\n");
    }
    printf("\n");

done:
    for (k = 0; k < OVL_DEPTH; k++)
        if (req[k].ov.hEvent) CloseHandle(req[k].ov.hEvent);
    CloseHandle(h);
}

/* ---- main ---------------------------------------------------------------- */
int main(int argc, char **argv)
{
    Usb2lptAdapter ad[8];
    int found, index = -1, list_only = 0;
    int n = 300, do_timing = 1, have_out = 0, do_ovl = 0, ovl_abort = 0, i;
    unsigned out_op = 0, out_val = 0;
    HANDLE h;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n") && i + 1 < argc) {
            n = atoi(argv[++i]);
            if (n < 10) n = 10;
        } else if (!strcmp(argv[i], "--no-timing")) {
            do_timing = 0;
        } else if (!strcmp(argv[i], "--out") && i + 2 < argc) {
            out_op  = (unsigned)strtoul(argv[++i], NULL, 16);
            out_val = (unsigned)strtoul(argv[++i], NULL, 16);
            have_out = 1;
        } else if (!strcmp(argv[i], "--overlapped")) {
            do_ovl = 1;
        } else if (!strcmp(argv[i], "--overlapped-abort")) {
            do_ovl = ovl_abort = 1;
        } else if (!strcmp(argv[i], "--list")) {
            list_only = 1;
        } else if (!strcmp(argv[i], "--index") && i + 1 < argc) {
            index = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--accept-hwid") && i + 1 < argc) {
            usb2lpt_accept_hwid(argv[++i]);
        } else if (!strcmp(argv[i], "--force-firmware")) {
            usb2lpt_force_firmware();
        } else {
            fprintf(stderr, "usage: %s [--list] [--index K] [--accept-hwid ID] [--force-firmware] [-n N] [--no-timing] [--overlapped | --overlapped-abort] [--out OP VAL]\n", argv[0]);
            return 2;
        }
    }
    if (have_out && (out_op > 0x0E || out_val > 0xFF)) {
        fprintf(stderr, "--out: OP must be 00..0E hex (0F = feature register, burns EEPROM; refused)\n");
        return 2;
    }

    usb2lpt_accept_hwids_from_environment();
    QueryPerformanceFrequency(&g_freq);
    printf("USB2LPT probe\n\n[0] ");
    found = usb2lpt_find_adapters(ad, 8);
    if (list_only) {
        if (found <= 0) return usb2lpt_choose_adapter(ad, found, -1) < 0;   /* says why */
        printf("Adapters served by USB2LPT.SYS:\n");
        for (i = 0; i < found && i < 8; i++) usb2lpt_print_adapter(i, &ad[i]);
        printf("\n");
        return 0;
    }
    index = usb2lpt_choose_adapter(ad, found, index);
    if (index < 0) return 1;

    printf("Opening adapter [%d]\n\n", index);
    /* Synchronous, unlike usb2lpt_open: out_in and the timing tests use
       plain DeviceIoControl calls (the OVERLAPPED tests open their own). */
    h = CreateFileW(ad[index].path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "CreateFile failed: Win32 error %lu\n", (unsigned long)GetLastError());
        return 1;
    }

    if (!check_driver(h)) { CloseHandle(h); return 1; }
    if (!check_xram(h) || !usb2lpt_check_firmware(h)) { CloseHandle(h); return 1; }

    if (have_out) {
        BYTE cmd[2];
        cmd[0] = (BYTE)out_op;
        cmd[1] = (BYTE)out_val;
        printf("[*] OUT opcode %02Xh, value %02Xh\n\n", cmd[0], cmd[1]);
        if (!out_in(h, cmd, 2, NULL, 0, NULL)) usb2lpt_report_error(h, "OutIn (--out)");
    }

    if (!read_registers(h)) { CloseHandle(h); return 1; }
    if (do_timing) timing(h, n);

    CloseHandle(h);
    if (do_ovl) overlapped_tests(&ad[index], ovl_abort, n);
    return 0;
}
