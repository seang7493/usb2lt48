/*
 * usb2lpt_probe.c - USB2LT48 step 1: probe the stock USB2LPT stack
 *
 * Talks to USB2LPT.SYS (haftmann#software) through its user-mode IOCTLs and
 * checks what the rest of the USB2LT48 design depends on:
 *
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
 * Build (32- or 64-bit, either works):
 *   MSVC : cl /W4 /O2 usb2lpt_probe.c
 *   MinGW: gcc -O2 -Wall -o usb2lpt_probe.exe usb2lpt_probe.c
 *
 * Usage:
 *   usb2lpt_probe [LPTn] [-n N] [--no-timing] [--out OP VAL]
 *     LPTn          device to open, default LPT1
 *     -n N          iterations per timing test, default 300
 *     --no-timing   skip the timing tests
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- from Usb2lpt.h ------------------------------------------------------ */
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
static void check_xram(HANDLE h)
{
    BYTE m[64];
    DWORD got = 0;
    int i;

    printf("[2] XRAM 0000h-003Fh via vendor request A3h\n");
    if (!xram_read(h, 0x0000, m, sizeof m, &got) || got != sizeof m) {
        report_error(h, "IOCTL_VLPT_XramRead");
        printf("    -> Runtime code upload would NOT be possible this way.\n\n");
        return;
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
        if (s2f && s31 && isr && s36)
            printf("    -> Firmware matches USB2LPT2.A51; the extension hooks are free.\n");
    }
    printf("\n");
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

/* ---- main ---------------------------------------------------------------- */
int main(int argc, char **argv)
{
    char dev[32] = "\\\\.\\LPT1";
    int n = 300, do_timing = 1, have_out = 0, i;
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
        } else if (!_strnicmp(argv[i], "LPT", 3)) {
            _snprintf(dev, sizeof dev - 1, "\\\\.\\%s", argv[i]);
            dev[sizeof dev - 1] = 0;
        } else {
            fprintf(stderr, "usage: %s [LPTn] [-n N] [--no-timing] [--out OP VAL]\n", argv[0]);
            return 2;
        }
    }
    if (have_out && (out_op > 0x0E || out_val > 0xFF)) {
        fprintf(stderr, "--out: OP must be 00..0E hex (0F = feature register, burns EEPROM; refused)\n");
        return 2;
    }

    QueryPerformanceFrequency(&g_freq);
    printf("USB2LPT probe - opening %s\n\n", dev);
    h = CreateFileA(dev, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "CreateFile(%s) failed: Win32 error %lu\n", dev, (unsigned long)GetLastError());
        return 1;
    }

    if (!check_driver(h)) { CloseHandle(h); return 1; }
    check_xram(h);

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
    return 0;
}
