/*
 * usb2lt48_load.c (Linux) - load the USB2LT48 firmware extension into a
 * USB2LPT 1.7 (FX2) adapter through libusb, and check that it answers.
 * The Linux counterpart of tools/usb2lt48_load: the same steps, the same
 * loading code (tools/common/u48_ext.c) and the same self-test
 * (tools/common/u48_selftest.h).
 *
 * Usage (from the repository root):
 *   usb2lt48_load [--force-firmware] [--no-test | --test-only | --unload] [HEXFILE]
 *     HEXFILE           the assembled extension (default build/usb2lt48.hex)
 *     --no-test         load only, skip the self-test
 *     --test-only       do not load; only run the self-test
 *     --unload          leave USB2LT48_MODE and put the stock hooks back
 *     --force-firmware  load even on an unknown stock firmware
 *                       (also: USB2LT48_FORCE_FIRMWARE=1)
 *   USB2LT48_ACCEPT_HWID=id;id   extra accepted hardware IDs
 *
 * Steps: find the adapter and check the stock firmware's fingerprint, and
 * its RAM against the boot EEPROM; make a loaded extension leave
 * USB2LT48_MODE (it may be powering the Driver Board) and unhook it; write
 * the code, the version block, the hooks (the opcode hook last); read it
 * all back; run the self-test and the damage test. Nothing is flashed:
 * unplugging the adapter restores the stock firmware. The tests do not
 * power the Driver Board, so nothing reaches the LT48.
 *
 * Build (Ubuntu: build-essential, pkg-config, libusb-1.0-0-dev):
 *   gcc -Wall -Wextra -O2 -I tools/linux -I tools/common -o usb2lt48_load \
 *       tools/linux/usb2lt48_load.c tools/linux/usb2lpt_dev_linux.c \
 *       tools/common/u48_ext.c $(pkg-config --cflags --libs libusb-1.0)
 * Exit code: 0 done, 1 failed, 2 usage.
 */
#include "usb2lpt_dev_linux.h"
#include "u48_ext.h"
#include "u48_selftest.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static U48Extension ext;                /* the image to load */

/* now_ms - monotonic time in milliseconds. */
static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* ---------------------------------------------------------------------------
 * self_test - every case of u48_selftest_cases, as the Windows loader.
 * Out: 1 if all passed (a missing reply ends the run).
 * ------------------------------------------------------------------------ */
static int self_test(HANDLE h)
{
    int failures = 0, thrown = usb2lpt_drain(h), packet = usb2lpt_packet_size(h);

    if (thrown) printf("Threw away %d stale repl%s\n", thrown, thrown == 1 ? "y" : "ies");
    printf("Self-test (USB %s speed):\n", packet == 512 ? "high" : "full");
    for (size_t t = 0; t < U48_SELFTEST_COUNT; t++) {
        const U48SelfTestCase *c = &u48_selftest_cases[t];
        BYTE reply[USB2LPT_MAX_PACKET];
        BYTE out_buf[U48_SELFTEST_MAX_PACKET], expect_buf[U48_SELFTEST_MAX_PACKET];
        const BYTE *out = c->out, *expect = c->expect;
        unsigned outlen = c->outlen, expectlen = c->expectlen;
        DWORD got = 0;
        double t0, ms;
        int ok, r;

        if (c->full_packet) {
            u48_selftest_full_packet(packet == 64 ? 64 : 512, out_buf, &outlen, expect_buf, &expectlen);
            out = out_buf;
            expect = expect_buf;
        }
        t0 = now_ms();
        r = usb2lpt_transact(h, out, outlen, reply, &got, 1000 + c->max_ms);
        ms = now_ms() - t0;
        ok = r == 1 && got == expectlen;
        for (DWORD i = 0; ok && i < got; i++)
            if (reply[i] != expect[i] && !(c->last_byte_any && i == got - 1))
                ok = 0;
        if (c->max_ms && (ms < c->min_ms || ms > c->max_ms))
            ok = 0;
        printf("  %-52s %s", c->what, ok ? "OK" : "FAILED");
        if (c->max_ms)
            printf("  (%.1f ms, expected %u..%u)", ms, c->min_ms, c->max_ms);
        if (!ok) {
            if (r == 0) printf("  (no reply)");
            else if (r < 0) printf("  (I/O error)");
            else {
                printf("  got %u bytes:", (unsigned)got);
                for (DWORD i = 0; i < got && i < 16; i++) printf(" %02X", reply[i]);
                printf(", expected %u:", expectlen);
                for (unsigned i = 0; i < expectlen && i < 16; i++) printf(" %02X", expect[i]);
            }
            failures++;
        }
        printf("\n");
        if (r <= 0) break;      /* no point carrying on without replies */
    }
    printf(failures ? "Self-test FAILED\n" : "Self-test passed\n");
    return failures == 0;
}

/* mode_request - one ChangeOperatingMode request; checks the reply. */
static int mode_request(HANDLE h, BYTE seq, BYTE flags, BYTE expected_rc, const char *what)
{
    BYTE out[4], reply[USB2LPT_MAX_PACKET];
    DWORD got = 0;
    int r, ok;
    out[0] = 0x31; out[1] = seq; out[2] = flags; out[3] = 0x00;
    r = usb2lpt_transact(h, out, sizeof out, reply, &got, 1000);
    ok = r == 1 && got == 2 && reply[0] == expected_rc && reply[1] == seq;
    printf("  %-52s %s", what, ok ? "OK" : "FAILED");
    if (!ok && r == 1) printf("  got %u bytes: %02X %02X", (unsigned)got, reply[0], reply[1]);
    else if (!ok) printf("  (%s)", r == 0 ? "no reply" : "I/O error");
    printf("\n");
    return ok;
}

/* ---------------------------------------------------------------------------
 * damage_test - CHECK_EXTENSION against a damaged extension: one bit of the
 * stored CRC (the last byte of the code, never executed) is flipped in RAM,
 * then put back. Outside USB2LT48_MODE, so nothing is driven.
 * ------------------------------------------------------------------------ */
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

/* leave_mode - make a loaded extension leave USB2LT48_MODE, saying so. */
static int leave_mode(HANDLE h)
{
    int thrown = 0, ok = u48_ext_leave_mode(h, &thrown);
    if (thrown) printf("Threw away %d stale repl%s\n", thrown, thrown == 1 ? "y" : "ies");
    printf(ok ? "The loaded extension left USB2LT48_MODE.\n" : "Leaving USB2LT48_MODE failed: no reply.\n");
    return ok;
}

/* ---------------------------------------------------------------------------
 * check_stock - the stock firmware in RAM against the boot EEPROM. With
 * self_test, a byte of the EEPROM copy (in the PC) is then changed to show
 * that the comparison notices it. Returns 0 only if a known build differs:
 * the adapter must be unplugged.
 * ------------------------------------------------------------------------ */
static int check_stock(HANDLE h, int known_build, int self_test)
{
    static U48StockImage stock;
    char why[300];
    unsigned differences = 0, a;
    double t0 = now_ms(), t1;
    int r;
    if (!u48_stock_read_eeprom(h, &stock, why, sizeof why)) {
        printf("Stock firmware not checked: %s\n", why);
        return 1;
    }
    t1 = now_ms();
    r = u48_stock_compare(h, &stock, known_build, &differences, why, sizeof why);
    if (r == 1)
        printf("Stock firmware in RAM matches the boot EEPROM (%u bytes; EEPROM %.0f ms, compare %.0f ms)\n",
               stock.bytes, t1 - t0, now_ms() - t1);
    else {
        fprintf(stderr, "%s\n", why);
        if (r == 0 && known_build) {
            fprintf(stderr, "The adapter's firmware is damaged. Unplug the adapter and plug it in again.\n");
            return 0;
        }
        return 1;
    }
    if (self_test) {
        for (a = 0x1000; a < U48_EXT_RAM_SIZE - 1 && !stock.present[a]; a++)
            ;
        stock.image[a] ^= 0x01;
        r = u48_stock_compare(h, &stock, known_build, &differences, why, sizeof why);
        stock.image[a] ^= 0x01;
        printf("  one byte changed in the EEPROM copy -> %u difference(s)           %s\n", differences,
               r == 0 && differences == 1 ? "OK" : "FAILED");
        if (!(r == 0 && differences == 1)) return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    const char *hex_path = "build/usb2lt48.hex";
    int do_load = 1, do_test = 1, do_unload = 0, known_build, result = 1;
    unsigned version = 0;
    char why[512];
    HANDLE h;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-test")) do_test = 0;
        else if (!strcmp(argv[i], "--test-only")) do_load = 0;
        else if (!strcmp(argv[i], "--force-firmware")) usb2lpt_force_firmware();
        else if (!strcmp(argv[i], "--unload")) do_unload = 1, do_load = 0, do_test = 0;
        else if (argv[i][0] != '-') hex_path = argv[i];
        else {
            fprintf(stderr, "usage: %s [--force-firmware] [--no-test | --test-only | --unload] [HEXFILE]\n",
                    argv[0]);
            return 2;
        }
    }
    if (do_load && !u48_ext_read_file(&ext, hex_path, why, sizeof why)) {
        fprintf(stderr, "%s\n", why);
        return 1;
    }

    h = usb2lpt_linux_open();
    if (h == NULL) return 1;
    known_build = usb2lpt_check_firmware(h);
    if (!known_build || !check_stock(h, known_build == 1, do_test)) goto done;

    if (u48_ext_loaded(h, &version))
        printf("An extension (version %u.%u) is hooked in.\n", version >> 8, version & 0xFF);
    else
        printf("No extension is hooked in.\n");

    if ((do_unload || do_load) && u48_ext_loaded(h, &version) && version >= 0x0003 && !leave_mode(h)) {
        fprintf(stderr, "The loaded extension did not leave USB2LT48_MODE. Unplug the adapter\n"
                        "(this also switches the Driver Board off) and try again.\n");
        goto done;
    }
    if (do_unload) {
        if (!u48_ext_unhook(h)) {
            fprintf(stderr, "Restoring the stock hooks failed: %s\n", libusb_error_name(-(int)GetLastError()));
            goto done;
        }
        printf("Stock hooks restored.\n");
        result = 0;
        goto done;
    }
    if (do_load) {
        double t0 = now_ms();
        printf("Loading %s\n", hex_path);
        if (!u48_ext_load(h, &ext, why, sizeof why)) {
            fprintf(stderr, "%s\nLoading failed. Unplug and replug the adapter to restore the stock firmware.\n", why);
            goto done;
        }
        u48_ext_loaded(h, &version);
        printf("Loaded and verified: extension version %u.%u (%.0f ms)\n",
               version >> 8, version & 0xFF, now_ms() - t0);
    }
    if (do_test) {
        if (!do_load && !u48_ext_loaded(h, &version)) {
            fprintf(stderr, "No extension is loaded, so there is nothing to test.\n");
            goto done;
        }
        if (!self_test(h)) goto done;
        if (do_load && !damage_test(h)) goto done;   /* needs the HEX file's CRC address */
    }
    result = 0;
done:
    usb2lpt_linux_close(h);
    return result;
}
