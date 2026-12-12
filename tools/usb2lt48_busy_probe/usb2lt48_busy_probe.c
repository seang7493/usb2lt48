/*
 * usb2lt48_busy_probe - one step of the Busy round-trip sweep
 * (tools/busy_probe.py): loads a SET_BUSY_PROBE build of the extension,
 * sends FPGA bytes to the LT48 and reads back how many of the probe's Busy
 * samples saw Busy high.
 *
 * A probe build samples Busy once after every strobe of its send loop, N FX2
 * cycles (83.3 ns each) after nStrobe is released, and counts the samples and
 * the Busy-high ones in XRAM at BUSY_PROBE (firmware/usb2lt48.a51). The LT48
 * raises Busy when it takes a byte and clears it by itself once an FPGA byte
 * is done, so a stream of FPGA bytes needs nothing else from the PC. The
 * fraction of samples that saw Busy high, over a sweep of N, gives the time
 * from the release to Busy rising at the FX2: the rise of nStrobe through
 * the pull-up and the cable, the LT48's response, Busy back through the
 * cable. No scope needed (docs/notes/lt48xp-scoping.md, "Measuring the
 * timing without a scope").
 *
 * The FPGA byte is FFh: pin number 63 (acts as 47), state 3, an input
 * weakly biased by the pull-up enable (parallel interface spec, section 6).
 * Keep the ZIF socket empty all the same. Each operation is 255 strobes of
 * it with nCommand high (FinalWait); the first strobe of an operation is not
 * sampled, so each gives 254 samples.
 *
 * Usage:
 *   usb2lt48_busy_probe [options] HEXFILE
 *     --samples N       at least this many samples (default 100000)
 *     --no-reset        enter the pin mode without LT48_RESET (the sweep resets
 *                       only before its first step)
 *     --led HEX         set the LT48's LEDs (LABTOOL_OP_40: 01 orange,
 *                       02 red, 04 green) after the samples, before leaving
 *     --index K, --accept-hwid ID, --force-firmware   as usb2lt48_load
 * Output: one line "RESULT PASS|FAIL samples=S high=H ..."; exit code 0 for
 * PASS. The extension stays loaded; the pin mode is left (Driver Board off).
 *
 * Needs: the Driver Board and a powered LT48 with the ZIF socket EMPTY. The
 * shim must not be running (one program per adapter).
 *
 * Build (32- or 64-bit; Windows XP and later):
 *   cl /W4 /O2 /I tools\common tools\usb2lt48_busy_probe\usb2lt48_busy_probe.c
 *      tools\common\usb2lpt_dev.c tools\common\u48_ext.c
 */
#include "usb2lpt_dev.h"
#include "u48_ext.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUSY_PROBE          0x3F30      /* firmware/usb2lt48.a51 */
#define OP_CHANGE_MODE      0x31        /* configuration option 1, a = 0 */
#define MODE_USB2LT48       0x01
#define MODE_DRIVER_POWER   0x02
#define MODE_LT48_RESET     0x20
#define OP_FPGA_WAIT        0x41        /* cc 01 (nCommand high), nn 00, a 0, FinalWait */
#define OP_COMMAND_WAIT     0x81        /* cc 10: the first byte a command */
#define LABTOOL_OP_40       0x40        /* Set LEDs */
#define FPGA_BYTE           0xFF
#define STROBES             255
#define SAMPLES_PER_OP      (STROBES - 1)
#define OP_OUT_SIZE         5           /* opcode, seq, PacketLength 2, StrobeCount, the byte */
#define OP_REPLY_SIZE       4           /* ReturnCode, seq, PacketLength 1, StrobeCount */
#define RESET_TIMEOUT_MS    5000        /* LT48_RESET: up to 3 attempts of ~0.5 s */
#define PACKET_TIMEOUT_MS   5000

static BYTE seq;                        /* the next SequenceNumber */

/* Sends one packet and checks each 2- or 4-byte reply: ReturnCode 0 and the
   SequenceNumbers in order. Returns 1, or 0 after printing the problem. */
static int send(HANDLE h, const BYTE *out, DWORD outlen, DWORD expect, BYTE first_seq,
                DWORD timeout_ms, const char *what)
{
    BYTE reply[USB2LPT_MAX_PACKET];
    DWORD got = 0, i, step = expect > 2 ? OP_REPLY_SIZE : 2;
    int r = usb2lpt_transact(h, out, outlen, reply, &got, timeout_ms);
    if (r != 1) {
        printf("RESULT FAIL %s: %s\n", what, r == 0 ? "no reply" : "transfer failed");
        return 0;
    }
    if (got != expect) {
        printf("RESULT FAIL %s: %lu reply bytes, expected %lu (first: %02X %02X)\n", what,
               (unsigned long)got, (unsigned long)expect, reply[0], got > 1 ? reply[1] : 0);
        return 0;
    }
    for (i = 0; i < got; i += step) {
        if (reply[i] != 0 || reply[i + 1] != (BYTE)(first_seq + i / step)) {
            printf("RESULT FAIL %s: ReturnCode %02X, SequenceNumber %02X (expected %02X)\n", what,
                   reply[i], reply[i + 1], (BYTE)(first_seq + i / step));
            return 0;
        }
        if (step == OP_REPLY_SIZE && reply[i + 3] == 0) {
            printf("RESULT FAIL %s: no strobes made\n", what);
            return 0;
        }
    }
    return 1;
}

static int change_mode(HANDLE h, BYTE flags, DWORD timeout_ms, const char *what)
{
    BYTE out[4];
    out[0] = OP_CHANGE_MODE; out[1] = seq; out[2] = flags; out[3] = 0;
    if (!send(h, out, sizeof out, 2, seq, timeout_ms, what)) return 0;
    seq++;
    return 1;
}

static int read_counts(HANDLE h, DWORD *samples, DWORD *high)
{
    BYTE b[8];
    if (!usb2lpt_xram_read(h, BUSY_PROBE, b, sizeof b)) return 0;
    *samples = b[0] | (DWORD)b[1] << 8 | (DWORD)b[2] << 16 | (DWORD)b[3] << 24;
    *high = b[4] | (DWORD)b[5] << 8 | (DWORD)b[6] << 16 | (DWORD)b[7] << 24;
    return 1;
}

int main(int argc, char **argv)
{
    static U48Extension ext;
    static U48StockImage stock;
    Usb2lptAdapter adapters[8];
    const char *hex_path = NULL;
    int index = -1, reset = 1, led = -1, found, chosen, known_build, i, packet, ops_per_packet;
    DWORD wanted = 100000, samples = 0, high = 0, ops = 0, t0;
    unsigned differences = 0;
    BYTE out[USB2LPT_MAX_PACKET], zero[8] = { 0 };
    char why[512];
    HANDLE h;
    int ok = 0;

    usb2lpt_accept_hwids_from_environment();
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--samples") && i + 1 < argc)
            wanted = (DWORD)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--no-reset"))
            reset = 0;
        else if (!strcmp(argv[i], "--led") && i + 1 < argc)
            led = (int)strtoul(argv[++i], NULL, 16) & 0xFF;
        else if (!strcmp(argv[i], "--index") && i + 1 < argc)
            index = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--accept-hwid") && i + 1 < argc)
            usb2lpt_accept_hwid(argv[++i]);
        else if (!strcmp(argv[i], "--force-firmware"))
            usb2lpt_force_firmware();
        else if (argv[i][0] != '-' && !hex_path)
            hex_path = argv[i];
        else
            hex_path = NULL, i = argc + 1;
    }
    if (!hex_path || i > argc || wanted == 0) {
        fprintf(stderr, "usage: %s [--samples N] [--no-reset] [--led HEX] [--index K] [--accept-hwid ID]\n"
                        "       [--force-firmware] HEXFILE (a SET_BUSY_PROBE build)\n", argv[0]);
        return 2;
    }
    if (!u48_ext_read_file(&ext, hex_path, why, sizeof why)) {
        printf("RESULT FAIL %s\n", why);
        return 1;
    }

    found = usb2lpt_find_adapters(adapters, 8);
    chosen = usb2lpt_choose_adapter(adapters, found, index);
    if (chosen < 0) return 1;
    h = usb2lpt_open(&adapters[chosen]);
    if (h == INVALID_HANDLE_VALUE) {
        printf("RESULT FAIL opening adapter %d: Win32 error %lu\n", chosen, (unsigned long)GetLastError());
        return 1;
    }
    known_build = usb2lpt_check_firmware(h);
    if (!known_build) goto done;
    /* The stock firmware must be intact before code is put next to it */
    if (u48_stock_read_eeprom(h, &stock, why, sizeof why)
        && u48_stock_compare(h, &stock, known_build == 1, &differences, why, sizeof why) == 0
        && known_build == 1) {
        printf("RESULT FAIL %s: unplug the adapter and plug it in again\n", why);
        goto done;
    }
    if (!u48_ext_matches(h, &ext) && !u48_ext_load(h, &ext, why, sizeof why)) {
        printf("RESULT FAIL loading %s: %s\n", hex_path, why);
        goto done;
    }
    /* A known state: out of the mode, then in it with the Driver Board on */
    if (!u48_ext_leave_mode(h, NULL)) {
        printf("RESULT FAIL the extension did not leave USB2LT48_MODE\n");
        goto done;
    }
    seq = 0;
    if (!change_mode(h, MODE_USB2LT48 | MODE_DRIVER_POWER | (reset ? MODE_LT48_RESET : 0),
                     RESET_TIMEOUT_MS, "entering the pin mode"))
        goto done;
    if (!usb2lpt_xram_write(h, BUSY_PROBE, zero, sizeof zero)) {
        usb2lpt_report_error(h, "Clearing the counts");
        goto leave;
    }

    packet = usb2lpt_packet_size(h);
    ops_per_packet = packet / OP_OUT_SIZE;
    t0 = GetTickCount();
    while (ops * SAMPLES_PER_OP < wanted) {
        int n = 0;
        BYTE first = seq;
        while (n < ops_per_packet && (ops + n) * SAMPLES_PER_OP < wanted) {
            BYTE *p = out + n * OP_OUT_SIZE;
            p[0] = OP_FPGA_WAIT; p[1] = seq++; p[2] = 2; p[3] = STROBES; p[4] = FPGA_BYTE;
            n++;
        }
        if (!send(h, out, (DWORD)n * OP_OUT_SIZE, (DWORD)n * OP_REPLY_SIZE, first,
                  PACKET_TIMEOUT_MS, "FPGA bytes"))
            goto leave;
        ops += n;
    }
    if (!read_counts(h, &samples, &high)) {
        usb2lpt_report_error(h, "Reading the counts");
        goto leave;
    }
    if (samples != ops * SAMPLES_PER_OP) {
        printf("RESULT FAIL samples=%lu, expected %lu: %s\n", (unsigned long)samples,
               (unsigned long)(ops * SAMPLES_PER_OP),
               samples ? "some strobes were not sampled" : "not a SET_BUSY_PROBE build?");
        goto leave;
    }
    printf("RESULT PASS samples=%lu high=%lu fraction=%.6f strobes=%lu ms=%lu\n",
           (unsigned long)samples, (unsigned long)high, (double)high / samples,
           (unsigned long)(ops * STROBES), (unsigned long)(GetTickCount() - t0));
    ok = 1;

leave:
    if (led >= 0) {
        BYTE first = seq;
        out[0] = OP_COMMAND_WAIT; out[1] = seq++; out[2] = 3; out[3] = 2;
        out[4] = LABTOOL_OP_40; out[5] = (BYTE)led;
        if (!send(h, out, 6, OP_REPLY_SIZE, first, PACKET_TIMEOUT_MS, "setting the LEDs")) ok = 0;
    }
    if (!change_mode(h, 0, PACKET_TIMEOUT_MS, "leaving the pin mode")) {
        u48_ext_leave_mode(h, NULL);
        ok = 0;
    }
done:
    CloseHandle(h);
    return ok ? 0 : 1;
}
