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
 * Build (32- or 64-bit, either works):
 *   MSVC : cl /W4 /O2 usb2lpt_probe.c          (setupapi.lib via #pragma)
 *   MinGW: gcc -O2 -Wall -o usb2lpt_probe.exe usb2lpt_probe.c -lsetupapi
 * For XP the executable must be built with an XP-capable toolset (MSVC
 * v141_xp, or MinGW with msvcrt): current MSVC toolsets produce programs
 * that need Windows 7 or later.
 *
 * Usage:
 *   usb2lpt_probe [--list] [--index K] [--accept-hwid ID] [-n N] [--no-timing] [--out OP VAL]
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
 * Hardware IDs are compared as whole strings (ignoring case), the way
 * Windows matches them against an INF file. They are never taken apart.
 * Accepted: the IDs in accepted_hwids[] below, plus any listed in the
 * environment variable USB2LT48_ACCEPT_HWID (separated by ';') or given
 * with --accept-hwid, in case a future Windows builds the IDs differently.
 *     -n N          iterations per timing test, default 300
 *     --no-timing   skip the timing tests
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

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <initguid.h>      /* instantiate our GUID */
#include <setupapi.h>
#ifndef MAX_DEVICE_ID_LEN
#define MAX_DEVICE_ID_LEN 200   /* cfgmgr32.h */
#endif
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#pragma comment(lib, "setupapi.lib")
#endif

/* ---- from Usb2lpt.h ------------------------------------------------------ */
/* Device interface class registered by USB2LPT.SYS (IoRegisterDeviceInterface).
   It is the standard GUID_DEVINTERFACE_PARALLEL, so real parallel ports show
   up in the same list; they are filtered out by driver service name below. */
DEFINE_GUID(GUID_USB2LPT_INTERFACE,
            0x97F76EF0L, 0xF883, 0x11D0, 0xAF, 0x1F, 0x00, 0x00, 0xF8, 0x00, 0x84, 0x5C);
#define USB2LPT_SERVICE   L"usb2lpt"              /* AddService name in usb2lpt.inf */
#define VLPT_CTL(f, m) CTL_CODE(FILE_DEVICE_UNKNOWN, 0x0800 + (f), (m), FILE_ANY_ACCESS)
#define IOCTL_VLPT_UserCfg      VLPT_CTL(2,    METHOD_BUFFERED)
#define IOCTL_VLPT_OutIn        VLPT_CTL(4,    METHOD_BUFFERED)   /* in = bulk OUT, out = bulk IN */
#define IOCTL_VLPT_GetLastError VLPT_CTL(23,   METHOD_BUFFERED)
#define IOCTL_VLPT_XramRead     VLPT_CTL(0xA3, METHOD_OUT_DIRECT) /* in = WORD addr, out = data */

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

static void report_error(HANDLE h, const char *what)
{
    DWORD err = GetLastError(), usbd = 0, n = 0;
    fprintf(stderr, "  %s failed: Win32 error %lu", what, (unsigned long)err);
    if (DeviceIoControl(h, IOCTL_VLPT_GetLastError, NULL, 0, &usbd, sizeof usbd, &n, NULL) && n == sizeof usbd)
        fprintf(stderr, ", last USBD status %08lXh", (unsigned long)usbd);
    fputc('\n', stderr);
}

static BOOL out_in(HANDLE h, const BYTE *out, DWORD olen, BYTE *in, DWORD ilen, DWORD *got)
{
    DWORD n = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_VLPT_OutIn, (LPVOID)out, olen, in, ilen, &n, NULL);
    if (got) *got = n;
    return ok;
}

static BOOL xram_read(HANDLE h, WORD addr, BYTE *buf, DWORD len, DWORD *got)
{
    DWORD n = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_VLPT_XramRead, &addr, sizeof addr, buf, len, &n, NULL);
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
        report_error(h, "IOCTL_VLPT_UserCfg");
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
/* Returns 1 if this is the USB2LPT2.A51 FX2 firmware the extension is built
   for (date 2011-09-22), whether or not the hooks are already patched. */
static int check_xram(HANDLE h)
{
    BYTE m[64];
    DWORD got = 0;
    int i;

    printf("[2] XRAM 0000h-003Fh via vendor request A3h\n");
    if (!xram_read(h, 0x0000, m, sizeof m, &got) || got != sizeof m) {
        report_error(h, "IOCTL_VLPT_XramRead");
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
        return fx2_ok;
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
        report_error(h, "IOCTL_VLPT_OutIn");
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
            if (s.fails++ == 0) report_error(h, "OutIn during timing");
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

#define IOCTL_VLPT_AbortPipe VLPT_CTL(15, METHOD_BUFFERED)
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

static void overlapped_tests(const WCHAR *path, int abort_test, int n)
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
    h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED, NULL);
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
        report_error(h, "A: DeviceIoControl (OVERLAPPED)");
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
                    report_error(h, "B: DeviceIoControl");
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
                report_error(h, "E: posting IN-only read");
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
                    report_error(h, "E: OUT-only write");
                    bad++;
                    break;
                }
                if (!GetOverlappedResult(h, &wr.ov, &n2, TRUE)) {
                    report_error(h, "E: OUT-only write completion");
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
                    report_error(h, "E: re-posting read");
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
                report_error(h, "E: IOCTL_VLPT_AbortPipe");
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
        if (!ovl_start(h, &req[0])) { report_error(h, "D: DeviceIoControl"); goto done; }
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
                report_error(h, "IOCTL_VLPT_AbortPipe");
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

/* ---- 0. discovery via SetupAPI ------------------------------------------- */
#define HWIDS_CHARS 1024

typedef struct {
    WCHAR path[512];                 /* device interface path, for CreateFileW */
    WCHAR instance[MAX_DEVICE_ID_LEN];   /* shown only; instance IDs are opaque */
    WCHAR name[128];                 /* friendly name, e.g. "USB2LPT (LPT1)" */
    WCHAR hwids[HWIDS_CHARS];        /* hardware ID list (multi-string) */
    int supported;                   /* 1 = accepted hardware ID; firmware checked after opening */
    const char *what;                /* human-readable verdict */
} Adapter;

/* Hardware IDs of the FX2 (CY7C68013A) USB2LPT: interface 0 of the device,
   with the revision numbers of the FX2 firmware builds. */
static const WCHAR *const accepted_hwids[] = {
    L"USB\\VID_16C0&PID_06B3&REV_4620&MI_00",
    L"USB\\VID_16C0&PID_06B3&REV_4621&MI_00",
};

/* The IDs usb2lpt.inf installs the driver for. Seeing one of these without an
   accepted ID above means a USB2LPT built on a different chip. */
static const struct { const WCHAR *id; const char *what; } known_hwids[] = {
    { L"USB\\VID_16C0&PID_06B3&MI_00", "USB2LPT on a different chip (low-speed AVR version, or an unknown revision): NOT supported" },
    { L"USB\\VID_16C0&PID_06B4&MI_00", "USB2LPT on a different chip (not the FX2 / CY7C68013A version): NOT supported" },
    { L"USB\\VID_16C0&PID_06B5",       "USB2LPT on a different chip (not the FX2 / CY7C68013A version): NOT supported" },
    { L"USB\\VID_16C0&PID_06B6&MI_00", "USB2LPT on a different chip (not the FX2 / CY7C68013A version): NOT supported" },
};

/* Extra accepted IDs from --accept-hwid and USB2LT48_ACCEPT_HWID. */
#define MAX_EXTRA_HWIDS 16
static WCHAR g_extra_store[2048];
static const WCHAR *g_extra_hwids[MAX_EXTRA_HWIDS];
static int g_extra_count;

static void add_extra_hwid(const WCHAR *id, size_t len)
{
    static size_t used;
    while (len > 0 && (*id == L' ' || *id == L'\t')) { id++; len--; }
    while (len > 0 && (id[len - 1] == L' ' || id[len - 1] == L'\t')) len--;
    if (len == 0 || g_extra_count == MAX_EXTRA_HWIDS || used + len + 1 > 2048) return;
    memcpy(g_extra_store + used, id, len * sizeof(WCHAR));
    g_extra_store[used + len] = 0;
    g_extra_hwids[g_extra_count++] = g_extra_store + used;
    used += len + 1;
}

static void load_extra_hwids_from_env(void)
{
    WCHAR buf[1024];
    DWORD n = GetEnvironmentVariableW(L"USB2LT48_ACCEPT_HWID", buf, 1024);
    const WCHAR *p = buf, *semi;
    if (n == 0 || n >= 1024) return;
    while ((semi = wcschr(p, L';')) != NULL) {
        add_extra_hwid(p, (size_t)(semi - p));
        p = semi + 1;
    }
    add_extra_hwid(p, wcslen(p));
}

/* Is this whole ID in the device's hardware ID list? */
static int has_hwid(const WCHAR *list, const WCHAR *id)
{
    for (; *list; list += wcslen(list) + 1)
        if (_wcsicmp(list, id) == 0) return 1;
    return 0;
}

/* USB2LPT.SYS serves several adapters built on different chips (see
   usb2lpt.inf). Only the FX2 (CY7C68013A) version can run our extension. */
static void classify(Adapter *x)
{
    size_t k;
    int e;
    x->supported = 0;
    for (k = 0; k < sizeof accepted_hwids / sizeof accepted_hwids[0]; k++)
        if (has_hwid(x->hwids, accepted_hwids[k])) {
            x->supported = 1;
            x->what = "FX2 USB2LPT (firmware is checked after opening)";
            return;
        }
    for (e = 0; e < g_extra_count; e++)
        if (has_hwid(x->hwids, g_extra_hwids[e])) {
            x->supported = 1;
            x->what = "accepted by user setting (firmware is checked after opening)";
            return;
        }
    for (k = 0; k < sizeof known_hwids / sizeof known_hwids[0]; k++)
        if (has_hwid(x->hwids, known_hwids[k].id)) {
            x->what = known_hwids[k].what;
            return;
        }
    x->what = "unknown hardware ID: not a supported USB2LPT";
}

/* Reads a string (or multi-string) device registry property; "" if absent. */
static void dev_prop(HDEVINFO hdi, SP_DEVINFO_DATA *dev, DWORD prop, WCHAR *buf, DWORD bytes)
{
    memset(buf, 0, bytes);
    if (!SetupDiGetDeviceRegistryPropertyW(hdi, dev, prop, NULL, (PBYTE)buf, bytes - 2 * sizeof(WCHAR), NULL))
        buf[0] = 0;
}

/* Fills up to max adapters, returns how many USB2LPT.SYS devices were found,
   or -1 if SetupAPI failed. Uses only calls available since Windows 2000/XP
   (the DEVPKEY property calls of the Configuration Manager need Vista). */
static int find_adapters(Adapter *a, int max)
{
    HDEVINFO hdi;
    SP_DEVICE_INTERFACE_DATA ifd;
    DWORD i;
    int found = 0;

    hdi = SetupDiGetClassDevsW(&GUID_USB2LPT_INTERFACE, NULL, NULL,
                               DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hdi == INVALID_HANDLE_VALUE) return -1;

    ifd.cbSize = sizeof ifd;
    for (i = 0; SetupDiEnumDeviceInterfaces(hdi, NULL, &GUID_USB2LPT_INTERFACE, i, &ifd); i++) {
        union { SP_DEVICE_INTERFACE_DETAIL_DATA_W d; BYTE raw[sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) + 1024]; } det;
        SP_DEVINFO_DATA dev;
        WCHAR svc[64];

        det.d.cbSize = sizeof det.d;            /* size of the fixed part, not of the buffer */
        dev.cbSize = sizeof dev;
        if (!SetupDiGetDeviceInterfaceDetailW(hdi, &ifd, &det.d, sizeof det, NULL, &dev))
            continue;
        dev_prop(hdi, &dev, SPDRP_SERVICE, svc, sizeof svc);
        if (_wcsicmp(svc, USB2LPT_SERVICE) != 0)
            continue;                  /* a real parallel port or another driver: leave it alone */

        if (found < max) {
            Adapter *x = &a[found];
            wcsncpy(x->path, det.d.DevicePath, 511);  x->path[511] = 0;
            if (!SetupDiGetDeviceInstanceIdW(hdi, &dev, x->instance, MAX_DEVICE_ID_LEN, NULL))
                x->instance[0] = 0;
            dev_prop(hdi, &dev, SPDRP_FRIENDLYNAME, x->name, sizeof x->name);
            dev_prop(hdi, &dev, SPDRP_HARDWAREID, x->hwids, sizeof x->hwids);
            classify(x);
        }
        found++;
    }
    SetupDiDestroyDeviceInfoList(hdi);
    return found;
}

static void print_adapter(int k, const Adapter *x)
{
    const WCHAR *id;
    printf("  [%d] %ls\n      instance: %ls\n", k,
           x->name[0] ? x->name : L"(no friendly name)", x->instance);
    for (id = x->hwids; *id; id += wcslen(id) + 1)
        printf("      hardware ID: %ls\n", id);
    printf("      -> %s\n", x->what);
}

/* ---- main ---------------------------------------------------------------- */
int main(int argc, char **argv)
{
    Adapter ad[8];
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
            WCHAR w[256];
            int len = MultiByteToWideChar(CP_ACP, 0, argv[++i], -1, w, 256);
            if (len > 1) add_extra_hwid(w, (size_t)(len - 1));
        } else {
            fprintf(stderr, "usage: %s [--list] [--index K] [--accept-hwid ID] [-n N] [--no-timing] [--overlapped | --overlapped-abort] [--out OP VAL]\n", argv[0]);
            return 2;
        }
    }
    if (have_out && (out_op > 0x0E || out_val > 0xFF)) {
        fprintf(stderr, "--out: OP must be 00..0E hex (0F = feature register, burns EEPROM; refused)\n");
        return 2;
    }

    load_extra_hwids_from_env();
    QueryPerformanceFrequency(&g_freq);
    printf("USB2LPT probe\n\n[0] Adapters served by USB2LPT.SYS\n");
    found = find_adapters(ad, 8);
    if (found < 0) {
        fprintf(stderr, "  SetupAPI query failed\n");
        return 1;
    }
    if (found == 0) {
        fprintf(stderr, "  none found (is the adapter plugged in and the USB2LPT driver installed?)\n");
        return 1;
    }
    if (found > 8) found = 8;
    for (i = 0; i < found; i++) print_adapter(i, &ad[i]);
    printf("\n");
    if (list_only) return 0;
    if (index < 0) {                       /* default: first supported adapter */
        for (i = 0; i < found && !ad[i].supported; i++)
            ;
        if (i == found) {
            fprintf(stderr,
                "No supported adapter found.\n"
                "USB2LT48 needs the USB2LPT built on the Cypress FX2 (CY7C68013A), e.g. USB2LPT 1.7\n"
                "(VID 16C0, PID 06B3). The adapter(s) listed above were not recognised as that\n"
                "version. If yours is, but Windows reports a hardware ID not listed here, add it\n"
                "with --accept-hwid or the USB2LT48_ACCEPT_HWID environment variable.\n");
            return 1;
        }
        index = i;
    }
    if (index >= found) {
        fprintf(stderr, "--index %d: only %d adapter(s) found\n", index, found);
        return 2;
    }
    if (!ad[index].supported) {
        fprintf(stderr, "Adapter [%d] is not supported: %s\n", index, ad[index].what);
        return 1;
    }

    printf("Opening adapter [%d]\n\n", index);
    h = CreateFileW(ad[index].path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "CreateFile failed: Win32 error %lu\n", (unsigned long)GetLastError());
        return 1;
    }

    if (!check_driver(h)) { CloseHandle(h); return 1; }
    if (!check_xram(h)) {
        fprintf(stderr,
            "This adapter does not run the USB2LPT2 FX2 firmware of 2011-09-22 that USB2LT48\n"
            "is built for (an older EZ-USB version, a clone with different firmware, or a\n"
            "newer release). The USB2LT48 firmware extension cannot be used with it.\n");
        CloseHandle(h);
        return 1;
    }

    if (have_out) {
        BYTE cmd[2];
        cmd[0] = (BYTE)out_op;
        cmd[1] = (BYTE)out_val;
        printf("[*] OUT opcode %02Xh, value %02Xh\n\n", cmd[0], cmd[1]);
        if (!out_in(h, cmd, 2, NULL, 0, NULL)) report_error(h, "OutIn (--out)");
    }

    if (!read_registers(h)) { CloseHandle(h); return 1; }
    if (do_timing) timing(h, n);

    CloseHandle(h);
    if (do_ovl) overlapped_tests(ad[index].path, ovl_abort, n);
    return 0;
}
