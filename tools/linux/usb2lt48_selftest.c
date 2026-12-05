/*
 * usb2lt48_selftest.c - Linux, libusb: the extension's protocol self-test,
 * the same packets and expected replies as `usb2lt48_load --test-only` on
 * Windows (tools/common/u48_selftest.h).
 *
 * The extension must already be in the adapter's RAM (loaded from Windows;
 * it survives usbipd-win's attach, findings). This program loads nothing and
 * writes nothing to RAM. The tests run in loopback; the one pin-mode step
 * leaves the Driver Board unpowered, so nothing reaches the LT48.
 *
 * Build (Ubuntu: build-essential, pkg-config, libusb-1.0-0-dev):
 *   gcc -Wall -Wextra -O2 -I tools/common -o usb2lt48_selftest \
 *       tools/linux/usb2lt48_selftest.c $(pkg-config --cflags --libs libusb-1.0)
 * Exit code: 0 passed, 1 a test failed, 2 setup failed.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <libusb.h>
#include "u48_selftest.h"

#define USB2LPT_VID          0x16C0
#define USB2LPT_PID          0x06B3
#define USB2LPT_INTERFACE    0
#define EP_OUT               0x02
#define EP_IN                0x86

#define REQUEST_TYPE_VENDOR_IN 0xC0
#define REQUEST_XRAM           0xA3
#define XRAM_VERSION           0x0008   /* minor, major, minor ^ A5h */
#define XRAM_OPCODE_HOOK       0x002F   /* stock: SETB C; RET (D3h 22h) */
#define XRAM_USBCS             0xE680
#define USBCS_HSM              0x80

#define TIMEOUT_MS           1000
#define DRAIN_TIMEOUT_MS     100

static int packet_size = 512;

/* now_ms - monotonic time in milliseconds. */
static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* ---------------------------------------------------------------------------
 * xram_read - vendor request A3h IN. Out: 1 if all len bytes came.
 * ------------------------------------------------------------------------ */
static int xram_read(libusb_device_handle *h, unsigned addr, unsigned char *buf, unsigned len)
{
    return libusb_control_transfer(h, REQUEST_TYPE_VENDOR_IN, REQUEST_XRAM, (uint16_t)addr, 0,
                                   buf, (uint16_t)len, TIMEOUT_MS) == (int)len;
}

/* ---------------------------------------------------------------------------
 * transact - one packet out, one reply packet in (an IN of one packet).
 * In: out[outlen], timeout for the reply. Out: reply, *got.
 * Returns 1 ok, 0 no reply within the timeout, -1 error (message printed).
 * ------------------------------------------------------------------------ */
static int transact(libusb_device_handle *h, const unsigned char *out, unsigned outlen,
                    unsigned char *reply, int *got, unsigned timeout_ms)
{
    int sent = 0, rc;
    *got = 0;
    rc = libusb_bulk_transfer(h, EP_OUT, (unsigned char *)out, (int)outlen, &sent, TIMEOUT_MS);
    if (rc != 0 || sent != (int)outlen) {
        fprintf(stderr, "bulk OUT: %s\n", libusb_error_name(rc));
        return -1;
    }
    rc = libusb_bulk_transfer(h, EP_IN, reply, packet_size, got, timeout_ms);
    if (rc == LIBUSB_ERROR_TIMEOUT) return 0;
    if (rc != 0) {
        fprintf(stderr, "bulk IN: %s\n", libusb_error_name(rc));
        return -1;
    }
    return 1;
}

/* drain - throw away replies still queued in the FX2. Returns how many. */
static int drain(libusb_device_handle *h)
{
    unsigned char buf[U48_SELFTEST_MAX_PACKET];
    int got, count = 0;
    while (libusb_bulk_transfer(h, EP_IN, buf, packet_size, &got, DRAIN_TIMEOUT_MS) == 0)
        count++;
    return count;
}

/* ---------------------------------------------------------------------------
 * self_test - run every case of u48_selftest_cases, as the Windows loader
 * does. Out: the number of failures (a missing reply ends the run).
 * ------------------------------------------------------------------------ */
static int self_test(libusb_device_handle *h)
{
    int failures = 0;
    for (size_t t = 0; t < U48_SELFTEST_COUNT; t++) {
        const U48SelfTestCase *c = &u48_selftest_cases[t];
        unsigned char reply[U48_SELFTEST_MAX_PACKET];
        unsigned char out_buf[U48_SELFTEST_MAX_PACKET], expect_buf[U48_SELFTEST_MAX_PACKET];
        const unsigned char *out = c->out, *expect = c->expect;
        unsigned outlen = c->outlen, expectlen = c->expectlen;
        double t0, ms;
        int got, ok, r;

        if (c->full_packet) {
            u48_selftest_full_packet(packet_size, out_buf, &outlen, expect_buf, &expectlen);
            out = out_buf;
            expect = expect_buf;
        }
        t0 = now_ms();
        r = transact(h, out, outlen, reply, &got, TIMEOUT_MS + c->max_ms);
        ms = now_ms() - t0;
        ok = r == 1 && got == (int)expectlen;
        for (int i = 0; ok && i < got; i++)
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
                printf("  got %d bytes:", got);
                for (int i = 0; i < got && i < 16; i++) printf(" %02X", reply[i]);
                printf(", expected %u:", expectlen);
                for (unsigned i = 0; i < expectlen && i < 16; i++) printf(" %02X", expect[i]);
            }
            failures++;
        }
        printf("\n");
        if (r <= 0) break;      /* no point carrying on without replies */
    }
    return failures;
}

int main(void)
{
    libusb_context *ctx = NULL;
    libusb_device_handle *h;
    unsigned char m[0x40], version[3], hook[2], usbcs;
    int rc, result = 2, thrown, failures;

    if (libusb_init_context(&ctx, NULL, 0) != 0) return 2;
    h = libusb_open_device_with_vid_pid(ctx, USB2LPT_VID, USB2LPT_PID);
    if (h == NULL) {
        fprintf(stderr, "No USB2LPT found, or no access to it.\n");
        libusb_exit(ctx);
        return 2;
    }
    rc = libusb_claim_interface(h, USB2LPT_INTERFACE);
    if (rc != 0) {
        fprintf(stderr, "Cannot claim interface 0: %s\n", libusb_error_name(rc));
        goto close;
    }
    if (!xram_read(h, 0x0000, m, sizeof m)
        || !(m[0x00] == 0x02 && m[0x06] == 0x36 && m[0x07] == 0x3F
             && m[0x33] == 0xC2 && m[0x34] == 0xDC && m[0x35] == 0x32)) {
        fprintf(stderr, "Not the USB2LPT2 firmware of 2011-09-22 (or the read failed).\n");
        goto release;
    }
    if (!xram_read(h, XRAM_VERSION, version, sizeof version)
        || !xram_read(h, XRAM_OPCODE_HOOK, hook, sizeof hook)
        || !xram_read(h, XRAM_USBCS, &usbcs, 1))
        goto release;
    if ((unsigned char)(version[0] ^ 0xA5) != version[2] || (hook[0] == 0xD3 && hook[1] == 0x22)) {
        fprintf(stderr, "No extension is loaded. Load it from Windows (usb2lt48_load), then\n"
                        "attach the adapter to Linux again.\n");
        goto release;
    }
    packet_size = (usbcs & USBCS_HSM) ? 512 : 64;
    printf("Extension version %u.%u (the expected replies are for 0.27).\n", version[1], version[0]);

    thrown = drain(h);
    if (thrown) printf("Threw away %d stale repl%s\n", thrown, thrown == 1 ? "y" : "ies");
    printf("Self-test (USB %s speed):\n", packet_size == 512 ? "high" : "full");
    failures = self_test(h);
    printf(failures ? "Self-test FAILED\n" : "Self-test passed\n");
    result = failures ? 1 : 0;

release:
    libusb_release_interface(h, USB2LPT_INTERFACE);
close:
    libusb_close(h);
    libusb_exit(ctx);
    return result;
}
