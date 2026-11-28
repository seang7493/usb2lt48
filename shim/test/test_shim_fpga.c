/*
 * test_shim_fpga.c - FPGA loopback stress test: the real LT48 through the
 * shim DLL in normal-DLL mode, with nCommand high, so every byte goes
 * through the CPLD's FPGA path and the FPGA's Busy timing instead of the
 * command interpreter (parallel interface spec, sections 6 and 10).
 *
 * NOTE: the model below is the spec's guess and does NOT match the LT48
 * (measured 2026-11-28, usb2lpt-findings.md, "The FPGA path and socket pin
 * 0"): states 0, 2 and 3 hold the pin low, only state 1 releases it to the
 * pull-up, and a change to low takes effect at the next FPGA strobe. Only
 * --steps is useful until the probe and the rounds follow that.
 *
 * The default logic-map (spec section 6): a byte written is
 * (pin << 2) | (DISABLE << 1) | LEVEL, and the byte returned has bit 0 = 0
 * when the written level matches the level seen on the socket pin. Bits
 * 1..7 of the reply are undefined and not checked.
 *
 * SAFETY: except with --bits, every byte sent to the FPGA has DISABLE set and a
 * pin number 0..47, so no socket pin is ever driven. Keep the ZIF socket
 * empty. With the driver off, a pin sits at its bias rail (10K to the
 * pull-up/down DAC rail), so the reply's bit 0 is LEVEL xor bias: a one-bit
 * echo of the written bit 0. A flipped bit 1 (driver on) reads as a match.
 * The pin number (bits 2..7) is only checked where pins differ in bias.
 *
 *   probe    first: turn every driver off, then per pin send LEVEL 0, 0, 1,
 *            1 and read each reply, twice. Finds each pin's bias and that
 *            the reply belongs to the byte of the same strobe; stops if not
 *   t34      TT 34, vectors of 1..4 bytes, bit 0 tested after every byte
 *            (the extension's ArrayTest loop on every strobe). In every
 *            other round one planted byte with LEVEL = bias, which must be
 *            reported exactly there
 *   t2D      TT 2D, vectors of 1..8 bytes, CheckBitsIgnore FEh: bit 0 of
 *            the reply after each vector's last byte. Planted failures too
 *   t2E      TT 2C sends one byte, then TT 2E strobes it 1..256 more times
 *            and reads each reply (the read loop)
 *   t35      TT 35, the same overlapped (reply read before each strobe)
 *   t2C      TT 2C, 1..256 random bytes (the wait loop), then one checked
 *            byte with TT 2D
 *   echo23   Echo Single Byte (4C) with TT 23: nCommand back low between
 *            FPGA rounds, and the command interpreter still in step
 *
 * --bits first checks that bits 1 and 0 mean what the spec guesses; unlike
 * everything else here it drives socket pins (see bits_check).
 *
 * --steps sends one FPGA byte per line of stdin (hex) and prints each reply,
 * for a script that watches a socket pin on a scope; a line "C op [p1]"
 * sends a one- or two-byte command instead (C 00 is a NOP, C 0F 8 sets the
 * pull-up DAC), "E v" an Echo Single Byte of v, and "W n" n FPGA bytes
 * 01 00 01 00 ... for pin 0 with TT 2C (no reads, so BackMux stays put and
 * BackData 1 shows reply bit 0 flipping every strobe). It sends
 * exactly what it is given: bytes without DISABLE drive pins. It leaves the
 * LEDs alone (their register also holds the pull-up DAC).
 *
 * Usage: test_shim_fpga [--seconds N] [--seed S] [--probe-only | --bits | --steps]
 * (Ctrl+C stops)
 * The LT48's LEDs are orange while it runs and green when it has finished.
 * Needs: the extension loaded, the Driver Board and a powered LT48 with
 * its default logic-map (no LABTOOL_OP_38 since its last reset), and
 * usb2lt48.dll next to this program.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WINDRVR_IOCTL(n) ((DWORD)CTL_CODE(0x8000 + 5432, 0x0901 + (n), METHOD_NEITHER, FILE_ANY_ACCESS))
#define IOCTL_1A_KP_OPEN           WINDRVR_IOCTL(0x1A)
#define IOCTL_1B_KP_CLOSE          WINDRVR_IOCTL(0x1B)
#define IOCTL_1C_KP_CALL           WINDRVR_IOCTL(0x1C)

typedef struct { DWORD dwVer; char cVer[100]; } WD_VERSION;
typedef struct { DWORD hKernelPlugIn; const char *pcDriverName; const char *pcDriverPath; void *pOpenData; } WD_KERNEL_PLUGIN;
typedef struct { DWORD PortIoBaseAddress; DWORD PortInitialTimeout; } LTPortSpec_t;
typedef struct { DWORD hKernelPlugIn; DWORD dwMessage; void *pData; DWORD dwResult; } WD_KERNEL_PLUGIN_CALL;
typedef struct {
    DWORD ConfigTimeout_BaseAddr; WD_VERSION *VersionInfoPtr; DWORD ReturnData_ResumeData;
    DWORD PaddingByte, OpcodeByte, ParamByte_1, ParamByte_2, ParamByte_3, unused_20;
    BYTE *BufferPtr; WORD TestVecSize, RequestSize; DWORD CheckFailed;
    BYTE CheckBitsActual, CheckBitsIgnore, unused_32, unused_33; DWORD unused_34;
} LtTransfer_t;

typedef HANDLE (WINAPI *CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef BOOL (WINAPI *DeviceIoControl_t)(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *CloseHandle_t)(HANDLE);

#define PADDING     0xD0            /* command padding, as the vendor's application
                                       (parallel interface spec 5.1) */
#define PINS        48              /* socket pins 0..47 */
#define DISABLE     0x02            /* FPGA byte bit 1: driver off */
#define MAX_BYTES   256
#define LED_ORANGE  0x01            /* LABTOOL_OP_40 bits */
#define LED_GREEN   0x04

static CreateFileA_t u48_CreateFileA;
static DeviceIoControl_t u48_DeviceIoControl;
static CloseHandle_t u48_CloseHandle;
static HANDLE drv;
static DWORD plugin;
static volatile LONG stop_requested;
static DWORD rng = 1;
static BYTE bias[PINS];             /* each pin's level with its driver off */

enum { R_T34, R_T2D, R_T2E, R_T35, R_T2C, R_ECHO23, ROUND_TYPES };
static const char *round_names[ROUND_TYPES] = { "t34", "t2D", "t2E", "t35", "t2C", "echo23" };
static struct {
    unsigned long rounds, failures;
    unsigned long long strobes;
    double ms;
} stats[ROUND_TYPES];
static unsigned long planted, caught, failures_described;
static LARGE_INTEGER freq;

static DWORD rnd(void)                         /* xorshift32 */
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

static BOOL WINAPI on_ctrl_c(DWORD type)
{
    (void)type;
    InterlockedExchange(&stop_requested, 1);
    return TRUE;
}

static double now_ms(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)freq.QuadPart;
}

/* The only way bytes for the FPGA are made: driver always off. */
static BYTE fpga_byte(DWORD pin, DWORD level)
{
    return (BYTE)((pin % PINS) << 2 | DISABLE | (level & 1));
}

static DWORD pin_of(BYTE b) { return b >> 2; }

/* Reply bit 0 expected for a byte: 1 when its level differs from the bias. */
static BYTE expected_bit(BYTE b) { return (BYTE)((b ^ bias[pin_of(b)]) & 1); }

/* A byte whose reply bit 0 is 1 (passes an assertion test) or 0 (fails). */
static BYTE byte_with_reply(DWORD pin, int reply)
{
    pin %= PINS;
    return fpga_byte(pin, bias[pin] ^ (reply ? 1 : 0));
}

static DWORD kp_call(DWORD tt, LtTransfer_t *t)
{
    WD_KERNEL_PLUGIN_CALL call = { 0 };
    DWORD n;
    call.hKernelPlugIn = plugin;
    call.dwMessage = tt;
    call.pData = t;
    u48_DeviceIoControl(drv, IOCTL_1C_KP_CALL, &call, sizeof call, NULL, 0, &n, NULL);
    return call.dwResult;
}

static DWORD fixed(DWORD tt, BYTE op, BYTE p1, BYTE p2, BYTE p3, BYTE *returned)
{
    LtTransfer_t t;
    DWORD r;
    memset(&t, 0, sizeof t);
    t.OpcodeByte = op; t.ParamByte_1 = p1; t.ParamByte_2 = p2; t.ParamByte_3 = p3;
    t.PaddingByte = PADDING;
    r = kp_call(tt, &t);
    if (returned) *returned = (BYTE)t.ReturnData_ResumeData;
    return r;
}

/* One FPGA byte with TT 2D (one vector of one byte, nothing tested): the
   whole reply byte, or -1 if the transfer failed. */
static int fpga_exchange(BYTE b)
{
    LtTransfer_t t;
    memset(&t, 0, sizeof t);
    t.BufferPtr = &b;
    t.RequestSize = 1;
    t.TestVecSize = 1;
    t.CheckBitsIgnore = 0xFF;
    if (kp_call(0x2D, &t) != 1 || t.CheckFailed) return -1;
    return t.CheckBitsActual;
}

static int fail(int type, const char *format, ...)
{
    va_list ap;
    stats[type].failures++;
    if (failures_described++ < 20) {
        printf("FAIL %s: ", round_names[type]);
        va_start(ap, format);
        vprintf(format, ap);
        va_end(ap);
        printf("\n");
    }
    return 0;
}

/* ---- Probe -------------------------------------------------------------- */
/* Every driver off, then per pin LEVEL 0, 0, 1, 1, twice over. If the reply
   belongs to the byte of the same strobe, the four replies' bit 0 read
   B, B, !B, !B. Fills bias[]; returns 0 if anything does not fit. */
static int probe(void)
{
    BYTE all_off[PINS], seen[2][PINS][4];
    LtTransfer_t t;
    DWORD p, pass, k, ones = 0, upper_or = 0, upper_and = 0xFF;
    int ok = 1;

    for (p = 0; p < PINS; p++) all_off[p] = fpga_byte(p, 0);
    memset(&t, 0, sizeof t);
    t.BufferPtr = all_off;
    t.RequestSize = PINS;
    t.PaddingByte = PADDING;
    if (kp_call(0x2C, &t) != 1) { printf("probe: TT 2C failed\n"); return 0; }
    Sleep(20);                                  /* let any pin that was driven settle */

    for (pass = 0; pass < 2; pass++)
        for (p = 0; p < PINS; p++)
            for (k = 0; k < 4; k++) {
                int r = fpga_exchange(fpga_byte(p, k >> 1));
                if (r < 0) { printf("probe: transfer failed at pin %lu\n", p); return 0; }
                seen[pass][p][k] = (BYTE)r;
                upper_or |= r & 0xFE;
                upper_and &= r & 0xFE;
            }

    for (p = 0; p < PINS; p++) {
        BYTE b = seen[0][p][0] & 1;
        for (pass = 0; pass < 2; pass++) {
            const BYTE *s = seen[pass][p];
            if ((s[0] & 1) != b || (s[1] & 1) != b || (s[2] & 1) != (b ^ 1) || (s[3] & 1) != (b ^ 1)) {
                printf("probe: pin %2lu pass %lu: replies %02X %02X %02X %02X to levels 0 0 1 1"
                       " (expected bit 0 = B B !B !B)\n", p, pass, s[0], s[1], s[2], s[3]);
                ok = 0;
            }
        }
        bias[p] = b;
        ones += b;
    }
    printf("probe: bias with the driver off: %lu pins at 1, %lu at 0", ones, PINS - ones);
    if (ones && ones < PINS) {
        printf(" (at 0:");
        for (p = 0; p < PINS; p++) if (!bias[p]) printf(" %lu", p);
        printf(")");
    }
    printf("\nprobe: reply bits 7..1 seen: OR %02X, AND %02X (undefined, not checked)\n",
           (unsigned)upper_or, (unsigned)upper_and);
    if (!ok) printf("probe: the replies do not fit the default logic-map as expected; stopping\n");
    else if (ones == 0 || ones == PINS)
        printf("probe: all pins at the same bias: the pin number (bits 7..2) is not checked\n");
    return ok;
}

/* ---- Bit check (--bits) ------------------------------------------------- */
/* Checks the guessed meaning of bits 1 and 0 before trusting it. This one
   DOES drive socket pins (whichever bit-1 value turns the driver on), so the
   ZIF socket must be empty. Per pin, x(b1, L) = pin << 2 | b1 << 1 | L:

     strobes 0..7    x(1,0) x(1,0) x(1,1) x(1,1) x(0,0) x(0,0) x(0,1) x(0,1)
     strobes 8..11   x(0,1) x(1,0) x(0,0) x(1,0)   drive, release at once
     strobes 12..15  x(1,1) x(0,0) x(1,0) x(0,0)   the same, bit 1 inverted

   On an empty socket a driven pin always reads its own level (reply bit 0
   constant, "match"), an undriven one its bias (bit 0 = L xor bias, so it
   follows L). Each byte is sent twice in 0..7: equal replies mean the reply
   belongs to the byte of the same strobe. Strobes 8..15 are for information:
   whether a pin just released still shows the driven level. */
static int bits_check(void)
{
    static const BYTE plan[16][2] = {   /* { bit 1, bit 0 } */
        {1,0},{1,0},{1,1},{1,1},{0,0},{0,0},{0,1},{0,1},
        {0,1},{1,0},{0,0},{1,0},{1,1},{0,0},{1,0},{0,0} };
    BYTE r[PINS][16];
    DWORD p, k, spec = 0, inverted = 0, other = 0, upper_or = 0, upper_and = 0xFE;
    DWORD rel[4] = { 0 };               /* strobes 9 and 11 under the guess: replies 00 01 10 11 */
    int c;

    for (p = 0; p < PINS; p++)
        for (k = 0; k < 16; k++) {
            c = fpga_exchange((BYTE)(p << 2 | plan[k][0] << 1 | plan[k][1]));
            if (c < 0) { printf("bits: transfer failed at pin %lu, strobe %lu\n", p, k); return 0; }
            r[p][k] = (BYTE)c;
            upper_or |= c & 0xFE;
            upper_and &= c & 0xFE;
        }

    printf("bits: reply bit 0 per pin, strobes 0..7 | 8..11 | 12..15 (see bits_check):\n");
    for (p = 0; p < PINS; p++) {
        BYTE b[16];
        int same, follows1, follows0, kind;
        for (k = 0; k < 16; k++) b[k] = r[p][k] & 1;
        same = b[0] == b[1] && b[2] == b[3] && b[4] == b[5] && b[6] == b[7];
        follows1 = b[1] != b[3];        /* bit 1 = 1: bit 0 follows L (undriven) */
        follows0 = b[5] != b[7];        /* bit 1 = 0 */
        if (same && follows1 && !follows0 && !b[5] && !b[7]) { kind = 0; spec++; bias[p] = b[1]; }
        else if (same && follows0 && !follows1 && !b[1] && !b[3]) { kind = 1; inverted++; }
        else { kind = 2; other++; }
        if (kind == 0) rel[b[9] << 1 | b[11]]++;
        printf("  pin %2lu: ", p);
        for (k = 0; k < 16; k++) printf("%u%s", b[k], k == 7 || k == 11 ? " | " : (k & 1) ? " " : "");
        printf("  %s\n", kind == 0 ? "as described" : kind == 1 ? "BIT 1 INVERTED" : "DOES NOT FIT");
        if (kind == 2) {
            printf("          bytes:");
            for (k = 0; k < 16; k++) printf(" %02X", r[p][k]);
            printf("\n");
        }
    }
    printf("bits: %lu pins as described (bit 1 = driver off, bit 0 = level, reply bit 0 = 0 on match),"
           " %lu with bit 1 inverted, %lu fit neither\n", spec, inverted, other);
    printf("bits: reply bits 7..1 seen: OR %02X, AND %02X\n", (unsigned)upper_or, (unsigned)upper_and);
    if (spec)
        printf("bits: released at once after driving 1 / 0, replies (strobes 9, 11): 00 %lu, 01 %lu,"
               " 10 %lu, 11 %lu pins\n", rel[0], rel[1], rel[2], rel[3]);

    /* leave every driver off by whichever meaning fits */
    for (p = 0; p < PINS; p++)
        fpga_exchange((BYTE)(p << 2 | (inverted > spec ? 0 : DISABLE)));
    return spec == PINS;
}

/* ---- Rounds ------------------------------------------------------------- */
static int round_t34(void)
{
    BYTE buf[MAX_BYTES];
    LtTransfer_t t;
    DWORD vs = 1 + rnd() % 4, vectors = 1 + rnd() % (MAX_BYTES / vs), n = vs * vectors, i, r;
    DWORD bad = (rnd() & 1) ? rnd() % n : (DWORD)-1;
    for (i = 0; i < n; i++) buf[i] = byte_with_reply(rnd(), i != bad);
    if (bad != (DWORD)-1) planted++;
    memset(&t, 0, sizeof t);
    t.BufferPtr = buf;
    t.RequestSize = (WORD)vectors;
    t.TestVecSize = (WORD)vs;
    r = kp_call(0x34, &t);
    if (bad == (DWORD)-1) {
        stats[R_T34].strobes += n;
        if (r != 1 || t.CheckFailed || t.RequestSize != 0xFFFF || t.BufferPtr != buf + n)
            return fail(R_T34, "%lu x %lu bytes: result %lu, CheckFailed %lu, RS %u, %u bytes sent"
                        " (expected pass)", vectors, vs, r, t.CheckFailed, t.RequestSize,
                        (unsigned)(t.BufferPtr - buf));
        return 1;
    }
    stats[R_T34].strobes += bad + 1;
    if (r != 1 || !t.CheckFailed || t.RequestSize != vectors - bad / vs - 1 || t.BufferPtr != buf + bad + 1)
        return fail(R_T34, "%lu x %lu bytes, planted %02X at byte %lu: result %lu, CheckFailed %lu,"
                    " RS %u, %u bytes sent", vectors, vs, buf[bad], bad, r, t.CheckFailed,
                    t.RequestSize, (unsigned)(t.BufferPtr - buf));
    caught++;
    return 1;
}

static int round_t2d(void)
{
    BYTE buf[MAX_BYTES];
    LtTransfer_t t;
    DWORD vs = 1 + rnd() % 8, vectors = 1 + rnd() % (MAX_BYTES / vs), n = vs * vectors, i, r;
    DWORD bad = (rnd() & 1) ? rnd() % vectors : (DWORD)-1;
    for (i = 0; i < n; i++)                     /* only each vector's last byte is tested */
        buf[i] = (i % vs == vs - 1) ? byte_with_reply(rnd(), i / vs != bad) : fpga_byte(rnd(), rnd());
    if (bad != (DWORD)-1) planted++;
    memset(&t, 0, sizeof t);
    t.BufferPtr = buf;
    t.RequestSize = (WORD)vectors;
    t.TestVecSize = (WORD)vs;
    t.CheckBitsIgnore = 0xFE;
    r = kp_call(0x2D, &t);
    if (bad == (DWORD)-1) {
        stats[R_T2D].strobes += n;
        if (r != 1 || t.CheckFailed || t.RequestSize != 0xFFFF || t.BufferPtr != buf + n
            || !(t.CheckBitsActual & 1))
            return fail(R_T2D, "%lu x %lu bytes: result %lu, CheckFailed %lu, RS %u, %u bytes sent,"
                        " CheckBitsActual %02X (expected pass)", vectors, vs, r, t.CheckFailed,
                        t.RequestSize, (unsigned)(t.BufferPtr - buf), t.CheckBitsActual);
        return 1;
    }
    stats[R_T2D].strobes += vs * (bad + 1);
    if (r != 1 || !t.CheckFailed || t.RequestSize != vectors - bad - 1
        || t.BufferPtr != buf + vs * (bad + 1) || (t.CheckBitsActual & 1))
        return fail(R_T2D, "%lu x %lu bytes, planted in vector %lu: result %lu, CheckFailed %lu,"
                    " RS %u, %u bytes sent, CheckBitsActual %02X", vectors, vs, bad, r,
                    t.CheckFailed, t.RequestSize, (unsigned)(t.BufferPtr - buf), t.CheckBitsActual);
    caught++;
    return 1;
}

/* TT 2E (tt 0x2E) or TT 35 (tt 0x35): one byte repeated, every reply checked. */
static int round_receive(int type, DWORD tt)
{
    BYTE buf[MAX_BYTES + 1], b = fpga_byte(rnd(), rnd()), want = expected_bit(b);
    LtTransfer_t t;
    DWORD n = 1 + rnd() % MAX_BYTES, i, first, r;
    memset(buf, 0xEE, sizeof buf);
    memset(&t, 0, sizeof t);
    if (tt == 0x2E) {                           /* TT 2E strobes the byte already loaded */
        t.BufferPtr = &b;
        t.RequestSize = 1;
        if ((r = kp_call(0x2C, &t)) != 1) return fail(type, "TT 2C result %lu", r);
        stats[type].strobes++;
        memset(&t, 0, sizeof t);
        first = 0;
    } else {                                    /* TT 35 loads PaddingByte, reads before each strobe: */
        t.PaddingByte = b;                      /* buf[0] is the reply to the last round's strobe */
        first = 1;
    }
    t.BufferPtr = buf;
    t.RequestSize = (WORD)n;
    r = kp_call(tt, &t);
    stats[type].strobes += n;
    if (r != 1 || t.BufferPtr != buf + n)
        return fail(type, "TT %02lX result %lu, %u of %lu bytes", tt, r, (unsigned)(t.BufferPtr - buf), n);
    for (i = first; i < n; i++)
        if ((buf[i] & 1) != want)
            return fail(type, "TT %02lX, byte %02X, reply %lu of %lu: %02X (expected bit 0 = %u)",
                        tt, b, i, n, buf[i], want);
    return 1;
}

static int round_t2c(void)
{
    BYTE buf[MAX_BYTES], last = byte_with_reply(rnd(), (int)(rnd() & 1));
    LtTransfer_t t;
    DWORD n = 1 + rnd() % MAX_BYTES, i, r;
    int reply;
    for (i = 0; i < n; i++) buf[i] = fpga_byte(rnd(), rnd());
    memset(&t, 0, sizeof t);
    t.BufferPtr = buf;
    t.RequestSize = (WORD)n;
    r = kp_call(0x2C, &t);
    stats[R_T2C].strobes += n + 1;
    if (r != 1 || t.BufferPtr != buf + n || t.RequestSize != 0xFFFF)
        return fail(R_T2C, "TT 2C result %lu, %u of %lu bytes, RS %u", r,
                    (unsigned)(t.BufferPtr - buf), n, t.RequestSize);
    reply = fpga_exchange(last);
    if (reply < 0 || (reply & 1) != expected_bit(last))
        return fail(R_T2C, "after %lu bytes: byte %02X, reply %d (expected bit 0 = %u)", n, last,
                    reply, expected_bit(last));
    return 1;
}

static int round_echo23(void)
{
    BYTE v = (BYTE)rnd(), b = 0;
    DWORD r = fixed(0x23, 0x4C, v, PADDING, 0, &b);
    stats[R_ECHO23].strobes += 3;
    if (r != 1 || b != v) return fail(R_ECHO23, "sent %02X, got %02X, result %lu", v, b, r);
    return 1;
}

int main(int argc, char **argv)
{
    HMODULE dll;
    WD_KERNEL_PLUGIN kp;
    LTPortSpec_t port = { 0x378, 20000 };
    double seconds = 60, start, last_report, now;
    unsigned long total = 0, total_failures = 0;
    DWORD n, seed = GetTickCount() | 1;
    BYTE version[40];
    LtTransfer_t t;
    int i, probe_only = 0, bits_only = 0, steps = 0, keep_leds = 0;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = strtoul(argv[++i], NULL, 0) | 1;
        else if (!strcmp(argv[i], "--probe-only")) probe_only = 1;
        else if (!strcmp(argv[i], "--bits")) bits_only = 1;
        else if (!strcmp(argv[i], "--steps")) steps = keep_leds = 1;
        else { printf("usage: test_shim_fpga [--seconds N] [--seed S] [--probe-only | --bits]\n"); return 2; }
    }
    rng = seed;
    QueryPerformanceFrequency(&freq);
    SetConsoleCtrlHandler(on_ctrl_c, TRUE);

    dll = LoadLibraryA("usb2lt48.dll");
    if (!dll) { printf("usb2lt48.dll not found\n"); return 1; }
    u48_CreateFileA = (CreateFileA_t)GetProcAddress(dll, "U48_CreateFileA");
    u48_DeviceIoControl = (DeviceIoControl_t)GetProcAddress(dll, "U48_DeviceIoControl");
    u48_CloseHandle = (CloseHandle_t)GetProcAddress(dll, "U48_CloseHandle");
    if (!u48_CreateFileA || !u48_DeviceIoControl || !u48_CloseHandle) { printf("exports missing\n"); return 1; }
    drv = u48_CreateFileA("\\\\.\\WINDRVR", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    memset(&kp, 0, sizeof kp);
    kp.pcDriverName = "LTKP1";
    kp.pOpenData = &port;
    u48_DeviceIoControl(drv, IOCTL_1A_KP_OPEN, &kp, sizeof kp, NULL, 0, &n, NULL);
    plugin = kp.hKernelPlugIn;
    if (!plugin) { printf("KP_OPEN failed\n"); return 1; }

    /* the version string (51 AA 55, TT 2E): the LT48 answers */
    {
        BYTE len = 0;
        memset(version, 0, sizeof version);
        if (fixed(0x1D, 0x00, 0, 0, 0, NULL) != 1 || fixed(0x24, 0x51, 0xAA, 0x55, PADDING, &len) != 1
            || len != 33) {
            printf("The LT48 does not answer\n");
            return 1;
        }
        memset(&t, 0, sizeof t);
        t.BufferPtr = version;
        t.RequestSize = 33;
        t.PaddingByte = PADDING;
        if (kp_call(0x2E, &t) != 1 || memcmp(version, "LabTool-48", 10) != 0) {
            printf("The LT48 does not answer (version string \"%.33s\")\n", (char *)version);
            return 1;
        }
    }
    printf("LT48: \"%s\". Seed %lu, %.0f s (Ctrl+C stops)\n", (char *)version, (unsigned long)seed, seconds);
    /* LABTOOL_OP_40 writes the register that also holds the pull-up DAC
       (0xF838, parallel spec 9), so --steps leaves the LEDs alone */
    if (!keep_leds) fixed(0x1E, 0x40, LED_ORANGE, 0, 0, NULL);

    if (steps) {
        /* --steps: one FPGA byte per line of stdin (hex), each sent with TT 2D
           and its reply printed; for a scope script. EOF ends it. */
        char line[64];
        setvbuf(stdout, NULL, _IONBF, 0);
        printf("READY\n");
        while (fgets(line, sizeof line, stdin)) {
            if (line[0] == 'W') {           /* "W n": TT 2C, n FPGA bytes 01 00 01 00 ... (pin 0) */
                static BYTE alt[MAX_BYTES];
                DWORD k, count = strtoul(line + 1, NULL, 10);
                if (count < 1 || count > MAX_BYTES) count = MAX_BYTES;
                for (k = 0; k < count; k++) alt[k] = (BYTE)(k & 1 ? 0x00 : 0x01);
                memset(&t, 0, sizeof t);
                t.BufferPtr = alt;
                t.RequestSize = (WORD)count;
                printf("WAIT LOOP %lu RESULT %lu\n", count, kp_call(0x2C, &t));
            } else if (line[0] == 'E') {    /* "E v": Echo Single Byte (4C v, padding), TT 23 */
                BYTE v = (BYTE)strtoul(line + 1, NULL, 16), got = 0;
                DWORD r = fixed(0x23, 0x4C, v, PADDING, 0, &got);
                printf("ECHO %02X GOT %02X RESULT %lu\n", v, got, r);
            } else if (line[0] == 'C') {    /* "C op [p1]": a one-byte (TT 1D) or two-byte (TT 1E) command */
                char *end, *end2;
                BYTE op = (BYTE)strtoul(line + 1, &end, 16), p1 = (BYTE)strtoul(end, &end2, 16);
                if (end2 == end)
                    printf("COMMAND %02X RESULT %lu\n", op, fixed(0x1D, op, 0, 0, 0, NULL));
                else
                    printf("COMMAND %02X %02X RESULT %lu\n", op, p1, fixed(0x1E, op, p1, 0, 0, NULL));
            } else {
                BYTE b = (BYTE)strtoul(line, NULL, 16);
                printf("SENT %02X REPLY %d\n", b, fpga_exchange(b));
            }
        }
        fixed(0x1D, 0x00, 0, 0, 0, NULL);
        if (!keep_leds) fixed(0x1E, 0x40, LED_GREEN, 0, 0, NULL);
        u48_DeviceIoControl(drv, IOCTL_1B_KP_CLOSE, &kp, sizeof kp, NULL, 0, &n, NULL);
        u48_CloseHandle(drv);
        return 0;
    }
    if (bits_only) {
        int ok = bits_check();
        fixed(0x1D, 0x00, 0, 0, 0, NULL);
        fixed(0x1E, 0x40, LED_GREEN, 0, 0, NULL);
        u48_DeviceIoControl(drv, IOCTL_1B_KP_CLOSE, &kp, sizeof kp, NULL, 0, &n, NULL);
        u48_CloseHandle(drv);
        printf(ok ? "RESULT: bits 1 and 0 as described\n" : "RESULT: bits 1 and 0 NOT as described\n");
        return ok ? 0 : 1;
    }
    if (!probe() || probe_only) {
        fixed(0x1D, 0x00, 0, 0, 0, NULL);
        fixed(0x1E, 0x40, LED_GREEN, 0, 0, NULL);
        u48_DeviceIoControl(drv, IOCTL_1B_KP_CLOSE, &kp, sizeof kp, NULL, 0, &n, NULL);
        u48_CloseHandle(drv);
        return probe_only ? 0 : 1;
    }

    start = last_report = now_ms();
    while (!stop_requested && (now = now_ms()) - start < seconds * 1000.0) {
        int type = (int)(rnd() % 10);
        double t0;
        type = type < 3 ? R_T34 : type < 5 ? R_T2D : type < 6 ? R_T2E : type < 7 ? R_T35
             : type < 8 ? R_T2C : R_ECHO23;
        t0 = now_ms();
        switch (type) {
        case R_T34: round_t34(); break;
        case R_T2D: round_t2d(); break;
        case R_T2E: round_receive(R_T2E, 0x2E); break;
        case R_T35: round_receive(R_T35, 0x35); break;
        case R_T2C: round_t2c(); break;
        default:    round_echo23(); break;
        }
        stats[type].ms += now_ms() - t0;
        stats[type].rounds++;
        total++;
        if (now - last_report >= 10000.0) {
            unsigned long long strobes = 0;
            total_failures = 0;
            for (i = 0; i < ROUND_TYPES; i++) { strobes += stats[i].strobes; total_failures += stats[i].failures; }
            printf("[%6.0f s] rounds %lu  strobes %llu  failures %lu\n", (now - start) / 1000.0,
                   total, strobes, total_failures);
            last_report = now;
        }
    }

    total_failures = 0;
    printf("\nAfter %.1f s, seed %lu:\n", (now_ms() - start) / 1000.0, (unsigned long)seed);
    printf("  %-8s %9s %9s %12s %10s\n", "round", "rounds", "failures", "strobes", "us/strobe");
    for (i = 0; i < ROUND_TYPES; i++) {
        printf("  %-8s %9lu %9lu %12llu %10.2f\n", round_names[i], stats[i].rounds, stats[i].failures,
               stats[i].strobes, stats[i].strobes ? stats[i].ms * 1000.0 / (double)stats[i].strobes : 0.0);
        total_failures += stats[i].failures;
    }
    printf("  planted failing bytes %lu, reported exactly %lu\n", planted, caught);

    fixed(0x1D, 0x00, 0, 0, 0, NULL);
    fixed(0x1E, 0x40, LED_GREEN, 0, 0, NULL);
    u48_DeviceIoControl(drv, IOCTL_1B_KP_CLOSE, &kp, sizeof kp, NULL, 0, &n, NULL);
    u48_CloseHandle(drv);
    printf(total_failures ? "RESULT: %lu FAILURES\n" : "RESULT: no failures\n", total_failures);
    return total_failures ? 1 : 0;
}
