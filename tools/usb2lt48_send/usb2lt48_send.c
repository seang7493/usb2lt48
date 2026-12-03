/*
 * usb2lt48_send - send packets to a USB2LPT 1.7 (FX2) adapter and print the
 * replies. A tool for bringing up the extension and the LT48 by hand.
 *
 * Usage:
 *   usb2lt48_send [options] PACKET [, PACKET ...]
 *     PACKET            hex bytes, as separate arguments or run together
 *                       ("31 01 03 00" or "31010300"); a "," argument (or a
 *                       trailing comma) starts the next packet
 *     --index K         use the K-th adapter listed (default: first supported one)
 *     --accept-hwid ID  also accept this hardware ID (may be repeated)
 *     --timeout MS      how long to wait for each reply (default 2000)
 *
 * Each packet is sent on its own and its reply awaited before the next one
 * is sent. A packet that produces no reply (for example operations with
 * the wrong a bit, or only stock writes) shows as "no reply" after the
 * timeout; the pending read is then finished with AbortPipe.
 *
 * In USB2LT48_MODE the SequenceNumbers (the second byte of every operation)
 * must count up from the request that entered the mode, and start again at
 * 0 after an error reply (else SEQUENCE_ERROR, 0B). ChangeOperatingMode with
 * RECOVERY_RESYNC is accepted with any number.
 *
 * The extension must be loaded (tools\usb2lt48_load): without it the stock
 * firmware discards opcodes from 21h up and nothing comes back.
 *
 * Build (32- or 64-bit; Windows XP and later):
 *   cl /W4 /O2 /I tools\common tools\usb2lt48_send\usb2lt48_send.c tools\common\usb2lpt_dev.c
 */
#include "usb2lpt_dev.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define MAX_PACKETS 64

typedef struct {
    BYTE bytes[USB2LPT_MAX_PACKET];
    DWORD len;
} Packet;

static Packet packets[MAX_PACKETS];
static int packet_count;

/* Adds the hex digits of arg to the current packet; a ',' ends it.
   Returns 0 after printing the problem. */
static int add_hex(const char *arg)
{
    const char *p = arg;
    while (*p) {
        int hi, lo;
        if (*p == ',' ) {
            if (packet_count >= MAX_PACKETS) break;
            if (packets[packet_count].len) packet_count++;
            p++;
            continue;
        }
        if (isspace((unsigned char)*p)) { p++; continue; }
        if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1])) {
            fprintf(stderr, "\"%s\": expected pairs of hex digits\n", arg);
            return 0;
        }
        if (packet_count >= MAX_PACKETS) {
            fprintf(stderr, "At most %d packets\n", MAX_PACKETS);
            return 0;
        }
        if (packets[packet_count].len >= USB2LPT_MAX_PACKET) {
            fprintf(stderr, "A packet holds at most %d bytes\n", USB2LPT_MAX_PACKET);
            return 0;
        }
        hi = isdigit((unsigned char)p[0]) ? p[0] - '0' : (toupper((unsigned char)p[0]) - 'A' + 10);
        lo = isdigit((unsigned char)p[1]) ? p[1] - '0' : (toupper((unsigned char)p[1]) - 'A' + 10);
        packets[packet_count].bytes[packets[packet_count].len++] = (BYTE)(hi << 4 | lo);
        p += 2;
    }
    return 1;
}

static void print_bytes(const char *prefix, const BYTE *b, DWORD n)
{
    DWORD i;
    printf("%s", prefix);
    for (i = 0; i < n; i++) {
        if (i && i % 24 == 0) printf("\n%*s", (int)strlen(prefix), "");
        printf("%02X ", b[i]);
    }
}

int main(int argc, char **argv)
{
    Usb2lptAdapter adapters[8];
    int index = -1, found, chosen, i;
    DWORD timeout_ms = 2000;
    BYTE v[3], hook[2];
    HANDLE h;

    usb2lpt_accept_hwids_from_environment();
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--index") && i + 1 < argc)
            index = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--accept-hwid") && i + 1 < argc)
            usb2lpt_accept_hwid(argv[++i]);
        else if (!strcmp(argv[i], "--timeout") && i + 1 < argc)
            timeout_ms = (DWORD)strtoul(argv[++i], NULL, 10);
        else if (argv[i][0] == '-' && argv[i][1] == '-') {
            fprintf(stderr, "usage: %s [--index K] [--accept-hwid ID] [--timeout MS] PACKET [, PACKET ...]\n",
                    argv[0]);
            return 2;
        } else if (!add_hex(argv[i]))
            return 2;
    }
    if (packet_count < MAX_PACKETS && packets[packet_count].len) packet_count++;
    if (packet_count == 0) {
        fprintf(stderr, "No packet given\n");
        return 2;
    }

    found = usb2lpt_find_adapters(adapters, 8);
    chosen = usb2lpt_choose_adapter(adapters, found, index);
    if (chosen < 0) return 1;
    h = usb2lpt_open(&adapters[chosen]);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Opening adapter %d failed: Win32 error %lu\n", chosen, (unsigned long)GetLastError());
        return 1;
    }
    if (!usb2lpt_check_firmware(h)) { CloseHandle(h); return 1; }
    if (usb2lpt_xram_read(h, 0x0008, v, sizeof v) && usb2lpt_xram_read(h, 0x002F, hook, sizeof hook)) {
        if ((BYTE)(v[0] ^ 0xA5) == v[2] && !(hook[0] == 0xD3 && hook[1] == 0x22))
            printf("Extension version %u.%u is loaded.\n", v[1], v[0]);
        else
            printf("No extension is loaded: opcodes from 21h up will get no reply.\n");
    }

    for (i = 0; i < packet_count; i++) {
        BYTE reply[USB2LPT_MAX_PACKET];
        DWORD got = 0, ms;
        LARGE_INTEGER freq, t0, t1;
        int r;

        print_bytes("> ", packets[i].bytes, packets[i].len);
        printf("\n");
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&t0);
        r = usb2lpt_transact(h, packets[i].bytes, packets[i].len, reply, &got, timeout_ms);
        QueryPerformanceCounter(&t1);
        ms = (DWORD)((t1.QuadPart - t0.QuadPart) * 1000 / freq.QuadPart);
        if (r == 1) {
            print_bytes("< ", reply, got);
            printf(" (%lu bytes, %lu ms)\n", (unsigned long)got, (unsigned long)ms);
        } else if (r == 0) {
            printf("< no reply within %lu ms\n", (unsigned long)timeout_ms);
        } else {
            usb2lpt_report_error(h, "Sending the packet");
            CloseHandle(h);
            return 1;
        }
    }
    CloseHandle(h);
    return 0;
}
