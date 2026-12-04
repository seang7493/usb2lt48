/*
 * usb2lpt_dev.c - finding and talking to a USB2LPT 1.7 (FX2) adapter.
 * See usb2lpt_dev.h.
 */
#include <initguid.h>   /* instantiate the GUID below, before usb2lpt_dev.h */
#include "usb2lpt_dev.h"
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifdef _MSC_VER
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "advapi32.lib")   /* RegOpenKeyExW in usb2lpt_driver_state */
#endif

/* Device interface class registered by USB2LPT.SYS. It is the standard
   GUID_DEVINTERFACE_PARALLEL, so real parallel ports are listed too; they
   are filtered out by driver service name. */
DEFINE_GUID(GUID_USB2LPT_INTERFACE,
            0x97F76EF0L, 0xF883, 0x11D0, 0xAF, 0x1F, 0x00, 0x00, 0xF8, 0x00, 0x84, 0x5C);
#define USB2LPT_SERVICE L"usb2lpt"          /* AddService name in usb2lpt.inf */

/* ===========================================================================
 * Hardware IDs
 *
 * Compared as whole strings, ignoring case, the way Windows matches them
 * against an INF file. They are never taken apart into fields.
 * ======================================================================== */

/* The FX2 (CY7C68013A) USB2LPT: interface 0, FX2 firmware revisions. */
static const WCHAR *const accepted_hwids[] = {
    L"USB\\VID_16C0&PID_06B3&REV_4620&MI_00",
    L"USB\\VID_16C0&PID_06B3&REV_4621&MI_00",
};

/* The IDs usb2lpt.inf installs the driver for. One of these without an
   accepted ID above means a USB2LPT built on a different chip. */
static const struct { const WCHAR *id; const char *verdict; } other_hwids[] = {
    { L"USB\\VID_16C0&PID_06B3&MI_00", "USB2LPT on a different chip (low-speed AVR version, or an unknown revision): NOT supported" },
    { L"USB\\VID_16C0&PID_06B4&MI_00", "USB2LPT on a different chip (not the FX2 / CY7C68013A version): NOT supported" },
    { L"USB\\VID_16C0&PID_06B5",       "USB2LPT on a different chip (not the FX2 / CY7C68013A version): NOT supported" },
    { L"USB\\VID_16C0&PID_06B6&MI_00", "USB2LPT on a different chip (not the FX2 / CY7C68013A version): NOT supported" },
};

/* Extra accepted IDs, from the user. */
#define MAX_EXTRA_HWIDS 16
#define EXTRA_STORE_CHARS 2048
static WCHAR extra_store[EXTRA_STORE_CHARS];
static size_t extra_used;
static const WCHAR *extra_hwids[MAX_EXTRA_HWIDS];
static int extra_count;

static void add_extra_hwid(const WCHAR *id, size_t len)
{
    while (len > 0 && (*id == L' ' || *id == L'\t')) { id++; len--; }
    while (len > 0 && (id[len - 1] == L' ' || id[len - 1] == L'\t')) len--;
    if (len == 0 || extra_count == MAX_EXTRA_HWIDS || extra_used + len + 1 > EXTRA_STORE_CHARS)
        return;
    memcpy(extra_store + extra_used, id, len * sizeof(WCHAR));
    extra_store[extra_used + len] = 0;
    extra_hwids[extra_count++] = extra_store + extra_used;
    extra_used += len + 1;
}

void usb2lpt_accept_hwid(const char *id)
{
    WCHAR w[256];
    int len = MultiByteToWideChar(CP_ACP, 0, id, -1, w, 256);
    if (len > 1) add_extra_hwid(w, (size_t)(len - 1));
}

void usb2lpt_accept_hwids_from_environment(void)
{
    WCHAR buf[1024];
    const WCHAR *p = buf, *semicolon;
    DWORD n = GetEnvironmentVariableW(L"USB2LT48_ACCEPT_HWID", buf, 1024);
    if (n == 0 || n >= 1024) return;
    while ((semicolon = wcschr(p, L';')) != NULL) {
        add_extra_hwid(p, (size_t)(semicolon - p));
        p = semicolon + 1;
    }
    add_extra_hwid(p, wcslen(p));
}

/* Is this whole ID in the hardware ID list? */
static int has_hwid(const WCHAR *list, const WCHAR *id)
{
    for (; *list; list += wcslen(list) + 1)
        if (_wcsicmp(list, id) == 0) return 1;
    return 0;
}

static void classify(Usb2lptAdapter *a)
{
    size_t k;
    int e;
    a->supported = 0;
    for (k = 0; k < sizeof accepted_hwids / sizeof accepted_hwids[0]; k++)
        if (has_hwid(a->hwids, accepted_hwids[k])) {
            a->supported = 1;
            a->verdict = "FX2 USB2LPT (firmware is checked after opening)";
            return;
        }
    for (e = 0; e < extra_count; e++)
        if (has_hwid(a->hwids, extra_hwids[e])) {
            a->supported = 1;
            a->verdict = "accepted by user setting (firmware is checked after opening)";
            return;
        }
    for (k = 0; k < sizeof other_hwids / sizeof other_hwids[0]; k++)
        if (has_hwid(a->hwids, other_hwids[k].id)) {
            a->verdict = other_hwids[k].verdict;
            return;
        }
    a->verdict = "unknown hardware ID: not a supported USB2LPT";
}

/* ===========================================================================
 * Discovery
 * ======================================================================== */

/* Reads a string (or multi-string) device registry property; "" if absent.
   The buffer always ends with two zero characters. */
static void device_property(HDEVINFO set, SP_DEVINFO_DATA *dev, DWORD property, WCHAR *buf, DWORD bytes)
{
    memset(buf, 0, bytes);
    if (!SetupDiGetDeviceRegistryPropertyW(set, dev, property, NULL, (PBYTE)buf, bytes - 2 * sizeof(WCHAR), NULL))
        buf[0] = 0;
}

int usb2lpt_find_adapters(Usb2lptAdapter *list, int max)
{
    HDEVINFO set;
    SP_DEVICE_INTERFACE_DATA iface;
    DWORD i;
    int found = 0;

    set = SetupDiGetClassDevsW(&GUID_USB2LPT_INTERFACE, NULL, NULL,
                               DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return -1;

    iface.cbSize = sizeof iface;
    for (i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &GUID_USB2LPT_INTERFACE, i, &iface); i++) {
        union {
            SP_DEVICE_INTERFACE_DETAIL_DATA_W detail;
            BYTE space[sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) + 1024];
        } d;
        SP_DEVINFO_DATA dev;
        WCHAR service[64];

        d.detail.cbSize = sizeof d.detail;  /* size of the fixed part, not of the buffer */
        dev.cbSize = sizeof dev;
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, &d.detail, sizeof d, NULL, &dev))
            continue;
        device_property(set, &dev, SPDRP_SERVICE, service, sizeof service);
        if (_wcsicmp(service, USB2LPT_SERVICE) != 0)
            continue;   /* a real parallel port or another driver: leave it alone */

        if (found < max) {
            Usb2lptAdapter *a = &list[found];
            wcsncpy(a->path, d.detail.DevicePath, 511);
            a->path[511] = 0;
            if (!SetupDiGetDeviceInstanceIdW(set, &dev, a->instance, MAX_DEVICE_ID_LEN, NULL))
                a->instance[0] = 0;
            device_property(set, &dev, SPDRP_FRIENDLYNAME, a->name, sizeof a->name);
            device_property(set, &dev, SPDRP_HARDWAREID, a->hwids, sizeof a->hwids);
            classify(a);
        }
        found++;
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

/* Is any of our known or accepted USB2LPT IDs in the hardware ID list? */
static int is_usb2lpt_hwid_list(const WCHAR *list)
{
    size_t k;
    int e;
    for (k = 0; k < sizeof accepted_hwids / sizeof accepted_hwids[0]; k++)
        if (has_hwid(list, accepted_hwids[k])) return 1;
    for (e = 0; e < extra_count; e++)
        if (has_hwid(list, extra_hwids[e])) return 1;
    for (k = 0; k < sizeof other_hwids / sizeof other_hwids[0]; k++)
        if (has_hwid(list, other_hwids[k].id)) return 1;
    return 0;
}

/*
 * Looks at the present devices whose hardware IDs are a USB2LPT's.
 * Out: *without_driver set if one has another service than usb2lpt (or
 * none: no driver installed for it), *with_driver if one has usb2lpt.
 */
static void scan_present_usb2lpt_devices(int *without_driver, int *with_driver)
{
    HDEVINFO set;
    SP_DEVINFO_DATA dev;
    DWORD i;
    WCHAR hwids[USB2LPT_HWIDS_CHARS], service[64];

    *without_driver = *with_driver = 0;
    set = SetupDiGetClassDevsW(NULL, L"USB", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return;
    dev.cbSize = sizeof dev;
    for (i = 0; SetupDiEnumDeviceInfo(set, i, &dev); i++) {
        device_property(set, &dev, SPDRP_HARDWAREID, hwids, sizeof hwids);
        if (!is_usb2lpt_hwid_list(hwids)) continue;
        device_property(set, &dev, SPDRP_SERVICE, service, sizeof service);
        if (_wcsicmp(service, USB2LPT_SERVICE) == 0) *with_driver = 1;
        else *without_driver = 1;
    }
    SetupDiDestroyDeviceInfoList(set);
}

/*
 * usb2lpt_driver_state - is the USB2LPT driver installed, and does it
 * serve a supported adapter now? Reads only (SetupAPI and the service's
 * registry key); needs no administrator rights.
 */
Usb2lptDriverState usb2lpt_driver_state(void)
{
    Usb2lptAdapter list[8];
    int found, i, without_driver, with_driver;
    HKEY key;

    found = usb2lpt_find_adapters(list, 8);
    for (i = 0; i < found && i < 8; i++)
        if (list[i].supported) return USB2LPT_DRIVER_READY;
    if (found > 0) return USB2LPT_DRIVER_UNSUPPORTED_ADAPTER;

    scan_present_usb2lpt_devices(&without_driver, &with_driver);
    if (without_driver) return USB2LPT_DRIVER_NOT_FOR_ADAPTER;
    if (with_driver) return USB2LPT_DRIVER_ADAPTER_NOT_WORKING;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\" USB2LPT_SERVICE,
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegCloseKey(key);
        return USB2LPT_DRIVER_NO_ADAPTER;
    }
    return USB2LPT_DRIVER_MISSING;
}

void usb2lpt_print_adapter(int index, const Usb2lptAdapter *a)
{
    const WCHAR *id;
    printf("  [%d] %ls\n      instance: %ls\n", index,
           a->name[0] ? a->name : L"(no friendly name)", a->instance);
    for (id = a->hwids; *id; id += wcslen(id) + 1)
        printf("      hardware ID: %ls\n", id);
    printf("      -> %s\n", a->verdict);
}

int usb2lpt_choose_adapter(Usb2lptAdapter *list, int found, int index)
{
    int i, shown = found;

    if (found < 0) {
        fprintf(stderr, "SetupAPI query for parallel port interfaces failed\n");
        return -1;
    }
    if (found == 0) {
        fprintf(stderr, "No adapter served by USB2LPT.SYS found "
                        "(is the adapter plugged in and the USB2LPT driver installed?)\n");
        return -1;
    }
    if (shown > 8) shown = 8;   /* callers pass a list of 8 */
    printf("Adapters served by USB2LPT.SYS:\n");
    for (i = 0; i < shown; i++) usb2lpt_print_adapter(i, &list[i]);
    printf("\n");

    if (index < 0) {
        int supported = 0;
        for (i = 0; i < shown; i++) {
            if (!list[i].supported) continue;
            supported++;
            if (usb2lpt_claim(&list[i])) return i;
        }
        if (supported)
            fprintf(stderr, "%s in use by another program. Close that program first.\n",
                    supported == 1 ? "The adapter is" : "All supported adapters are");
        else
            fprintf(stderr,
                "No supported adapter found.\n"
                "USB2LT48 needs the USB2LPT built on the Cypress FX2 (CY7C68013A), e.g. USB2LPT 1.7.\n"
                "If yours is one, but Windows reports a hardware ID not listed here, add the ID\n"
                "with the USB2LT48_ACCEPT_HWID environment variable (or --accept-hwid).\n");
        return -1;
    }
    if (index >= shown) {
        fprintf(stderr, "Adapter %d does not exist: %d found\n", index, shown);
        return -1;
    }
    if (!list[index].supported) {
        fprintf(stderr, "Adapter %d is not supported: %s\n", index, list[index].verdict);
        return -1;
    }
    if (!usb2lpt_claim(&list[index])) {
        fprintf(stderr, "Adapter %d is in use by another program. Close that program first.\n", index);
        return -1;
    }
    return index;
}

/* ===========================================================================
 * One program per adapter
 *
 * The named object is a semaphore nobody waits for: its count is the owner's
 * process ID. "Global" also keeps out another user logged on at the same
 * time; their object refuses this user's access, which means "in use" as well.
 *
 * A killed program (Task Manager) cannot end while it has reads pending in
 * USB2LPT.SYS, and keeps its object so long. Its adapter is free all the same:
 * the next program passes over the object and creates one with the next
 * number. It keeps the ones passed over open, so that the numbers before its
 * own cannot be taken while it runs.
 * ======================================================================== */
#define CLAIM_PREFIX L"Global\\USB2LT48 adapter "
#define MAX_CLAIMS 8
#define MAX_KILLED 8                        /* killed programs passed over */
#define CLAIM_NAME_CHARS (MAX_DEVICE_ID_LEN + 40)
#define PID_SHIFT 2                         /* room for the 1 that reading the count adds */
static struct {
    WCHAR instance[MAX_DEVICE_ID_LEN];
    HANDLE object[MAX_KILLED + 1];          /* the last one is ours */
    int objects;                            /* 0 = free entry */
    int abort_reads;                        /* a killed program's reads are still pending */
} claims[MAX_CLAIMS];

int usb2lpt_same_adapter(const WCHAR *instance_a, const WCHAR *instance_b)
{
    return _wcsicmp(instance_a, instance_b) == 0;
}

/* The object's name: the instance ID in upper case (object names may be
   case-sensitive) with '/' for '\', which a name may not contain; then the
   number, from the second one on. */
static void claim_name(const WCHAR *instance, int number, WCHAR *name)
{
    WCHAR *p;
    wcscpy(name, CLAIM_PREFIX);
    p = name + wcslen(name);
    wcscpy(p, instance);
    for (; *p; p++) {
        if (*p == L'\\') *p = L'/';
        else if (*p >= L'a' && *p <= L'z') *p = (WCHAR)(*p - L'a' + L'A');
    }
    if (number > 0) {
        *p++ = L' ';
        *p++ = (WCHAR)(L'1' + number);
        *p = 0;
    }
}

/* Does the program that created the object still run? A killed one has an
   exit code although it has not ended yet. */
static int owner_runs(HANDLE object)
{
    LONG count = 0;
    DWORD pid, code = 0;
    HANDLE process;
    int runs;

    /* The count can only be read by changing it */
    if (!ReleaseSemaphore(object, 1, &count)) return 1;
    WaitForSingleObject(object, 0);
    pid = (DWORD)count >> PID_SHIFT;
    if (pid == GetCurrentProcessId()) return 0;     /* given up, or an earlier process's ID */
    process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) return GetLastError() != ERROR_INVALID_PARAMETER;     /* that one: no such process */
    runs = !GetExitCodeProcess(process, &code) || code == STILL_ACTIVE;
    CloseHandle(process);
    return runs;
}

static int find_claim(const WCHAR *instance)
{
    int i;
    for (i = 0; i < MAX_CLAIMS; i++)
        if (claims[i].objects && usb2lpt_same_adapter(claims[i].instance, instance)) return i;
    return -1;
}

int usb2lpt_claim(const Usb2lptAdapter *a)
{
    WCHAR name[CLAIM_NAME_CHARS];
    int i, n;

    if (find_claim(a->instance) >= 0) return 1;
    for (i = 0; i < MAX_CLAIMS && claims[i].objects; i++)
        ;
    if (i == MAX_CLAIMS) return 0;
    for (n = 0; n <= MAX_KILLED; n++) {
        HANDLE object;
        int exists;
        claim_name(a->instance, n, name);
        object = CreateSemaphoreW(NULL, (LONG)(GetCurrentProcessId() << PID_SHIFT), 0x7FFFFFFF, name);
        exists = GetLastError() == ERROR_ALREADY_EXISTS;
        if (!object) break;                 /* another user's: access denied */
        claims[i].object[n] = object;
        if (!exists) {
            wcscpy(claims[i].instance, a->instance);
            claims[i].objects = n + 1;
            claims[i].abort_reads = n > 0;
            return 1;
        }
        if (owner_runs(object)) {
            n++;
            break;
        }
    }
    while (n > 0) CloseHandle(claims[i].object[--n]);
    return 0;
}

int usb2lpt_in_use(const Usb2lptAdapter *a)
{
    WCHAR name[CLAIM_NAME_CHARS];
    int n;

    if (find_claim(a->instance) >= 0) return 0;
    for (n = 0; n <= MAX_KILLED; n++) {
        HANDLE object;
        int runs;
        claim_name(a->instance, n, name);
        object = OpenSemaphoreW(SEMAPHORE_MODIFY_STATE | SYNCHRONIZE, FALSE, name);
        if (!object) return GetLastError() != ERROR_FILE_NOT_FOUND;
        runs = owner_runs(object);
        CloseHandle(object);
        if (runs) return 1;
    }
    return 1;
}

void usb2lpt_release(const WCHAR *instance)
{
    int i = find_claim(instance);
    if (i < 0) return;
    while (claims[i].objects > 0) CloseHandle(claims[i].object[--claims[i].objects]);
}

/* Finishes every read pending on the adapter, whichever program posted it:
   the driver has no cancel routine. Two driver bugs: only ever pass pipe 0 or
   1 (not range-checked), and an output buffer of at least 4 bytes is required
   although it is not used. */
static void abort_reads(HANDLE h)
{
    DWORD pipe = 1, unused = 0, dummy = 0;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) return;
    if (DeviceIoControl(h, IOCTL_VLPT_AbortPipe, &pipe, sizeof pipe, &unused, sizeof unused, &dummy, &ov)
        || GetLastError() == ERROR_IO_PENDING)
        GetOverlappedResult(h, &ov, &dummy, TRUE);
    CloseHandle(ov.hEvent);
}

/* A read must ask for exactly one packet (shim spec, section 2). */
static DWORD packet_size = USB2LPT_MAX_PACKET;

#define XRAM_USBCS 0xE680
#define USBCS_HSM  0x80                     /* 1 = high speed */

int usb2lpt_packet_size(HANDLE h)
{
    BYTE usbcs;
    if (!usb2lpt_xram_read(h, XRAM_USBCS, &usbcs, 1)) return 0;
    packet_size = (usbcs & USBCS_HSM) ? 512 : 64;
    return (int)packet_size;
}

HANDLE usb2lpt_open(const Usb2lptAdapter *a)
{
    HANDLE h;
    int i;
    if (!usb2lpt_claim(a)) {
        SetLastError(ERROR_BUSY);
        return INVALID_HANDLE_VALUE;
    }
    h = CreateFileW(a->path, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                    OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) return h;
    i = find_claim(a->instance);
    if (claims[i].abort_reads) {            /* they would take our replies */
        abort_reads(h);
        claims[i].abort_reads = 0;
    }
    usb2lpt_packet_size(h);
    return h;
}

void usb2lpt_report_error(HANDLE h, const char *what)
{
    DWORD err = GetLastError(), usbd = 0, n = 0;
    OVERLAPPED ov;
    fprintf(stderr, "  %s failed: Win32 error %lu", what, (unsigned long)err);
    memset(&ov, 0, sizeof ov);
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (ov.hEvent) {
        if ((DeviceIoControl(h, IOCTL_VLPT_GetLastError, NULL, 0, &usbd, sizeof usbd, &n, &ov)
             || GetLastError() == ERROR_IO_PENDING)
            && GetOverlappedResult(h, &ov, &n, TRUE) && n == sizeof usbd)
            fprintf(stderr, ", last USBD status %08lXh", (unsigned long)usbd);
        CloseHandle(ov.hEvent);
    }
    fputc('\n', stderr);
}

/* ===========================================================================
 * I/O helpers. The handle is opened for OVERLAPPED I/O, so every call needs
 * an OVERLAPPED structure; this one waits for completion.
 * ======================================================================== */
static BOOL ioctl_wait(HANDLE h, DWORD code, void *in, DWORD inlen, void *out, DWORD outlen, DWORD *got)
{
    OVERLAPPED ov;
    DWORD n = 0;
    BOOL ok;

    memset(&ov, 0, sizeof ov);
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) return FALSE;
    ok = DeviceIoControl(h, code, in, inlen, out, outlen, &n, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING)
        ok = GetOverlappedResult(h, &ov, &n, TRUE);
    CloseHandle(ov.hEvent);
    if (got) *got = n;
    return ok;
}

BOOL usb2lpt_xram_read(HANDLE h, WORD addr, BYTE *buf, DWORD len)
{
    DWORD got = 0;
    return ioctl_wait(h, IOCTL_VLPT_XramRead, &addr, sizeof addr, buf, len, &got) && got == len;
}

BOOL usb2lpt_xram_write(HANDLE h, WORD addr, const BYTE *buf, DWORD len)
{
    /* METHOD_IN_DIRECT: the data to send is passed as the "output" buffer. */
    DWORD got = 0;
    return ioctl_wait(h, IOCTL_VLPT_XramWrite, &addr, sizeof addr, (void *)buf, len, &got) && got == len;
}

BOOL usb2lpt_eeprom_read(HANDLE h, WORD addr, BYTE *buf, DWORD len)
{
    /* Only the WORD address is passed, so the driver sends wIndex = 0. */
    DWORD got = 0;
    return ioctl_wait(h, IOCTL_VLPT_EepromRead, &addr, sizeof addr, buf, len, &got) && got == len;
}

/* ===========================================================================
 * Firmware fingerprint (protocol spec, section 2, discovery step 5)
 * ======================================================================== */
static int force_firmware;

void usb2lpt_force_firmware(void)
{
    force_firmware = 1;
}

/* USB2LT48_FORCE_FIRMWARE set to anything but empty or "0" */
static int force_firmware_from_environment(void)
{
    char v[8];
    DWORD n = GetEnvironmentVariableA("USB2LT48_FORCE_FIRMWARE", v, sizeof v);
    return n > 0 && n < sizeof v && strcmp(v, "0") != 0;
}

int usb2lpt_check_firmware(HANDLE h)
{
    BYTE m[0x40];
    unsigned date;

    if (!usb2lpt_xram_read(h, 0x0000, m, sizeof m)) {
        usb2lpt_report_error(h, "Reading the adapter's RAM (IOCTL_VLPT_XramRead)");
        return 0;
    }
    if (m[0x00] == 0x02                                         /* LJMP to main */
        && m[0x06] == 0x36 && m[0x07] == 0x3F                   /* date 2011-09-22 */
        && m[0x33] == 0xC2 && m[0x34] == 0xDC && m[0x35] == 0x32) /* RESUME interrupt routine */
        return 1;

    date = m[0x06] | (m[0x07] << 8);                            /* FAT date, if it is one */
    fprintf(stderr,
        "This adapter does not run the USB2LPT2 FX2 firmware of 2011-09-22 that USB2LT48\n"
        "is built for (an older EZ-USB version, a clone with different firmware, or a\n"
        "newer release). Found: %02X at 0000h, %02X %02X at 0006h (as a date %04u-%02u-%02u),\n"
        "%02X %02X %02X at 0033h.\n",
        m[0x00], m[0x06], m[0x07], 1980 + (date >> 9), (date >> 5) & 15, date & 31,
        m[0x33], m[0x34], m[0x35]);
    if (force_firmware || force_firmware_from_environment()) {
        fprintf(stderr,
            "Forced (--force-firmware or USB2LT48_FORCE_FIRMWARE): using it anyway. The\n"
            "extension assumes the 2011-09-22 firmware's hooks (002Fh, 0036h), variables and\n"
            "calling convention, and that 0008h-000Ah, 0026h-0028h and 2800h-3FFFh are free.\n");
        return 2;
    }
    fprintf(stderr,
        "The USB2LT48 firmware extension is not loaded into it. To try anyway, at your own\n"
        "risk: --force-firmware, or set USB2LT48_FORCE_FIRMWARE=1.\n");
    return 0;
}

/* ===========================================================================
 * Bulk transfers
 * ======================================================================== */
int usb2lpt_transact(HANDLE h, const BYTE *out, DWORD outlen,
                     BYTE *reply, DWORD *got, DWORD timeout_ms)
{
    OVERLAPPED ov;
    DWORD n = 0;
    int result;

    *got = 0;
    memset(&ov, 0, sizeof ov);
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) return -1;

    if (DeviceIoControl(h, IOCTL_VLPT_OutIn, (void *)out, outlen, reply, packet_size, &n, &ov)) {
        result = 1;
    } else if (GetLastError() != ERROR_IO_PENDING) {
        usb2lpt_report_error(h, "IOCTL_VLPT_OutIn");
        result = -1;
    } else if (WaitForSingleObject(ov.hEvent, timeout_ms) == WAIT_OBJECT_0) {
        result = GetOverlappedResult(h, &ov, &n, FALSE) ? 1 : -1;
        if (result < 0) usb2lpt_report_error(h, "IOCTL_VLPT_OutIn");
    } else {
        /* No reply: the read is still pending */
        abort_reads(h);
        if (WaitForSingleObject(ov.hEvent, 2000) != WAIT_OBJECT_0)
            fprintf(stderr, "  The pending read did not finish after AbortPipe; closing may hang\n"
                            "  until the adapter is unplugged.\n");
        result = 0;
    }
    if (result == 1) *got = n;
    CloseHandle(ov.hEvent);
    return result;
}

int usb2lpt_drain(HANDLE h)
{
    BYTE reply[USB2LPT_MAX_PACKET];
    DWORD got;
    int thrown = 0;
    /* an IN-only read: no OUT bytes */
    while (thrown < 64 && usb2lpt_transact(h, NULL, 0, reply, &got, 100) == 1) thrown++;
    return thrown;
}
