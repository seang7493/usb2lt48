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
 *     --force-firmware  load even if the stock firmware is not the one USB2LT48
 *                       is built for (also: USB2LT48_FORCE_FIRMWARE=1)
 *
 * What it does (protocol spec section 2, "Extension version"):
 *   1. Find the adapter and check the stock firmware's fingerprint.
 *   2. If an extension is already hooked in, make it leave USB2LT48_MODE
 *      (which powers the Driver Board down and hands the pins back), then
 *      unhook it.
 *   3. Write the code (2800h..), then the version block (0008h..000Ah), the
 *      opcode hook's LJMP (0026h..0028h), the main-loop hook at 0036h, and
 *      patch the opcode hook at 002Fh last, so the firmware never jumps into
 *      code that is only partly written.
 *   4. Read everything back and compare.
 *   5. Send a few test packets and check the replies. They do not power the
 *      Driver Board, so nothing reaches the LT48.
 *
 * Nothing is flashed. Unplugging the adapter restores the stock firmware.
 *
 * Build (32- or 64-bit; Windows XP and later):
 *   cl /W4 /O2 /I tools\common tools\usb2lt48_load\usb2lt48_load.c tools\common\usb2lpt_dev.c tools\common\u48_ext.c
 */
#include "usb2lpt_dev.h"
#include "u48_ext.h"
#include "u48_selftest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The image to load (read with tools/common/u48_ext.c) */
static U48Extension ext;

/* ---- Self-test: the table of packets and replies is in u48_selftest.h --- */

static int self_test(HANDLE h)
{
    size_t t;
    int failures = 0, thrown = usb2lpt_drain(h), packet = usb2lpt_packet_size(h);

    if (thrown) printf("Threw away %d stale repl%s\n", thrown, thrown == 1 ? "y" : "ies");
    printf("Self-test (USB %s speed):\n", packet == 512 ? "high" : "full");
    for (t = 0; t < U48_SELFTEST_COUNT; t++) {
        const U48SelfTestCase *c = &u48_selftest_cases[t];
        BYTE reply[USB2LPT_MAX_PACKET];
        BYTE out_buf[U48_SELFTEST_MAX_PACKET], expect_buf[U48_SELFTEST_MAX_PACKET];
        const BYTE *out = c->out, *expect = c->expect;
        unsigned outlen = c->outlen, expectlen = c->expectlen;
        DWORD got = 0, i, ms;
        LARGE_INTEGER freq, t0, t1;
        int ok, r;

        if (c->full_packet) {
            u48_selftest_full_packet(packet == 64 ? 64 : 512, out_buf, &outlen, expect_buf, &expectlen);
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
    WORD crc_addr = (WORD)(ext.crc_addr + 1);
    BYTE good, bad, back = 0;
    int ok;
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

/* Makes a loaded extension leave USB2LT48_MODE (u48_ext_leave_mode),
   saying what happened. Returns 1 on SUCCESS. */
static int leave_mode(HANDLE h)
{
    int thrown = 0, ok = u48_ext_leave_mode(h, &thrown);
    if (thrown) printf("Threw away %d stale repl%s\n", thrown, thrown == 1 ? "y" : "ies");
    printf(ok ? "The loaded extension left USB2LT48_MODE.\n" : "Leaving USB2LT48_MODE failed: no reply.\n");
    return ok;
}

/* The stock firmware in RAM against the boot EEPROM (u48_stock_*). With
   self_test, a byte of the EEPROM copy is then changed to show that the
   comparison notices it (nothing is written to the adapter). Returns 0 only
   if a known build differs: the adapter must be unplugged. */
static int check_stock(HANDLE h, int known_build, int self_test)
{
    static U48StockImage stock;
    char why[300];
    unsigned differences = 0, a;
    DWORD t0 = GetTickCount(), t1;
    int r;
    if (!u48_stock_read_eeprom(h, &stock, why, sizeof why)) {
        printf("Stock firmware not checked: %s\n", why);
        return 1;
    }
    t1 = GetTickCount();
    r = u48_stock_compare(h, &stock, known_build, &differences, why, sizeof why);
    if (r == 1)
        printf("Stock firmware in RAM matches the boot EEPROM (%u bytes; EEPROM %lu ms, compare %lu ms)\n",
               stock.bytes, (unsigned long)(t1 - t0), (unsigned long)(GetTickCount() - t1));
    else {
        fprintf(stderr, "%s\n", why);
        if (r == 0 && known_build) {
            fprintf(stderr, "The adapter's firmware is damaged. Unplug the adapter and plug it in again.\n");
            return 0;
        }
        return 1;                       /* unknown build, or RAM not read: go on */
    }
    if (self_test) {
        for (a = 0x1000; a < U48_EXT_RAM_SIZE - 1 && !stock.present[a]; a++)
            ;                           /* the first byte of the main code */
        stock.image[a] ^= 0x01;
        r = u48_stock_compare(h, &stock, known_build, &differences, why, sizeof why);
        stock.image[a] ^= 0x01;
        printf("  one byte changed in the EEPROM copy -> %u difference(s)           %s\n", differences,
               r == 0 && differences == 1 ? "OK" : "FAILED");
        if (!(r == 0 && differences == 1)) return 0;
    }
    return 1;
}

/* ---- main -------------------------------------------------------------------- */
int main(int argc, char **argv)
{
    Usb2lptAdapter adapters[8];
    const char *hex_path = "build\\usb2lt48.hex";
    int index = -1, do_load = 1, do_test = 1, do_unload = 0, found, chosen, i, known_build;
    unsigned version = 0;
    char why[512];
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
        else if (!strcmp(argv[i], "--force-firmware"))
            usb2lpt_force_firmware();
        else if (!strcmp(argv[i], "--unload"))
            do_unload = 1, do_load = 0, do_test = 0;
        else if (argv[i][0] != '-')
            hex_path = argv[i];
        else {
            fprintf(stderr, "usage: %s [--index K] [--accept-hwid ID] [--force-firmware] [--no-test | --test-only | --unload] [HEXFILE]\n",
                    argv[0]);
            return 2;
        }
    }

    if (do_load && !u48_ext_read_file(&ext, hex_path, why, sizeof why)) {
        fprintf(stderr, "%s\n", why);
        return 1;
    }

    found = usb2lpt_find_adapters(adapters, 8);
    chosen = usb2lpt_choose_adapter(adapters, found, index);
    if (chosen < 0) return 1;
    h = usb2lpt_open(&adapters[chosen]);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Opening adapter %d failed: Win32 error %lu\n", chosen, (unsigned long)GetLastError());
        return 1;
    }
    known_build = usb2lpt_check_firmware(h);
    if (!known_build) { CloseHandle(h); return 1; }
    if (!check_stock(h, known_build == 1, do_test)) { CloseHandle(h); return 1; }

    if (u48_ext_loaded(h, &version))
        printf("An extension (version %u.%u) is hooked in.\n", version >> 8, version & 0xFF);
    else
        printf("No extension is hooked in.\n");

    /* A loaded extension may be powering the Driver Board: make it leave
       USB2LT48_MODE first (from version 0.3 on, ChangeOperatingMode
       "leave" with RECOVERY_RESYNC is accepted whatever the opcode "a" bit). */
    if ((do_unload || do_load) && u48_ext_loaded(h, &version) && version >= 0x0003 && !leave_mode(h)) {
        fprintf(stderr, "The loaded extension did not leave USB2LT48_MODE. Unplug the adapter\n"
                        "(this also switches the Driver Board off) and try again.\n");
        CloseHandle(h);
        return 1;
    }
    if (do_unload) {
        if (!u48_ext_unhook(h)) {
            usb2lpt_report_error(h, "Restoring the stock hooks");
            CloseHandle(h);
            return 1;
        }
        printf("Stock hooks restored.\n");
        CloseHandle(h);
        return 0;
    }

    if (do_load) {
        printf("Loading %s\n", hex_path);
        if (!u48_ext_load(h, &ext, why, sizeof why)) {
            fprintf(stderr, "%s\nLoading failed. Unplug and replug the adapter to restore the stock firmware.\n", why);
            CloseHandle(h);
            return 1;
        }
        u48_ext_loaded(h, &version);
        printf("Loaded and verified: extension version %u.%u\n", version >> 8, version & 0xFF);
    }

    if (do_test) {
        if (!do_load && !u48_ext_loaded(h, &version)) {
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
