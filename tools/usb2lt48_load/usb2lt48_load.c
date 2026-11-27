/*
 * usb2lt48_load - load the USB2LT48 firmware extension into a USB2LPT 1.7
 * (FX2) adapter, and check that it answers.
 *
 * Usage:
 *   usb2lt48_load [options] [HEXFILE]
 *     HEXFILE           the assembled extension (default build\usb2lt48.hex)
 *     --index K         use the K-th adapter listed (default: first supported one)
 *     --accept-hwid ID  also accept this hardware ID (may be repeated)
 *     --no-test         load only, skip the protocol self-test
 *     --test-only       do not load; only run the self-test
 *     --unload          leave USB2LT48_MODE and put the stock hooks back (the
 *                       extension stays in RAM but is no longer called)
 *
 * What it does (protocol spec section 2, "Extension version"):
 *   1. Find the adapter and check the stock firmware's fingerprint.
 *   2. If an extension is already hooked in, make it leave USB2LT48_MODE
 *      (which powers the Driver Board down and hands the pins back), then
 *      unhook it.
 *   3. Write the code, then the version block (0008h..000Ah), then the
 *      main-loop hook at 0036h, and patch the opcode hook at 002Fh last, so
 *      the firmware never jumps into code that is only partly written.
 *   4. Read everything back and compare.
 *   5. Send a few test packets and check the replies. They do not power the
 *      Driver Board, so nothing reaches the LT48.
 *
 * Nothing is flashed. Unplugging the adapter restores the stock firmware.
 *
 * Build (32- or 64-bit; Windows XP and later):
 *   cl /W4 /O2 /I tools\common tools\usb2lt48_load\usb2lt48_load.c tools\common\usb2lpt_dev.c
 */
#include "usb2lpt_dev.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Memory layout (must match firmware/usb2lpt_stock.inc) ---------------- */
#define RAM_SIZE            0x1000      /* the extension lives below 1000h */
#define VERSION_ADDR        0x0008      /* WORD version (little-endian), check byte */
#define VERSION_LEN         3
#define HOOK_ADDR           0x002F      /* opcode hook: 2-byte stub */
#define HOOK_LEN            2
#define MAIN_HOOK_ADDR      0x0036      /* main-loop hook: RET, 0037h unused */
#define MAIN_HOOK_LEN       2
#define CODE_START          0x0039      /* free code area 0039h..0FFFh */
#define CODE_END            0x0FFF

static const BYTE stock_hook[HOOK_LEN] = { 0xD3, 0x22 };   /* SETB C / RET */
static const BYTE stock_main_hook[1] = { 0x22 };            /* RET */

#define XRAM_CHUNK          1024        /* bytes per XRAM write request */

/* ---- The image to load ----------------------------------------------------- */
static BYTE image[RAM_SIZE];
static BYTE present[RAM_SIZE];          /* 1 where the HEX file gives a byte */

static int allowed_address(unsigned a)
{
    return (a >= VERSION_ADDR && a < VERSION_ADDR + VERSION_LEN)
        || (a >= HOOK_ADDR && a < HOOK_ADDR + HOOK_LEN)
        || (a >= MAIN_HOOK_ADDR && a < MAIN_HOOK_ADDR + MAIN_HOOK_LEN)
        || (a >= CODE_START && a <= CODE_END);
}

static int hex_value(const char *s, int digits, unsigned *v)
{
    char buf[9];
    char *end;
    if (digits > 8 || (int)strlen(s) < digits) return 0;
    memcpy(buf, s, (size_t)digits);
    buf[digits] = 0;
    *v = (unsigned)strtoul(buf, &end, 16);
    return *end == 0;
}

/* Reads an Intel HEX file into image[]/present[]. Only data records (00) and
   the end record (01) are expected; every byte must fall in an area the
   extension may use. Returns 1 on success, 0 after printing the problem. */
static int read_hex_file(const char *path)
{
    char line[600];
    int line_no = 0;
    FILE *f = fopen(path, "r");

    if (!f) {
        fprintf(stderr, "Cannot open %s\n", path);
        return 0;
    }
    while (fgets(line, sizeof line, f)) {
        unsigned count, addr, type, value, sum, i;
        char *p = line;
        line_no++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\r' || *p == '\n' || *p == 0) continue;
        if (*p != ':'
            || !hex_value(p + 1, 2, &count) || !hex_value(p + 3, 4, &addr)
            || !hex_value(p + 7, 2, &type)) {
            fprintf(stderr, "%s line %d: not an Intel HEX record\n", path, line_no);
            fclose(f);
            return 0;
        }
        sum = count + (addr >> 8) + (addr & 0xFF) + type;
        for (i = 0; i <= count; i++) {          /* data bytes, then the checksum */
            if (!hex_value(p + 9 + 2 * i, 2, &value)) {
                fprintf(stderr, "%s line %d: record too short\n", path, line_no);
                fclose(f);
                return 0;
            }
            sum += value;
            if (i < count && type == 0) {
                unsigned a = addr + i;
                if (a >= RAM_SIZE || !allowed_address(a)) {
                    fprintf(stderr, "%s line %d: byte at %04Xh is outside the areas the extension may use\n"
                                    "  (%04Xh-%04Xh version, %04Xh-%04Xh and %04Xh-%04Xh hooks, %04Xh-%04Xh code)\n",
                            path, line_no, a, VERSION_ADDR, VERSION_ADDR + VERSION_LEN - 1,
                            HOOK_ADDR, HOOK_ADDR + HOOK_LEN - 1,
                            MAIN_HOOK_ADDR, MAIN_HOOK_ADDR + MAIN_HOOK_LEN - 1, CODE_START, CODE_END);
                    fclose(f);
                    return 0;
                }
                image[a] = (BYTE)value;
                present[a] = 1;
            }
        }
        if ((sum & 0xFF) != 0) {
            fprintf(stderr, "%s line %d: checksum error\n", path, line_no);
            fclose(f);
            return 0;
        }
        if (type == 1) break;                   /* end of file */
        if (type != 0) {
            fprintf(stderr, "%s line %d: unexpected record type %02X\n", path, line_no, type);
            fclose(f);
            return 0;
        }
    }
    fclose(f);

    /* The version block and the hook must both be there. */
    {
        unsigned a;
        for (a = VERSION_ADDR; a < VERSION_ADDR + VERSION_LEN; a++)
            if (!present[a]) {
                fprintf(stderr, "%s: the version block (%04Xh-%04Xh) is missing\n",
                        path, VERSION_ADDR, VERSION_ADDR + VERSION_LEN - 1);
                return 0;
            }
        for (a = HOOK_ADDR; a < HOOK_ADDR + HOOK_LEN; a++)
            if (!present[a]) {
                fprintf(stderr, "%s: the opcode hook (%04Xh-%04Xh) is missing\n",
                        path, HOOK_ADDR, HOOK_ADDR + HOOK_LEN - 1);
                return 0;
            }
        if ((BYTE)(image[VERSION_ADDR] ^ 0xA5) != image[VERSION_ADDR + 2]) {
            fprintf(stderr, "%s: the version check byte is wrong\n", path);
            return 0;
        }
    }
    return 1;
}

/* Writes every present byte in [from, to] in runs of consecutive bytes. */
static int write_area(HANDLE h, unsigned from, unsigned to)
{
    unsigned a = from;
    while (a <= to) {
        unsigned start, len;
        while (a <= to && !present[a]) a++;
        if (a > to) break;
        start = a;
        while (a <= to && present[a] && a - start < XRAM_CHUNK) a++;
        len = a - start;
        if (!usb2lpt_xram_write(h, (WORD)start, image + start, len)) {
            usb2lpt_report_error(h, "Writing the adapter's RAM (IOCTL_VLPT_XramWrite)");
            return 0;
        }
    }
    return 1;
}

/* Reads back every present byte and compares. */
static int verify_image(HANDLE h)
{
    static BYTE readback[RAM_SIZE];
    unsigned a, errors = 0;

    for (a = 0; a < RAM_SIZE; a += XRAM_CHUNK)
        if (!usb2lpt_xram_read(h, (WORD)a, readback + a, XRAM_CHUNK)) {
            usb2lpt_report_error(h, "Reading the adapter's RAM back (IOCTL_VLPT_XramRead)");
            return 0;
        }
    for (a = 0; a < RAM_SIZE; a++)
        if (present[a] && readback[a] != image[a]) {
            if (errors < 10)
                fprintf(stderr, "  %04Xh: wrote %02X, read back %02X\n", a, image[a], readback[a]);
            errors++;
        }
    if (errors) {
        fprintf(stderr, "Verify failed: %u byte(s) differ\n", errors);
        return 0;
    }
    return 1;
}

/* Reads the version block and the hook. Returns 1 if the extension is
   loaded (check byte matches and the hook is patched), with *version set. */
static int extension_loaded(HANDLE h, unsigned *version)
{
    BYTE v[VERSION_LEN], hook[HOOK_LEN];
    if (!usb2lpt_xram_read(h, VERSION_ADDR, v, sizeof v)
        || !usb2lpt_xram_read(h, HOOK_ADDR, hook, sizeof hook))
        return 0;
    *version = v[0] | (v[1] << 8);
    return (BYTE)(v[0] ^ 0xA5) == v[2] && memcmp(hook, stock_hook, HOOK_LEN) != 0;
}

/* ---- Self-test --------------------------------------------------------------- */
typedef struct {
    const char *what;
    BYTE out[16];
    DWORD outlen;
    BYTE expect[16];
    DWORD expectlen;
    int last_byte_any;              /* 1: the last reply byte is a port value, any is fine */
    int full_packet;                /* 1: ignore out/expect, run full_packet_case() */
    DWORD min_ms, max_ms;           /* if max_ms: the reply must take this long */
} TestCase;

/* Every packet produces a reply, so a missing reply means a fault. Expected
   replies are for extension version 0.8. The pin mode is only entered with
   the Driver Board unpowered: nothing reaches the LT48.
   The timed tests check the simulated Busy and BUSY_TIMEOUT against the PC's
   clock; their upper limits allow for the USB round trip.
   The extension's variables survive reloading it, so the first packet
   brings it to a known state whatever it was doing: ChangeOperatingMode
   "leave" with RECOVERY_RESYNC is accepted with any a bit. The tests end
   outside USB2LT48_MODE. */
static const TestCase tests[] = {
    { "ChangeOperatingMode leave + RECOVERY_RESYNC", { 0x31, 0x00, 0x08, 0x00 }, 4, { 0x00, 0x00 }, 2, 0 },
    { "CHECK_EXTENSION: the code's CRC matches",  { 0x31, 0x50, 0x10, 0x00 }, 4, { 0x00, 0x50 }, 2, 0, 0, 0, 100 },
    { "HighOrderWordForNext",                    { 0x30, 0x01, 0x00, 0x00 }, 4, { 0x00, 0x01 }, 2, 0 },
    { "special function skipped, then config",   { 0x21, 0x55, 0x30, 0x02, 0x00, 0x00 }, 6, { 0x00, 0x02 }, 2, 0 },
    { "undefined config opcode -> BAD_OPCODE",   { 0x37, 0x03, 0x00, 0x00 }, 4, { 0x02, 0x03 }, 2, 0 },
    { "config outside the mode -> BAD_MODE, rest discarded",
                                                 { 0x32, 0x04, 0x00, 0x00, 0x30, 0x05, 0x00, 0x00 }, 8, { 0x06, 0x04 }, 2, 0 },
    { "data transfer outside the mode -> BAD_MODE", { 0x40, 0x06, 0x01, 0x00 }, 4, { 0x06, 0x06, 0x01, 0x00 }, 4, 0 },
    { "ChangeOperatingMode leave (not in mode)", { 0x31, 0x07, 0x00, 0x00 }, 4, { 0x00, 0x07 }, 2, 0 },
    { "stock read mixed in",                     { 0x30, 0x08, 0x00, 0x00, 0x11 }, 5, { 0x00, 0x08, 0x00 }, 3, 1 },
    { "enter on the pins, Driver Board unpowered", { 0x31, 0x09, 0x01, 0x00 }, 4, { 0x00, 0x09 }, 2, 0 },
    { "data transfer -> NO_DRIVER_BOARD, a := 1", { 0x40, 0x40, 0x01, 0x00 }, 4, { 0x07, 0x40, 0x01, 0x00 }, 4, 0 },
    { "leave the pins (a = 1)",                  { 0x39, 0x41, 0x00, 0x00 }, 4, { 0x00, 0x41 }, 2, 0 },
    /* In USB2LT48_MODE (loopback) from here on; expected a = 0 */
    { "enter USB2LT48_MODE with LOOPBACK",       { 0x31, 0x0A, 0x05, 0x00 }, 4, { 0x00, 0x0A }, 2, 0 },
    { "set the four configuration values",       { 0x32, 0x0B, 0x20, 0x4E, 0x33, 0x0C, 0xFE, 0xFF,
                                                   0x34, 0x0D, 0x02, 0x00, 0x35, 0x0E, 0x01, 0x00 }, 16,
                                                 { 0x00, 0x0B, 0x00, 0x0C, 0x00, 0x0D, 0x00, 0x0E }, 8, 0 },
    { "AssertionCheckPeriod 0 -> BAD_PARAMETER, a := 1",
                                                 { 0x34, 0x0F, 0x00, 0x00, 0x30, 0x10, 0x00, 0x00 }, 8, { 0x03, 0x0F }, 2, 0 },
    { "stale a = 0 discarded, a = 1 runs",       { 0x32, 0x11, 0x00, 0x00, 0x3A, 0x12, 0x00, 0x00 }, 8, { 0x00, 0x12 }, 2, 0 },
    /* Data transfers in loopback. Opcodes (cc = 01): 48h FinalSkip, no nibbles,
       a = 1; 7Fh ArrayRead and 7Ch OverlappedSkip, a = 1; 72h FinalTest, a = 0. */
    { "FinalSkip, no strobes, no OutBytes",      { 0x48, 0x13, 0x01, 0x00 }, 4, { 0x00, 0x13, 0x01, 0x00 }, 4, 0 },
    { "ArrayRead, 3 strobes: reads back 01 02 03",
                                                 { 0x7F, 0x17, 0x04, 0x03, 0x01, 0x02, 0x03 }, 7,
                                                 { 0x00, 0x17, 0x04, 0x03, 0x01, 0x02, 0x03 }, 7, 0 },
    { "OverlappedSkip, no strobes: last sent byte",
                                                 { 0x7C, 0x18, 0x01, 0x00 }, 4, { 0x00, 0x18, 0x02, 0x00, 0x03 }, 5, 0 },
    { "two ArrayReads filling a 512-byte reply", { 0 }, 0, { 0 }, 0, 0, 1 },
    { "ArrayRead, 255 strobes -> BAD_PACKING, a := 0",
                                                 { 0x7F, 0x19, 0x02, 0xFF, 0x00 }, 5, { 0x04, 0x19, 0x01, 0x00 }, 4, 0 },
    { "FinalTest passes (bit 0 = 1)",            { 0x72, 0x1A, 0x02, 0x01, 0x01 }, 5, { 0x00, 0x1A, 0x01, 0x01 }, 4, 0 },
    { "FinalTest fails: errant byte, a := 1",    { 0x72, 0x1B, 0x02, 0x01, 0xFE }, 5,
                                                 { 0x01, 0x1B, 0x02, 0x01, 0xFE }, 5, 0 },
    /* Simulated Busy (LoopbackBusyDuration 3Eh, a = 1). 49h FinalWait a = 1,
       41h FinalWait a = 0. BusyDurationTimeout 20000 (x 4 us = 80 ms) first:
       the test above left it at 0. */
    { "Busy 60 ms, FinalWait 5 strobes: 300 ms", { 0x3A, 0x2F, 0x20, 0x4E, 0x3E, 0x30, 0x60, 0xEA,
                                                   0x49, 0x31, 0x02, 0x05, 0x00 }, 13,
                                                 { 0x00, 0x2F, 0x00, 0x30, 0x00, 0x31, 0x01, 0x05 }, 8, 0, 0, 300, 340 },
    { "Busy never clears: BUSY_TIMEOUT at 100 ms, a := 0",
                                                 { 0x3A, 0x32, 0xA8, 0x61, 0x3E, 0x33, 0xFF, 0xFF,
                                                   0x7F, 0x34, 0x04, 0x03, 0x01, 0x02, 0x03 }, 15,
                                                 { 0x00, 0x32, 0x00, 0x33, 0x05, 0x34, 0x01, 0x01 }, 8, 0, 0, 100, 140 },
    { "still busy: times out before any strobe, a := 1",
                                                 { 0x41, 0x35, 0x01, 0x00 }, 4, { 0x05, 0x35, 0x01, 0x00 }, 4, 0, 0, 100, 140 },
    { "Busy cleared, resume with the 2 strobes left",
                                                 { 0x3E, 0x36, 0x00, 0x00, 0x7F, 0x37, 0x03, 0x02, 0x02, 0x03 }, 10,
                                                 { 0x00, 0x36, 0x00, 0x37, 0x03, 0x02, 0x02, 0x03 }, 8, 0, 0, 0, 40 },
    { "RECOVERY_RESYNC with a = 1 re-enters",    { 0x39, 0x14, 0x0D, 0x00 }, 4, { 0x00, 0x14 }, 2, 0 },
    { "leave USB2LT48_MODE (a = 1)",             { 0x39, 0x15, 0x00, 0x00 }, 4, { 0x00, 0x15 }, 2, 0 },
    { "config after leaving -> BAD_MODE",        { 0x32, 0x16, 0x00, 0x00 }, 4, { 0x06, 0x16 }, 2, 0 },
};

/* Two ArrayRead operations (a = 1) whose replies fill exactly one 512-byte
   packet: 4 + 254 InBytes, then 4 + 250. Builds the request and the
   expected reply. */
static void full_packet_case(BYTE *out, DWORD *outlen, BYTE *expect, DWORD *expectlen)
{
    static const BYTE request[] = { 0x7F, 0x20, 0x02, 254, 0xA5, 0x7F, 0x21, 0x02, 250, 0x5A };
    DWORD n = 0, i;

    memcpy(out, request, sizeof request);
    *outlen = sizeof request;
    expect[n++] = 0x00; expect[n++] = 0x20; expect[n++] = 255; expect[n++] = 254;
    for (i = 0; i < 254; i++) expect[n++] = 0xA5;
    expect[n++] = 0x00; expect[n++] = 0x21; expect[n++] = 251; expect[n++] = 250;
    for (i = 0; i < 250; i++) expect[n++] = 0x5A;
    *expectlen = n;
}

static int self_test(HANDLE h)
{
    size_t t;
    int failures = 0, thrown = usb2lpt_drain(h);

    if (thrown) printf("Threw away %d stale repl%s\n", thrown, thrown == 1 ? "y" : "ies");
    printf("Self-test:\n");
    for (t = 0; t < sizeof tests / sizeof tests[0]; t++) {
        const TestCase *c = &tests[t];
        BYTE reply[USB2LPT_MAX_PACKET];
        BYTE out_buf[USB2LPT_MAX_PACKET], expect_buf[USB2LPT_MAX_PACKET];
        const BYTE *out = c->out, *expect = c->expect;
        DWORD outlen = c->outlen, expectlen = c->expectlen;
        DWORD got = 0, i, ms;
        LARGE_INTEGER freq, t0, t1;
        int ok, r;

        if (c->full_packet) {
            full_packet_case(out_buf, &outlen, expect_buf, &expectlen);
            out = out_buf;
            expect = expect_buf;
        }
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
        r = usb2lpt_transact(h, out, outlen, reply, &got, 1000 + c->max_ms);
        QueryPerformanceCounter(&t1);
        ms = (DWORD)((t1.QuadPart - t0.QuadPart) * 1000 / freq.QuadPart);
        ok = (r == 1 && got == expectlen);
        for (i = 0; ok && i < got; i++)
            if (reply[i] != expect[i] && !(c->last_byte_any && i == got - 1))
                ok = 0;
        if (c->max_ms && (ms < c->min_ms || ms > c->max_ms))
            ok = 0;
        printf("  %-52s %s", c->what, ok ? "OK" : "FAILED");
        if (c->max_ms)
            printf("  (%lu ms, expected %lu..%lu)", (unsigned long)ms,
                   (unsigned long)c->min_ms, (unsigned long)c->max_ms);
        if (!ok) {
            if (r == 0) printf("  (no reply)");
            else if (r < 0) printf("  (I/O error)");
            else {
                printf("  got %lu bytes:", (unsigned long)got);
                for (i = 0; i < got && i < 16; i++) printf(" %02X", reply[i]);
                printf(", expected %lu:", (unsigned long)expectlen);
                for (i = 0; i < expectlen && i < 16; i++) printf(" %02X", expect[i]);
            }
            failures++;
        }
        printf("\n");
        if (r == 0) break;      /* no point carrying on without replies */
    }
    printf(failures ? "Self-test FAILED\n" : "Self-test passed\n");
    return failures == 0;
}

/* Sends one ChangeOperatingMode request and checks the reply. */
static int mode_request(HANDLE h, BYTE seq, BYTE flags, BYTE expected_rc, const char *what)
{
    BYTE out[4], reply[USB2LPT_MAX_PACKET];
    DWORD got = 0;
    int r, ok;
    out[0] = 0x31; out[1] = seq; out[2] = flags; out[3] = 0x00;
    r = usb2lpt_transact(h, out, sizeof out, reply, &got, 1000);
    ok = r == 1 && got == 2 && reply[0] == expected_rc && reply[1] == seq;
    printf("  %-52s %s", what, ok ? "OK" : "FAILED");
    if (!ok && r == 1) printf("  got %lu bytes: %02X %02X", (unsigned long)got, reply[0], reply[1]);
    else if (!ok) printf("  (%s)", r == 0 ? "no reply" : "I/O error");
    printf("\n");
    return ok;
}

/* CHECK_EXTENSION against a damaged extension: one bit of the stored CRC
   (the last byte of the code, never executed) is flipped in the adapter's
   RAM, then put back. Outside USB2LT48_MODE, so nothing is driven. */
static int damage_test(HANDLE h)
{
    WORD crc_addr = CODE_END;
    BYTE good, bad, back = 0;
    int ok;
    while (crc_addr > CODE_START && !present[crc_addr]) crc_addr--;
    if (!usb2lpt_xram_read(h, crc_addr, &good, 1)) return 0;
    bad = (BYTE)(good ^ 0x01);
    if (!usb2lpt_xram_write(h, crc_addr, &bad, 1)) return 0;
    ok = mode_request(h, 0x51, 0x10, 0x09, "one bit damaged -> EXTENSION_CORRUPT");
    if (!usb2lpt_xram_write(h, crc_addr, &good, 1) || !usb2lpt_xram_read(h, crc_addr, &back, 1)
        || back != good) {
        fprintf(stderr, "Putting back the byte at %04Xh failed: load the extension again.\n", crc_addr);
        return 0;
    }
    ok &= mode_request(h, 0x52, 0x10, 0x00, "repaired -> SUCCESS");
    printf(ok ? "Damage test passed\n" : "Damage test FAILED\n");
    return ok;
}

/* Sends ChangeOperatingMode "leave" with RECOVERY_RESYNC. Returns 1 on SUCCESS.
   A program that ended with packets in flight can leave replies queued in
   the FX2, and a reply that comes too late joins them: so the queue is
   drained before each try. (Retrying without draining only moves the
   stale replies on to whatever is sent next.) */
static int leave_mode(HANDLE h)
{
    static const BYTE leave[] = { 0x31, 0xF0, 0x08, 0x00 };
    int attempt;
    for (attempt = 0; attempt < 3; attempt++) {
        BYTE reply[USB2LPT_MAX_PACKET];
        DWORD got = 0, i;
        int r, thrown = usb2lpt_drain(h);
        if (thrown) printf("Threw away %d stale repl%s\n", thrown, thrown == 1 ? "y" : "ies");
        r = usb2lpt_transact(h, leave, sizeof leave, reply, &got, 1000);
        if (r == 1 && got == 2 && reply[0] == 0x00 && reply[1] == 0xF0) {
            printf("The loaded extension left USB2LT48_MODE.\n");
            return 1;
        }
        if (r != 1) {
            printf("Leaving USB2LT48_MODE: no reply\n");
            continue;
        }
        printf("Leaving USB2LT48_MODE: unexpected reply (stale?):");
        for (i = 0; i < got && i < 16; i++) printf(" %02X", reply[i]);
        printf(got > 16 ? " ...\n" : "\n");
    }
    return 0;
}

/* ---- main -------------------------------------------------------------------- */
int main(int argc, char **argv)
{
    Usb2lptAdapter adapters[8];
    const char *hex_path = "build\\usb2lt48.hex";
    int index = -1, do_load = 1, do_test = 1, do_unload = 0, found, chosen, i;
    unsigned version = 0;
    HANDLE h;

    usb2lpt_accept_hwids_from_environment();
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--index") && i + 1 < argc)
            index = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--accept-hwid") && i + 1 < argc)
            usb2lpt_accept_hwid(argv[++i]);
        else if (!strcmp(argv[i], "--no-test"))
            do_test = 0;
        else if (!strcmp(argv[i], "--test-only"))
            do_load = 0;
        else if (!strcmp(argv[i], "--unload"))
            do_unload = 1, do_load = 0, do_test = 0;
        else if (argv[i][0] != '-')
            hex_path = argv[i];
        else {
            fprintf(stderr, "usage: %s [--index K] [--accept-hwid ID] [--no-test | --test-only | --unload] [HEXFILE]\n",
                    argv[0]);
            return 2;
        }
    }

    if (do_load && !read_hex_file(hex_path)) return 1;

    found = usb2lpt_find_adapters(adapters, 8);
    chosen = usb2lpt_choose_adapter(adapters, found, index);
    if (chosen < 0) return 1;
    h = usb2lpt_open(&adapters[chosen]);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Opening adapter %d failed: Win32 error %lu\n", chosen, (unsigned long)GetLastError());
        return 1;
    }
    if (!usb2lpt_check_firmware(h)) { CloseHandle(h); return 1; }

    if (extension_loaded(h, &version))
        printf("An extension (version %u.%u) is hooked in.\n", version >> 8, version & 0xFF);
    else
        printf("No extension is hooked in.\n");

    if (do_unload || do_load) {
        /* A loaded extension may be powering the Driver Board: make it leave
           USB2LT48_MODE first (from version 0.3 on, ChangeOperatingMode
           "leave" with RECOVERY_RESYNC is accepted whatever the a bit). */
        if (extension_loaded(h, &version) && version >= 0x0003 && !leave_mode(h)) {
            fprintf(stderr, "The loaded extension did not leave USB2LT48_MODE. Unplug the adapter\n"
                            "(this also switches the Driver Board off) and try again.\n");
            CloseHandle(h);
            return 1;
        }
        /* Unhook, so the firmware never runs code being overwritten. */
        if (!usb2lpt_xram_write(h, HOOK_ADDR, stock_hook, HOOK_LEN)
            || !usb2lpt_xram_write(h, MAIN_HOOK_ADDR, stock_main_hook, sizeof stock_main_hook)) {
            usb2lpt_report_error(h, "Restoring the stock hooks");
            CloseHandle(h);
            return 1;
        }
        if (do_unload) {
            printf("Stock hooks restored.\n");
            CloseHandle(h);
            return 0;
        }
    }

    if (do_load) {
        printf("Loading %s\n", hex_path);
        if (!write_area(h, CODE_START, CODE_END)
            || !write_area(h, VERSION_ADDR, VERSION_ADDR + VERSION_LEN - 1)
            || !write_area(h, MAIN_HOOK_ADDR, MAIN_HOOK_ADDR + MAIN_HOOK_LEN - 1)
            || !write_area(h, HOOK_ADDR, HOOK_ADDR + HOOK_LEN - 1)      /* last */
            || !verify_image(h)) {
            fprintf(stderr, "Loading failed. Unplug and replug the adapter to restore the stock firmware.\n");
            CloseHandle(h);
            return 1;
        }
        if (!extension_loaded(h, &version)) {
            fprintf(stderr, "The extension does not show as loaded after writing it\n");
            CloseHandle(h);
            return 1;
        }
        printf("Loaded and verified: extension version %u.%u\n", version >> 8, version & 0xFF);
    }

    if (do_test) {
        if (!do_load && !extension_loaded(h, &version)) {
            fprintf(stderr, "No extension is loaded, so there is nothing to test.\n");
            CloseHandle(h);
            return 1;
        }
        if (!self_test(h)) { CloseHandle(h); return 1; }
        /* needs the HEX file, for the address of the stored CRC */
        if (do_load && !damage_test(h)) { CloseHandle(h); return 1; }
    }
    CloseHandle(h);
    return 0;
}
