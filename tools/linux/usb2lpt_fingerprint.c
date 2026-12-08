/*
 * usb2lpt_fingerprint.c - Linux, libusb: find the USB2LPT adapter, check the
 * stock firmware's fingerprint in its RAM, and say which USB speed it runs
 * at and whether the USB2LT48 extension is loaded.
 *
 * A first step towards the LT48 server on Linux (docs/notes/broader-platform-
 * support.md, option 3). Reads only: every request here is a vendor request
 * A3h IN (XRAM read); nothing is written and nothing goes to the bulk pipes.
 * The requests are described in docs/notes/usb2lpt-findings.md, "On the
 * wire: the USB requests behind each IOCTL".
 *
 * Build (Ubuntu: build-essential, pkg-config, libusb-1.0-0-dev):
 *   gcc -Wall -Wextra -O2 -o usb2lpt_fingerprint usb2lpt_fingerprint.c \
 *       $(pkg-config --cflags --libs libusb-1.0)
 *
 * Run: ./usb2lpt_fingerprint [--force-firmware]
 *   USB2LT48_ACCEPT_HWID=id;id   extra accepted hardware IDs, as on Windows
 *   USB2LT48_FORCE_FIRMWARE=1    report an unknown firmware but exit 0
 *
 * Exit code: 0 the firmware matches (or forced), 1 not, 2 usage or no
 * usable adapter.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <libusb.h>

#define USB2LPT_VID          0x16C0
#define USB2LPT_PID          0x06B3
#define USB2LPT_INTERFACE    0          /* vendor interface: bulk 02h OUT, 86h IN */

#define REQUEST_TYPE_VENDOR_IN 0xC0     /* vendor, device, device to host */
#define REQUEST_XRAM           0xA3     /* stock firmware: XRAM read/write, wValue = address */
#define REQUEST_TIMEOUT_MS     1000

#define XRAM_FINGERPRINT     0x0000     /* 40h bytes from here */
#define FINGERPRINT_LEN      0x40
#define XRAM_VERSION         0x0008     /* extension version block: minor, major, minor ^ A5h */
#define XRAM_OPCODE_HOOK     0x002F     /* stock: SETB C; RET (D3h 22h) */
#define XRAM_USBCS           0xE680     /* FX2 register USBCS */
#define USBCS_HSM            0x80       /* 1 = connected at high speed */

#define HWID_LEN             64
#define MAX_EXTRA_HWIDS      16

/* The FX2 (CY7C68013A) USB2LPT, interface 0: the same strings the Windows
   tools accept (tools/common/usb2lpt_dev.c). Whole strings, ignoring case. */
static const char *const accepted_hwids[] = {
    "USB\\VID_16C0&PID_06B3&REV_4620&MI_00",
    "USB\\VID_16C0&PID_06B3&REV_4621&MI_00",
};

static char extra_store[1024];
static const char *extra_hwids[MAX_EXTRA_HWIDS];
static int extra_count;

/* ---------------------------------------------------------------------------
 * read_extra_hwids - extra accepted hardware IDs from USB2LT48_ACCEPT_HWID,
 * separated by ';', blanks around each one removed.
 * In: environment. Out: extra_hwids[], extra_count.
 * ------------------------------------------------------------------------ */
static void read_extra_hwids(void)
{
    const char *env = getenv("USB2LT48_ACCEPT_HWID");
    char *p, *id;
    if (env == NULL || strlen(env) >= sizeof extra_store) return;
    strcpy(extra_store, env);
    for (p = extra_store; (id = strsep(&p, ";")) != NULL; ) {
        char *end;
        while (*id == ' ' || *id == '\t') id++;
        end = id + strlen(id);
        while (end > id && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
        if (*id && extra_count < MAX_EXTRA_HWIDS) extra_hwids[extra_count++] = id;
    }
}

/* ---------------------------------------------------------------------------
 * is_accepted - is one of the interface's hardware IDs accepted?
 * In: ids[count], the IDs as Windows would list them.
 * Out: the accepted ID, or NULL.
 * ------------------------------------------------------------------------ */
static const char *is_accepted(char ids[][HWID_LEN], int count)
{
    for (int i = 0; i < count; i++) {
        for (size_t k = 0; k < sizeof accepted_hwids / sizeof accepted_hwids[0]; k++)
            if (strcasecmp(ids[i], accepted_hwids[k]) == 0) return ids[i];
        for (int e = 0; e < extra_count; e++)
            if (strcasecmp(ids[i], extra_hwids[e]) == 0) return ids[i];
    }
    return NULL;
}

/* ---------------------------------------------------------------------------
 * xram_read - read the adapter's RAM or FX2 registers (vendor request A3h).
 * In: handle, address, length (at most 1000h, the firmware's limit).
 * Out: buf filled; 1 if all bytes came, 0 otherwise (message printed).
 * ------------------------------------------------------------------------ */
static int xram_read(libusb_device_handle *h, unsigned addr, unsigned char *buf, unsigned len)
{
    int rc = libusb_control_transfer(h, REQUEST_TYPE_VENDOR_IN, REQUEST_XRAM,
                                     (uint16_t)addr, 0, buf, (uint16_t)len,
                                     REQUEST_TIMEOUT_MS);
    if (rc == (int)len) return 1;
    if (rc < 0)
        fprintf(stderr, "XRAM read at %04Xh failed: %s\n", addr, libusb_error_name(rc));
    else
        fprintf(stderr, "XRAM read at %04Xh: %d of %u bytes\n", addr, rc, len);
    return 0;
}

/* ---------------------------------------------------------------------------
 * check_firmware - the stock USB2LPT2 firmware of 2011-09-22, by the same
 * bytes as usb2lpt_check_firmware on Windows.
 * In: m = the first 40h bytes of RAM. Out: 1 if it matches; else prints
 * what was found and returns 0.
 * ------------------------------------------------------------------------ */
static int check_firmware(const unsigned char *m)
{
    unsigned date = m[0x06] | (m[0x07] << 8);       /* FAT date, if it is one */
    if (m[0x00] == 0x02                                         /* LJMP to main */
        && m[0x06] == 0x36 && m[0x07] == 0x3F                   /* date 2011-09-22 */
        && m[0x33] == 0xC2 && m[0x34] == 0xDC && m[0x35] == 0x32) /* RESUME interrupt routine */
        return 1;
    fprintf(stderr,
        "Not the USB2LPT2 FX2 firmware of 2011-09-22. Found: %02X at 0000h, %02X %02X at\n"
        "0006h (as a date %04u-%02u-%02u), %02X %02X %02X at 0033h.\n",
        m[0x00], m[0x06], m[0x07], 1980 + (date >> 9), (date >> 5) & 15, date & 31,
        m[0x33], m[0x34], m[0x35]);
    return 0;
}

/* ---------------------------------------------------------------------------
 * report_adapter - check one opened adapter and print the results.
 * In: handle (interface 0 claimed), force = accept any firmware.
 * Out: 0 firmware matches or forced, 1 not, 2 a request failed.
 * ------------------------------------------------------------------------ */
static int report_adapter(libusb_device_handle *h, int force)
{
    unsigned char m[FINGERPRINT_LEN], version[3], hook[2], usbcs;
    unsigned date;
    int ok;

    if (!xram_read(h, XRAM_FINGERPRINT, m, sizeof m)) return 2;
    ok = check_firmware(m);
    if (ok) {
        date = m[0x06] | (m[0x07] << 8);
        printf("Firmware: USB2LPT2 of %04u-%02u-%02u, fingerprint matches.\n",
               1980 + (date >> 9), (date >> 5) & 15, date & 31);
    } else if (force) {
        printf("Firmware unknown; forced, going on.\n");
    } else {
        return 1;
    }

    if (!xram_read(h, XRAM_USBCS, &usbcs, 1)) return 2;
    printf("USBCS = %02Xh: the FX2 says %s speed.\n", usbcs,
           (usbcs & USBCS_HSM) ? "high" : "full");

    if (!xram_read(h, XRAM_VERSION, version, sizeof version)
        || !xram_read(h, XRAM_OPCODE_HOOK, hook, sizeof hook)) return 2;
    if ((unsigned char)(version[0] ^ 0xA5) == version[2] && !(hook[0] == 0xD3 && hook[1] == 0x22))
        printf("Extension version %u.%u is loaded.\n", version[1], version[0]);
    else
        printf("No extension is loaded (opcode hook %02X %02X).\n", hook[0], hook[1]);
    return 0;
}

/* ---------------------------------------------------------------------------
 * speed_name - libusb's speed as text.
 * ------------------------------------------------------------------------ */
static const char *speed_name(int speed)
{
    switch (speed) {
    case LIBUSB_SPEED_FULL: return "full";
    case LIBUSB_SPEED_HIGH: return "high";
    default:                return "other";
    }
}

int main(int argc, char **argv)
{
    libusb_context *ctx = NULL;
    libusb_device **list = NULL;
    ssize_t n;
    int force = 0, result = 2, seen = 0;
    const char *env;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--force-firmware") == 0) force = 1;
        else {
            fprintf(stderr, "usage: %s [--force-firmware]\n", argv[0]);
            return 2;
        }
    }
    env = getenv("USB2LT48_FORCE_FIRMWARE");
    if (env != NULL && *env && strcmp(env, "0") != 0) force = 1;
    read_extra_hwids();

    if (libusb_init_context(&ctx, NULL, 0) != 0) {
        fprintf(stderr, "libusb_init_context failed\n");
        return 2;
    }
    n = libusb_get_device_list(ctx, &list);
    for (ssize_t d = 0; d < n && result == 2; d++) {
        libusb_device *dev = list[d];
        struct libusb_device_descriptor dd;
        char ids[2][HWID_LEN];
        const char *accepted;
        libusb_device_handle *h;
        int rc;

        if (libusb_get_device_descriptor(dev, &dd) != 0) continue;
        if (dd.idVendor != USB2LPT_VID || dd.idProduct != USB2LPT_PID) continue;
        seen++;

        /* The interface's hardware IDs, built as Windows builds them. */
        snprintf(ids[0], HWID_LEN, "USB\\VID_%04X&PID_%04X&REV_%04X&MI_%02X",
                 dd.idVendor, dd.idProduct, dd.bcdDevice, USB2LPT_INTERFACE);
        snprintf(ids[1], HWID_LEN, "USB\\VID_%04X&PID_%04X&MI_%02X",
                 dd.idVendor, dd.idProduct, USB2LPT_INTERFACE);
        printf("Adapter on bus %u, device %u, %s speed: %s\n",
               libusb_get_bus_number(dev), libusb_get_device_address(dev),
               speed_name(libusb_get_device_speed(dev)), ids[0]);
        accepted = is_accepted(ids, 2);
        if (accepted == NULL) {
            printf("  Hardware ID not accepted (USB2LT48_ACCEPT_HWID adds one); skipped.\n");
            continue;
        }

        rc = libusb_open(dev, &h);
        if (rc != 0) {
            printf("  Cannot open it: %s (a udev rule for the user? see the findings)\n",
                   libusb_error_name(rc));
            continue;
        }
        rc = libusb_claim_interface(h, USB2LPT_INTERFACE);
        if (rc != 0) {
            printf("  Cannot claim interface %d: %s (another program has it?)\n",
                   USB2LPT_INTERFACE, libusb_error_name(rc));
            libusb_close(h);
            continue;
        }
        result = report_adapter(h, force);
        libusb_release_interface(h, USB2LPT_INTERFACE);
        libusb_close(h);
    }
    if (n >= 0) libusb_free_device_list(list, 1);
    libusb_exit(ctx);

    if (seen == 0) fprintf(stderr, "No USB2LPT (%04x:%04x) found.\n", USB2LPT_VID, USB2LPT_PID);
    return result;
}
