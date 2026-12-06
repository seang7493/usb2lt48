/*
 * usb2lpt_dev_linux.c - the USB2LPT adapter through libusb on Linux. See
 * usb2lpt_dev_linux.h.
 */
#include "usb2lpt_dev_linux.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define USB2LPT_VID          0x16C0
#define USB2LPT_PID          0x06B3
#define USB2LPT_INTERFACE    0
#define EP_OUT               USB2LPT_EP_OUT
#define EP_IN                USB2LPT_EP_IN

#define REQUEST_TYPE_VENDOR_OUT 0x40    /* vendor, device, host to device */
#define REQUEST_TYPE_VENDOR_IN  0xC0    /* vendor, device, device to host */
#define REQUEST_EEPROM          0xA2    /* wValue = EEPROM address, wIndex 0 = boot EEPROM */
#define REQUEST_XRAM            0xA3    /* wValue = XRAM address */
#define REQUEST_TIMEOUT_MS      1000
#define REQUEST_MAX_LEN         0x1000  /* the stock firmware's limit per control transfer */

#define HWID_LEN             64
#define MAX_EXTRA_HWIDS      16

static libusb_context *ctx;
static int last_error;                  /* positive libusb error number */
static int packet_size = USB2LPT_MAX_PACKET;
static int force_firmware;

/* The FX2 USB2LPT, interface 0: as tools/common/usb2lpt_dev.c. */
static const char *const accepted_hwids[] = {
    "USB\\VID_16C0&PID_06B3&REV_4620&MI_00",
    "USB\\VID_16C0&PID_06B3&REV_4621&MI_00",
};

DWORD GetLastError(void)
{
    return (DWORD)last_error;
}

/* Keeps a libusb result: returns 1 for success (rc >= 0), else 0. */
static int note(int rc)
{
    if (rc >= 0) return 1;
    last_error = -rc;
    return 0;
}

/* ---------------------------------------------------------------------------
 * hwid_accepted - is this hardware ID accepted (built-in list or the
 * environment variable USB2LT48_ACCEPT_HWID, IDs separated by ';')?
 * Whole strings, ignoring case, never taken apart.
 * ------------------------------------------------------------------------ */
static int hwid_accepted(const char *id)
{
    const char *env = getenv("USB2LT48_ACCEPT_HWID");
    char store[1024], *p, *one;
    for (size_t k = 0; k < sizeof accepted_hwids / sizeof accepted_hwids[0]; k++)
        if (strcasecmp(id, accepted_hwids[k]) == 0) return 1;
    if (env == NULL || strlen(env) >= sizeof store) return 0;
    strcpy(store, env);
    for (p = store; (one = strsep(&p, ";")) != NULL; ) {
        char *end;
        while (*one == ' ' || *one == '\t') one++;
        end = one + strlen(one);
        while (end > one && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
        if (*one && strcasecmp(id, one) == 0) return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * ensure_context - starts libusb once. Returns 1 if it runs.
 * ------------------------------------------------------------------------ */
static int ensure_context(void)
{
    if (ctx == NULL && libusb_init_context(&ctx, NULL, 0) != 0) {
        fprintf(stderr, "libusb could not be started\n");
        ctx = NULL;
        return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------------------
 * describe - for an adapter's device: whether it is a USB2LPT, its two
 * hardware ID forms (with and without REV) and its instance ID
 * ("usb-BUS-PORT.PORT...", the place it is plugged in). Returns 1 for a
 * USB2LPT (accepted or not).
 * ------------------------------------------------------------------------ */
static int describe(libusb_device *dev, char ids[2][HWID_LEN], char *instance, size_t instance_size)
{
    struct libusb_device_descriptor dd;
    uint8_t ports[8];
    int n, k;
    size_t at;
    if (libusb_get_device_descriptor(dev, &dd) != 0
        || dd.idVendor != USB2LPT_VID || dd.idProduct != USB2LPT_PID)
        return 0;
    snprintf(ids[0], HWID_LEN, "USB\\VID_%04X&PID_%04X&REV_%04X&MI_%02X",
             dd.idVendor, dd.idProduct, dd.bcdDevice, USB2LPT_INTERFACE);
    snprintf(ids[1], HWID_LEN, "USB\\VID_%04X&PID_%04X&MI_%02X",
             dd.idVendor, dd.idProduct, USB2LPT_INTERFACE);
    at = (size_t)snprintf(instance, instance_size, "usb-%u-", libusb_get_bus_number(dev));
    n = libusb_get_port_numbers(dev, ports, sizeof ports);
    for (k = 0; k < n && at < instance_size; k++)
        at += (size_t)snprintf(instance + at, instance_size - at, k ? ".%u" : "%u", ports[k]);
    if (n <= 0 && at < instance_size)
        snprintf(instance + at, instance_size - at, "d%u", libusb_get_device_address(dev));
    return 1;
}

static char open_instance[40];

int usb2lpt_linux_list(Usb2lptLinuxAdapter *list, int max)
{
    libusb_device **devs = NULL;
    ssize_t n;
    int found = 0;
    if (!ensure_context()) return 0;
    n = libusb_get_device_list(ctx, &devs);
    for (ssize_t d = 0; d < n && found < max; d++) {
        char ids[2][HWID_LEN];
        Usb2lptLinuxAdapter *a = &list[found];
        if (!describe(devs[d], ids, a->instance, sizeof a->instance)) continue;
        if (!hwid_accepted(ids[0]) && !hwid_accepted(ids[1])) continue;
        snprintf(a->hwid, sizeof a->hwid, "%s", ids[0]);
        a->high_speed = libusb_get_device_speed(devs[d]) >= LIBUSB_SPEED_HIGH;
        a->address = libusb_get_device_address(devs[d]);
        found++;
    }
    if (n >= 0) libusb_free_device_list(devs, 1);
    return found;
}

HANDLE usb2lpt_linux_open_instance(const char *instance, int *why)
{
    libusb_device **list = NULL;
    libusb_device_handle *found = NULL;
    ssize_t n;
    int seen = 0, reason = USB2LPT_OPEN_NONE;

    if (!ensure_context()) {
        if (why) *why = USB2LPT_OPEN_FAILED;
        return NULL;
    }
    n = libusb_get_device_list(ctx, &list);
    for (ssize_t d = 0; d < n && found == NULL; d++) {
        char ids[2][HWID_LEN], here[40];
        libusb_device_handle *h;
        int rc;

        if (!describe(list[d], ids, here, sizeof here)) continue;
        if (instance && *instance && strcmp(instance, here) != 0) continue;
        seen++;
        printf("Adapter on bus %u, device %u: %s (%s)\n", libusb_get_bus_number(list[d]),
               libusb_get_device_address(list[d]), ids[0], here);
        if (!hwid_accepted(ids[0]) && !hwid_accepted(ids[1])) {
            printf("  hardware ID not accepted (USB2LT48_ACCEPT_HWID adds one); skipped\n");
            continue;
        }
        rc = libusb_open(list[d], &h);
        if (rc != 0) {
            printf("  cannot open it: %s (a udev rule for the user?)\n", libusb_error_name(rc));
            reason = USB2LPT_OPEN_FAILED;
            continue;
        }
        rc = libusb_claim_interface(h, USB2LPT_INTERFACE);
        if (rc != 0) {
            printf("  cannot claim interface 0: %s (another program has it?)\n", libusb_error_name(rc));
            reason = rc == LIBUSB_ERROR_BUSY ? USB2LPT_OPEN_IN_USE : USB2LPT_OPEN_FAILED;
            libusb_close(h);
            continue;
        }
        found = h;
        snprintf(open_instance, sizeof open_instance, "%s", here);
    }
    if (n >= 0) libusb_free_device_list(list, 1);
    if (found == NULL) {
        if (!seen) fprintf(stderr, "No USB2LPT (%04x:%04x) found.\n", USB2LPT_VID, USB2LPT_PID);
        if (why) *why = reason;
        libusb_exit(ctx);
        ctx = NULL;
        return NULL;
    }
    if (why) *why = USB2LPT_OPEN_OK;
    usb2lpt_packet_size(found);
    return found;
}

HANDLE usb2lpt_linux_open(void)
{
    return usb2lpt_linux_open_instance(NULL, NULL);
}

const char *usb2lpt_linux_instance(void)
{
    return open_instance;
}

void usb2lpt_linux_close(HANDLE h)
{
    if (h != NULL) {
        libusb_release_interface(h, USB2LPT_INTERFACE);
        libusb_close(h);
    }
    if (ctx != NULL) {
        libusb_exit(ctx);
        ctx = NULL;
    }
}

libusb_context *usb2lpt_linux_context(void)
{
    return ctx;
}

void usb2lpt_report_error(HANDLE h, const char *what)
{
    (void)h;
    fprintf(stderr, "  %s failed: %s\n", what, libusb_error_name(-last_error));
}

/* The bulk IN endpoint's wMaxPacketSize from the descriptors the host holds
   (512 at high speed, 64 at full speed): what the transfers move. Windows
   reads the FX2's USBCS instead (USB2LPT.SYS gives no descriptors). */
int usb2lpt_packet_size(HANDLE h)
{
    int size = libusb_get_max_packet_size(libusb_get_device(h), EP_IN);
    if (size < 0) {
        note(size);
        return 0;
    }
    if (size < 1 || size > USB2LPT_MAX_PACKET) {
        last_error = -LIBUSB_ERROR_OTHER;
        return 0;
    }
    packet_size = size;
    return packet_size;
}

/* ---------------------------------------------------------------------------
 * vendor_request - one A2h/A3h control transfer of len bytes (at most
 * 1000h), IN or OUT. Returns TRUE if all len bytes moved.
 * ------------------------------------------------------------------------ */
static BOOL vendor_request(HANDLE h, uint8_t type, uint8_t request, WORD addr,
                           BYTE *buf, DWORD len)
{
    int rc;
    if (len > REQUEST_MAX_LEN) {
        last_error = -LIBUSB_ERROR_INVALID_PARAM;
        return 0;
    }
    rc = libusb_control_transfer(h, type, request, addr, 0, buf, (uint16_t)len, REQUEST_TIMEOUT_MS);
    if (!note(rc)) return 0;
    if ((DWORD)rc != len) {
        last_error = -LIBUSB_ERROR_IO;
        return 0;
    }
    return 1;
}

BOOL usb2lpt_xram_read(HANDLE h, WORD addr, BYTE *buf, DWORD len)
{
    return vendor_request(h, REQUEST_TYPE_VENDOR_IN, REQUEST_XRAM, addr, buf, len);
}

BOOL usb2lpt_xram_write(HANDLE h, WORD addr, const BYTE *buf, DWORD len)
{
    return vendor_request(h, REQUEST_TYPE_VENDOR_OUT, REQUEST_XRAM, addr, (BYTE *)buf, len);
}

BOOL usb2lpt_eeprom_read(HANDLE h, WORD addr, BYTE *buf, DWORD len)
{
    /* Read only: nothing here sends 40h A2h, which would write the EEPROM. */
    return vendor_request(h, REQUEST_TYPE_VENDOR_IN, REQUEST_EEPROM, addr, buf, len);
}

/* ---- Firmware fingerprint (as usb2lpt_dev.c) --------------------------------- */

void usb2lpt_force_firmware(void)
{
    force_firmware = 1;
}

void usb2lpt_force_firmware_set(int on)
{
    force_firmware = on;
}

int usb2lpt_check_firmware(HANDLE h)
{
    BYTE m[0x40];
    const char *env = getenv("USB2LT48_FORCE_FIRMWARE");
    unsigned date;

    if (!usb2lpt_xram_read(h, 0x0000, m, sizeof m)) {
        fprintf(stderr, "Reading the adapter's RAM failed: %s\n", libusb_error_name(-last_error));
        return 0;
    }
    if (m[0x00] == 0x02                                         /* LJMP to main */
        && m[0x06] == 0x36 && m[0x07] == 0x3F                   /* date 2011-09-22 */
        && m[0x33] == 0xC2 && m[0x34] == 0xDC && m[0x35] == 0x32) /* RESUME interrupt routine */
        return 1;
    date = m[0x06] | (m[0x07] << 8);
    fprintf(stderr,
        "This adapter does not run the USB2LPT2 FX2 firmware of 2011-09-22 that USB2LT48\n"
        "is built for. Found: %02X at 0000h, %02X %02X at 0006h (as a date %04u-%02u-%02u),\n"
        "%02X %02X %02X at 0033h.\n",
        m[0x00], m[0x06], m[0x07], 1980 + (date >> 9), (date >> 5) & 15, date & 31,
        m[0x33], m[0x34], m[0x35]);
    if (force_firmware || (env != NULL && *env && strcmp(env, "0") != 0)) {
        fprintf(stderr, "Forced (--force-firmware or USB2LT48_FORCE_FIRMWARE): using it anyway.\n");
        return 2;
    }
    fprintf(stderr, "To try anyway, at your own risk: --force-firmware, or USB2LT48_FORCE_FIRMWARE=1.\n");
    return 0;
}

/* ---- Bulk transfers ----------------------------------------------------------- */

int usb2lpt_transact(HANDLE h, const BYTE *out, DWORD outlen,
                     BYTE *reply, DWORD *got, DWORD timeout_ms)
{
    int sent = 0, n = 0, rc;
    *got = 0;
    if (outlen > 0) {
        rc = libusb_bulk_transfer(h, EP_OUT, (BYTE *)out, (int)outlen, &sent, REQUEST_TIMEOUT_MS);
        if (!note(rc) || sent != (int)outlen) {
            fprintf(stderr, "  bulk OUT failed: %s\n", libusb_error_name(rc));
            return -1;
        }
    }
    /* One packet: the reply buffer holds USB2LPT_MAX_PACKET bytes. */
    rc = libusb_bulk_transfer(h, EP_IN, reply, packet_size, &n, timeout_ms);
    if (rc == LIBUSB_ERROR_TIMEOUT) {   /* libusb has cancelled the read */
        last_error = -rc;
        return 0;
    }
    if (!note(rc)) {
        fprintf(stderr, "  bulk IN failed: %s\n", libusb_error_name(rc));
        return -1;
    }
    *got = (DWORD)n;
    return 1;
}

int usb2lpt_drain(HANDLE h)
{
    BYTE reply[USB2LPT_MAX_PACKET];
    DWORD got;
    int thrown = 0;
    while (thrown < 64 && usb2lpt_transact(h, NULL, 0, reply, &got, 100) == 1) thrown++;
    return thrown;
}
