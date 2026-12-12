/*
 * u48_driver_if.c - the driver interface: the old driver's device
 * (\\.\WINDRVR, a WinDriver device) as the LT48 application sees it
 * (driver interface spec, sections 2 and 3), on top of the USB2LT48
 * session. Exports the Windows calls the application makes on the old
 * driver, with identical signatures (shim spec 5.2, "Normal-DLL mode"):
 *
 *   U48_CreateFileA, U48_CreateFileW, U48_DeviceIoControl, U48_CloseHandle
 *
 * A CreateFile on \\.\WINDRVR returns a real handle to the NUL device (shim
 * spec 5.3); the DLL keeps a table of these. Calls on any other handle or
 * file name go to Windows unchanged, so the hooks can point straight at
 * these functions.
 *
 * Logging: set the environment variable USB2LT48_LOG to a file name to
 * record every call, transfer type and result, and USB2LT48_CAPTURE to a
 * file name for a capture in pcapng (u48_capture.h): the same and more,
 * with the bytes of every buffer and every USB packet. Both also record
 * the device names (\\.\...) the program opens other than \\.\WINDRVR,
 * which go to Windows unchanged, and the IOCTLs it sends on them: a program
 * that wants another driver shows what it wants.
 *
 * Two back ends for the session: the adapter on this PC's USB (u48_usb.c,
 * USB2LPT.SYS), or an LT48 server reached over the LT48 Server RPC Protocol
 * (server/u48_client.c; lt48d next to the adapter). The environment
 * variable USB2LT48_SERVER chooses: HOST or HOST:PORT for an LT48 server, "local"
 * for USB. Without it: the LT48 server at 127.0.0.1:14848 under Wine (which has
 * no USB2LPT.SYS), USB otherwise.
 */
#include "u48_driver_if.h"
#include "u48_usb.h"
#include "u48_guard.h"
#include "u48_client.h"
#include "u48_notice.h"
#include "u48_capture.h"
#include "u48_version.h"            /* build\shim, tools/make_version.py */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if !defined(_M_IX86) && !defined(__i386__)
#error The shim DLL is built for 32-bit x86: LT48WDR.exe and its structures are 32-bit.
#endif

/* ---- WinDriver structures (driver interface spec, section 3) -------------- */
#define DEVTYPE_WINDRVR     (0x8000 + 5432)
#define FUNCTION_WINDRVR    (0x0800 + 0x0101)
#define WINDRVR_IOCTL(n)    CTL_CODE(DEVTYPE_WINDRVR, FUNCTION_WINDRVR + (n), METHOD_NEITHER, FILE_ANY_ACCESS)
#define IOCTL_02_INOUT_PORT         WINDRVR_IOCTL(0x02)
#define IOCTL_03_INOUT_PORT_MACRO   WINDRVR_IOCTL(0x03)
#define IOCTL_0F_WINDRIVER_VERSION  WINDRVR_IOCTL(0x0F)
#define IOCTL_1A_KP_OPEN            WINDRVR_IOCTL(0x1A)
#define IOCTL_1B_KP_CLOSE           WINDRVR_IOCTL(0x1B)
#define IOCTL_1C_KP_CALL            WINDRVR_IOCTL(0x1C)
#define IOCTL_26_SLEEP              WINDRVR_IOCTL(0x26)
#define IOCTL_2A_CARD_UNLOCK_V40    WINDRVR_IOCTL(0x2A)
#define IOCTL_51_DO_LICENSE         WINDRVR_IOCTL(0x51)
#define IOCTL_55_CARD_LOCK_V50      WINDRVR_IOCTL(0x55)

typedef struct {
    DWORD dwVer;
    char cVer[100];
} WD_VERSION;

#define WD_CARD_ITEMS   20
#define ITEM_IO         3

typedef struct {
    DWORD item;
    DWORD fNotSharable;
    union {
        struct {
            DWORD pAddr;
            DWORD dwBytes;
            DWORD dwBar;
        } IO;
        DWORD dwUnion[5];
    } I;
} WD_ITEMS;

typedef struct {
    DWORD dwItems;
    WD_ITEMS Item[WD_CARD_ITEMS];
} WD_CARD;

typedef struct {
    WD_CARD Card;
    DWORD fCheckLockOnly;
    DWORD hCard;
    DWORD dwOptions;
    CHAR cName[32];
    CHAR cDescription[100];
} WD_CARD_REGISTER;

/* driver spec 3.3: 177 DWORDs */
typedef char wd_card_register_size_check[sizeof(WD_CARD_REGISTER) == 177 * 4 ? 1 : -1];

typedef struct {
    DWORD hKernelPlugIn;
    const char *pcDriverName;
    const char *pcDriverPath;
    void *pOpenData;
} WD_KERNEL_PLUGIN;

typedef struct {
    DWORD PortIoBaseAddress;
    DWORD PortInitialTimeout;
} LTPortSpec_t;

typedef struct {
    DWORD hKernelPlugIn;
    DWORD dwMessage;
    void *pData;
    DWORD dwResult;
} WD_KERNEL_PLUGIN_CALL;

typedef struct {
    DWORD dwMicroSeconds;
    DWORD dwOptions;
} WD_SLEEP;

typedef struct {
    DWORD cmdTrans;
    DWORD dwPort;
    DWORD dwBytes;
    DWORD fAutoinc;
    DWORD dwOptions;
    DWORD Data;
} WD_TRANSFER;
#define RP_BYTE 0x0A
#define WP_BYTE 0x0D

typedef struct {
    DWORD ConfigTimeout_BaseAddr;
    WD_VERSION *VersionInfoPtr;
    DWORD ReturnData_ResumeData;
    DWORD PaddingByte;
    DWORD OpcodeByte;
    DWORD ParamByte_1;
    DWORD ParamByte_2;
    DWORD ParamByte_3;
    DWORD unused_20;
    BYTE *BufferPtr;
    WORD TestVecSize;
    WORD RequestSize;
    DWORD CheckFailed;
    BYTE CheckBitsActual;
    BYTE CheckBitsIgnore;
    BYTE unused_32;
    BYTE unused_33;
} LtTransfer_t;

/* The LabTool-48XP's LtTransfer_t (docs/notes/lt48xp-scoping.md): BufferPtr
   is 64 bits, so every field after it is 4 bytes further on. Only for the
   log and the capture: the shim does not run the 48XP's transfers. */
#pragma pack(push, 1)
typedef struct {
    DWORD up_to_buffer[9];          /* as LtTransfer_t, up to unused_20 */
    DWORD BufferPtr;
    DWORD BufferPtrHigh;            /* not used by the 32-bit software */
    WORD TestVecSize;
    WORD RequestSize;
    DWORD CheckFailed;
    BYTE CheckBitsActual;
    BYTE CheckBitsIgnore;
} LtTransferXp_t;
#pragma pack(pop)
typedef char lt_transfer_size_check[sizeof(LtTransfer_t) == 52 ? 1 : -1];
/* a size of its own: the capture's readers tell the layouts apart by it */
typedef char lt_transfer_xp_size_check[sizeof(LtTransferXp_t) == 54 ? 1 : -1];

/* What the application is told (driver spec 3.1 and 4.1.3). It wants a
   framework version of at least 505, and cuts the plug-in text at " for". */
#define FRAMEWORK_VERSION   505
#define FRAMEWORK_TEXT      "WinDriver V5.05 compatible (USB2LT48 shim)"
#define PLUGIN_VERSION      158
#define PLUGIN_VERSION_XP   163     /* the LabTool-48XP's plug-ins */
#define PLUGIN_TEXT         "USB2LT48 shim V1.0 for USB2LT48"   /* shown up to " for": 18 chars, as the original */

/* ---- State ----------------------------------------------------------------- */
#define MAX_HANDLES 8
static HANDLE handles[MAX_HANDLES];
static CRITICAL_SECTION lock;
static int lock_ready;

static U48Usb *usb;
static U48Session session;

/* The remote back end: an LT48 server (see the top of this file) */
#define SERVER_DEFAULT_PORT 14848
static int use_server;              /* chosen in u48_driver_if_init */
static char server_host[256];
static int server_port;
static int remote_session;          /* KP_OPEN done in LT48 server mode, no KP_CLOSE yet */
static U48Client *remote;           /* connected, adapter claimed; NULL after a lost link */
static int remote_ignored;          /* Ignore chosen: no more asking until the next session */
static int remote_adapter_ignored;  /* Ignore chosen for the LT48 server's unplugged adapter */
static DWORD remote_timeout;        /* for entering the mode again after a reconnection */
static int plugins_open;
static int in_transfer;             /* a transfer is running on this session */
static DWORD default_timeout = 20000;
/* The application's printer-port base address (TT 0E/2A, or its card
   lock) and the last byte it wrote to the control register (base + 2):
   bit 1 set drives nReset (pin 14) low (parallel spec, section 3). */
static DWORD port_base;
static int port_base_from_tt;
static DWORD control_written;
static int process_reset_done;  /* the LT48 was reset (or the reset given
                                   up) in an earlier session of this process */
#define CONTROL_REGISTER    2
#define ECR_REGISTER        0x402
/* USB2LT48_ECR = hex byte: what a read of the port's ECP Extended Control
   Register (base + 402h) answers, for experiments with how an application
   picks its port mode. Not set: 0, as every other port read. A write by
   the application replaces it. */
static int ecr_set;
static DWORD ecr_value;
/* USB2LT48_STATUS = hex byte: what a read of the port's status register
   (base + 1) answers. The 48XP's software polls it for a ready programmer
   after its reset (bits 7 and 5 set). Not set: 0, with USB2LT48_XP_ON_LT48
   A0h (every access there waits for the LT48 itself). */
#define STATUS_REGISTER     1
#define EPP_ADDRESS_REGISTER 3
#define EPP_DATA_REGISTER   4
static int status_set;
static DWORD status_value;
#define CONTROL_NRESET      0x02

static FILE *log_file;
static ULONGLONG process_created;   /* FILETIME units (100 ns), 0 if unknown */
static int log_mid_line;            /* the last text written did not end a line */

/* Seconds since the process was created, for the text log: shows where a
   slow start spends its time, Wine's own start-up up to the DLL included. */
static double log_seconds(void)
{
    FILETIME now;
    ULONGLONG t;
    if (!process_created) return 0.0;
    GetSystemTimeAsFileTime(&now);
    t = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
    return t > process_created ? (double)(t - process_created) / 1e7 : 0.0;
}

/* Text for the log file: every line starts with the time since the
   process was created, "[  1.234] " */
static void log_put(const char *text)
{
    while (*text) {
        const char *end = strchr(text, '\n');
        size_t n = end ? (size_t)(end - text) + 1 : strlen(text);
        if (!log_mid_line) fprintf(log_file, "[%7.3f] ", log_seconds());
        fwrite(text, 1, n, log_file);
        log_mid_line = !end;
        text += n;
    }
    fflush(log_file);
}

/* A line for the text log and the capture (a NOTE record; capture records
   carry their own times) */
static void log_printf(const char *format, ...)
{
    char line[1024];
    va_list ap;
    if (!log_file && !u48_capture_on()) return;
    va_start(ap, format);
    _vsnprintf(line, sizeof line - 1, format, ap);
    va_end(ap);
    line[sizeof line - 1] = 0;
    if (log_file) log_put(line);
    u48_capture_note(line);
}

/* A string the application points to, for the log: "(null)" for NULL,
   "(unreadable)" if nothing can be read, cut at size - 1 */
static const char *safe_string(char *dst, DWORD size, const char *p)
{
    DWORD got;
    if (!p) return "(null)";
    got = u48_safe_copy(dst, p, size - 1);
    if (!got) return "(unreadable)";
    dst[got] = 0;
    return dst;
}

/* Up to 64 bytes of a buffer the shim does not know, in hex, to the log */
static void log_hex(const char *what, const void *p, DWORD n)
{
    unsigned char b[64];
    char text[64 * 3 + 1];
    DWORD i, got;
    if (!log_file && !u48_capture_on()) return;
    if (!p) {
        log_printf("  %s: NULL, points to nothing\n", what);
        return;
    }
    got = u48_safe_copy(b, p, n < sizeof b ? n : sizeof b);
    if (!got && n) {
        log_printf("  %s: %p is not readable memory (not followed)\n", what, p);
        return;
    }
    for (i = 0; i < got; i++) sprintf(text + 3 * i, " %02X", b[i]);
    text[3 * got] = 0;
    log_printf("  %s (%lu bytes%s):%s\n", what, (unsigned long)n, got < n ? ", first ones" : "", text);
}

static DWORD options;               /* U48_OPTION_*, from U48_SetOptions */

DWORD WINAPI U48_SetOptions(DWORD new_options)
{
    DWORD old;
    u48_driver_if_init();
    EnterCriticalSection(&lock);
    old = options;
    options = new_options;
    log_printf("U48_SetOptions %08lX\n", (unsigned long)new_options);
    LeaveCriticalSection(&lock);
    return old;
}

/* The LtTransfer_t layout the application uses: the LT48's, or the 48XP's
   (layout_xp). USB2LT48_LAYOUT = LT48 or 48XP sets it; otherwise it follows
   the plug-in opened: LTKPBn and LTKPEn are the 48XP's, LTKPn the LT48's. */
static int layout_xp;
static int layout_fixed;
/* USB2LT48_XP_ON_LT48=1: the 48XP's software against a real LT48 on the
   USB adapter, an experiment. Its transfers are translated to the LT48's
   layout and sent if the guard (u48_guard.h) lets them through; the others
   end as timeouts. Both of its plug-ins reach the same LT48. */
static int xp_on_lt48;
static U48Guard guard;
static int guard_told = -2;             /* the refusal last logged */
/* USB2LT48_VERSION_TEXT with it: the Firmware Version String the software
   gets in place of the LT48's. The shim then reads the LT48's string itself
   as soon as its length has come, and answers the software's reads. Up to
   three texts, separated by '|': for the ports 378h, 3BCh and 278h, which
   the software searches in turn (the last one given for the rest). */
static char version_texts[400];
static const char *version_text = "";   /* for the port in use */
static int version_byte = -1;           /* through the EPP registers: the byte
                                           last returned; -1: ask the LT48 */
static int version_left;                /* bytes of it still to be read (with the 0) */

static void choose_layout(const char *plugin)
{
    char name[100];
    int i;
    if (layout_fixed) return;
    safe_string(name, sizeof name, plugin);
    layout_xp = 0;
    for (i = 0; name[i]; i++)
        if (_strnicmp(name + i, "LTKPB", 5) == 0 || _strnicmp(name + i, "LTKPE", 5) == 0) layout_xp = 1;
    if (layout_xp) log_printf("  a LabTool-48XP plug-in: LtTransfer_t read in the 48XP's layout\n");
}

/* Pass-through (USB2LT48_PASSTHROUGH): the shim takes nothing over. The
   WinDriver device (\\.\WINDRVR, or the name given) goes to the real
   driver, and its calls are recorded as the shim's own are, transfers
   decoded: captures from a machine with the original driver and parallel
   port, to compare with the shim's (tools\u48_capture_compare.py). The
   USB2LPT adapter is not touched. */
static int passthrough;
static char passthrough_name[MAX_PATH];

static int running_under_wine(void)
{
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version") != NULL;
}

/* Chooses the back end from USB2LT48_SERVER: HOST, HOST:PORT, [IPV6]:PORT,
   or "local"; unset: the LT48 server on this machine under Wine, else USB. */
static void choose_back_end(void)
{
    char value[sizeof server_host];
    DWORD n = GetEnvironmentVariableA("USB2LT48_SERVER", value, sizeof value);
    char *colon;
    server_port = SERVER_DEFAULT_PORT;
    if (!n || n >= sizeof value || !value[0]) {
        if (!running_under_wine()) return;
        strcpy(server_host, "127.0.0.1");
        use_server = 1;
        return;
    }
    if (_stricmp(value, "local") == 0 || strcmp(value, "0") == 0) return;
    if (value[0] == '[') {                          /* [IPv6 address]:port */
        char *end = strchr(value, ']');
        if (!end) return;
        *end = 0;
        strcpy(server_host, value + 1);
        if (end[1] == ':') server_port = atoi(end + 2);
    } else if ((colon = strchr(value, ':')) != NULL && !strchr(colon + 1, ':')) {
        *colon = 0;                                 /* host:port */
        strcpy(server_host, value);
        server_port = atoi(colon + 1);
    } else {
        strcpy(server_host, value);                 /* a host (or a bare IPv6 address) */
    }
    if (server_port <= 0 || server_port > 65535) server_port = SERVER_DEFAULT_PORT;
    use_server = 1;
}

void u48_driver_if_init(void)
{
    char path[MAX_PATH];
    DWORD n;
    if (lock_ready) return;
    InitializeCriticalSection(&lock);
    lock_ready = 1;
    if (GetEnvironmentVariableA("USB2LT48_LOG", path, sizeof path) && path[0])
        log_file = fopen(path, "a");
    {
        FILETIME created, unused1, unused2, unused3;
        if (GetProcessTimes(GetCurrentProcess(), &created, &unused1, &unused2, &unused3))
            process_created = ((ULONGLONG)created.dwHighDateTime << 32) | created.dwLowDateTime;
    }
    if (GetEnvironmentVariableA("USB2LT48_PASSTHROUGH", path, sizeof path) && path[0] && strcmp(path, "0")) {
        passthrough = 1;
        strcpy(passthrough_name, strcmp(path, "1") ? path : "\\\\.\\WINDRVR");
    }
    if (GetEnvironmentVariableA("USB2LT48_XP_ON_LT48", path, sizeof path)) xp_on_lt48 = strcmp(path, "1") == 0;
    if (GetEnvironmentVariableA("USB2LT48_XP_RUN", path, sizeof path)) {
        char *p = path, *end;               /* fingerprints, separated by commas */
        int k;
        for (k = 0; k < U48_GUARD_PROGRAMS; k++) {
            guard.allowed[k] = _strtoui64(p, &end, 16);
            if (end == p || *end != ',') break;
            p = end + 1;
        }
    }
    if (GetEnvironmentVariableA("USB2LT48_XP_SUPPLY", path, sizeof path)) {
        int pin = atoi(path);
        if (pin >= 1 && pin <= 48) guard.supply_pin = pin;
    }
    n = GetEnvironmentVariableA("USB2LT48_VERSION_TEXT", version_texts, sizeof version_texts);
    if (n >= sizeof version_texts) version_texts[0] = 0;
    if (xp_on_lt48) {
        status_set = 1;
        status_value = 0xA0;
    }
    if (GetEnvironmentVariableA("USB2LT48_STATUS", path, sizeof path) && path[0]) {
        char *end;
        unsigned long v = strtoul(path, &end, 16);
        if (end != path && !*end && v <= 0xFF) {
            status_set = 1;
            status_value = v;
        }
    }
    if (GetEnvironmentVariableA("USB2LT48_ECR", path, sizeof path) && path[0]) {
        char *end;
        unsigned long v = strtoul(path, &end, 16);
        if (end != path && !*end && v <= 0xFF) {
            ecr_set = 1;
            ecr_value = v;
        }
    }
    if (GetEnvironmentVariableA("USB2LT48_LAYOUT", path, sizeof path) && path[0]) {
        if (_stricmp(path, "48XP") == 0) layout_xp = layout_fixed = 1;
        else if (_stricmp(path, "LT48") == 0) layout_fixed = 1;
    }
    if (!passthrough) choose_back_end();
    u48_capture_init(passthrough ? "pass-through to the real driver"
                     : use_server ? "USB2LT48 through an LT48 server" : "USB2LT48 over USB");
    if (log_file || u48_capture_on()) {
        HANDLE f;
        DWORD size = 0;
        SYSTEMTIME st;
        u48_log = log_printf;
        GetLocalTime(&st);
        log_printf("---- USB2LT48 shim %s loaded%s, %04u-%02u-%02u %02u:%02u:%02u "
                   "(times: seconds since the program started)\n",
                   U48_VER_FULL, u48_capture_on() ? " (capturing)" : "",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        if (xp_on_lt48)
            log_printf("USB2LT48_XP_ON_LT48: the 48XP's software on an LT48, harmless commands, data RAM and FPGA bytes only\n");
        for (n = 0; xp_on_lt48 && n < U48_GUARD_PROGRAMS; n++)
            if (guard.allowed[n])
                log_printf("USB2LT48_XP_RUN: the program with fingerprint %016I64X may be run\n", guard.allowed[n]);
        if (xp_on_lt48 && guard.supply_pin)
            log_printf("USB2LT48_XP_SUPPLY: VCCP, at most 5.5 V, may go to socket pin %d\n", guard.supply_pin);
        if (xp_on_lt48 && version_texts[0])
            log_printf("USB2LT48_VERSION_TEXT: the version string given is \"%s\"\n", version_texts);
        if (status_set) log_printf("USB2LT48_STATUS: the status register reads %02lX\n", (unsigned long)status_value);
        if (ecr_set) log_printf("USB2LT48_ECR: the ECR reads %02lX\n", (unsigned long)ecr_value);
        if (layout_fixed)
            log_printf("USB2LT48_LAYOUT: LtTransfer_t read in the %s layout\n", layout_xp ? "48XP's" : "LT48's");
        if (passthrough)
            log_printf("Pass-through: %s goes to the real driver, recorded; the USB2LPT adapter is not used\n",
                       passthrough_name);
        else if (use_server)
            log_printf("Back end: the LT48 server at %s:%d%s\n", server_host, server_port,
                       running_under_wine() ? " (running under Wine)" : "");
        /* which program, so a report says which version it was */
        if (GetModuleFileNameA(NULL, path, sizeof path)) {
            f = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) {
                size = GetFileSize(f, NULL);
                CloseHandle(f);
            }
            log_printf("Program %s, %lu bytes\n", path, (unsigned long)size);
        }
    }
}

static int find_handle(HANDLE h)
{
    int i;
    if (h == NULL || h == INVALID_HANDLE_VALUE) return -1;
    for (i = 0; i < MAX_HANDLES; i++)
        if (handles[i] == h) return i;
    return -1;
}

/* ---- CreateFile / CloseHandle ------------------------------------------------- */
static void record_open(const char *name, HANDLE h, int taken, DWORD access, DWORD error);
/* The device the shim takes over: \\.\WINDRVR, except in pass-through */
static int is_windrvr_a(const char *name)
{
    return !passthrough && name && _stricmp(name, "\\\\.\\WINDRVR") == 0;
}

static int is_windrvr_w(const wchar_t *name)
{
    return !passthrough && name && _wcsicmp(name, L"\\\\.\\WINDRVR") == 0;
}

/* In pass-through: the device whose calls are decoded as WinDriver's */
static int is_passthrough_name(const char *name)
{
    return passthrough && name && _stricmp(name, passthrough_name) == 0;
}

static HANDLE open_windrvr(void)
{
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, FALSE };       /* not inheritable */
    HANDLE h;
    int i;
    u48_driver_if_init();
    h = CreateFileA("\\\\.\\NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    &sa, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return h;
    EnterCriticalSection(&lock);
    for (i = 0; i < MAX_HANDLES; i++)
        if (!handles[i]) { handles[i] = h; break; }
    LeaveCriticalSection(&lock);
    if (i == MAX_HANDLES) {
        CloseHandle(h);
        SetLastError(ERROR_TOO_MANY_OPEN_FILES);
        return INVALID_HANDLE_VALUE;
    }
    log_printf("CreateFile \\\\.\\WINDRVR -> %p\n", (void *)h);
    record_open("\\\\.\\WINDRVR", h, 1, GENERIC_READ | GENERIC_WRITE, 0);
    return h;
}

/* ---- Other devices: passed to Windows, recorded -------------------------------------- */
/* Device names (\\.\...) other than \\.\WINDRVR go to Windows unchanged;
   with a log or a capture their opens, IOCTLs and closes are recorded, so
   a program that wants another driver (a later WinDriver, or a later
   LabTool-48's own) shows its name and what it sends. */
#define MAX_OTHERS 16
static HANDLE others[MAX_OTHERS];
static int others_windriver[MAX_OTHERS];    /* the real WinDriver device (pass-through) */

static int is_device_name_a(const char *name)
{
    return name && !strncmp(name, "\\\\.\\", 4);
}

static int is_device_name_w(const wchar_t *name)
{
    return name && !wcsncmp(name, L"\\\\.\\", 4);
}

static int find_other(HANDLE h)
{
    int i;
    if (h == NULL || h == INVALID_HANDLE_VALUE) return -1;
    for (i = 0; i < MAX_OTHERS; i++)
        if (others[i] == h) return i;
    return -1;
}

static void record_open(const char *name, HANDLE h, int taken, DWORD access, DWORD error)
{
    if (u48_capture_on()) {
        u48_cap_start(U48_CAP_OPEN, u48_capture_call());
        u48_cap_u32((DWORD)(ULONG_PTR)h);
        u48_cap_u32((DWORD)taken);
        u48_cap_u32(access);
        u48_cap_u32(error);
        u48_cap_text(name);
        u48_cap_send();
    }
    if (!taken)
        log_printf("CreateFile %s (%s) -> %p%s\n", name,
                   is_passthrough_name(name) ? "pass-through: the real driver" : "not the shim's: to Windows",
                   (void *)h, h == INVALID_HANDLE_VALUE ? ", failed" : "");
}

static HANDLE open_other(const char *name, DWORD access, HANDLE h)
{
    DWORD error = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    int i;
    u48_driver_if_init();
    if (!log_file && !u48_capture_on()) return h;
    EnterCriticalSection(&lock);
    if (h != INVALID_HANDLE_VALUE)
        for (i = 0; i < MAX_OTHERS; i++)
            if (!others[i]) {
                others[i] = h;
                others_windriver[i] = is_passthrough_name(name);
                break;
            }
    record_open(name, h, 0, access, error);
    LeaveCriticalSection(&lock);
    SetLastError(error);
    return h;
}

HANDLE WINAPI U48_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                              DWORD disposition, DWORD flags, HANDLE template_file)
{
    /* FILE_FLAG_OVERLAPPED is accepted and ignored (shim spec 5.4) */
    if (is_windrvr_a(name)) return open_windrvr();
    if (is_device_name_a(name))
        return open_other(name, access, CreateFileA(name, access, share, sa, disposition, flags, template_file));
    return CreateFileA(name, access, share, sa, disposition, flags, template_file);
}

HANDLE WINAPI U48_CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                              DWORD disposition, DWORD flags, HANDLE template_file)
{
    if (is_windrvr_w(name)) return open_windrvr();
    if (is_device_name_w(name)) {
        HANDLE h = CreateFileW(name, access, share, sa, disposition, flags, template_file);
        DWORD error = GetLastError();
        char utf8[600];
        if (!WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, sizeof utf8, NULL, NULL))
            strcpy(utf8, "(name not convertible)");
        SetLastError(error);
        return open_other(utf8, access, h);
    }
    return CreateFileW(name, access, share, sa, disposition, flags, template_file);
}

/* ---- The idle watcher ------------------------------------------------------------ */
/* While a session is open, a thread looks at the adapter twice a second
   when no IOCTL is running (u48_usb_idle): a disconnect is noticed, and the
   adapter connected again, before the application's next transfer. It only
   tries the lock, so it never waits for a transfer or for the thread that
   closes the session. It must not end while reads it posted (after a
   reconnection) are pending: USB2LPT.SYS cannot cancel them. So it is
   stopped only after u48_usb_close has finished them. */
#define WATCH_INTERVAL_MS 500
static HANDLE watcher, watcher_stop;

static DWORD WINAPI watch(void *module)
{
    while (WaitForSingleObject(watcher_stop, WATCH_INTERVAL_MS) == WAIT_TIMEOUT) {
        if (!TryEnterCriticalSection(&lock)) continue;
        if (usb && !in_transfer) u48_usb_idle(usb);
        LeaveCriticalSection(&lock);
    }
    /* The thread holds a reference to the DLL, so a FreeLibrary cannot
       unload the code it runs in; it gives it back as it ends. */
    FreeLibraryAndExitThread((HMODULE)module, 0);   /* does not return */
}

static void start_watcher(void)
{
    HMODULE self = NULL;
    if (watcher) return;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void *)watch, &self)) {
        log_printf("The idle watcher was not started (Win32 error %lu)\n", (unsigned long)GetLastError());
        return;
    }
    watcher_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (watcher_stop) watcher = CreateThread(NULL, 0, watch, self, 0, NULL);
    if (!watcher) {
        log_printf("The idle watcher was not started (Win32 error %lu)\n", (unsigned long)GetLastError());
        FreeLibrary(self);
        if (watcher_stop) CloseHandle(watcher_stop);
        watcher_stop = NULL;
    }
}

/* wait = 0 from DllMain: a thread cannot end while the loader lock is held
   (and at process exit it has been ended already). */
static void stop_watcher(int wait)
{
    if (watcher) {
        SetEvent(watcher_stop);
        if (wait) WaitForSingleObject(watcher, 2000);
        CloseHandle(watcher);
        watcher = NULL;
    }
    if (watcher_stop) {
        CloseHandle(watcher_stop);
        watcher_stop = NULL;
    }
}

static int in_detach;               /* close_session called from DllMain */

static void close_remote(void);
static void xp_make_safe(const char *why);

static void close_session(void)
{
    if (remote_session) {
        close_remote();
        return;
    }
    if (!usb) return;
    /* The reset was done or given up (not still waiting for the Driver
       Board): later sessions of this process do not reset again. */
    if (!session.reset_pending) process_reset_done = 1;
    if (xp_on_lt48 && !session.reset_pending) xp_make_safe("the session closes");
    u48_session_leave(&session);
    log_printf("Session closed: %lu transfers, %lu with errors\n",
               (unsigned long)session.transfers, (unsigned long)session.errors);
    u48_usb_close(usb);             /* finishes every posted read */
    usb = NULL;
    plugins_open = 0;
    stop_watcher(!in_detach);
}

void u48_driver_if_shutdown(int process_exit)
{
    int locked;
    if (!lock_ready) return;
    /* A thread killed while it held the lock leaves it owned for ever. */
    locked = process_exit ? TryEnterCriticalSection(&lock) : (EnterCriticalSection(&lock), 1);
    in_detach = 1;
    if (usb || remote_session) {
        log_printf("Process ending with the plug-in still open: closing the session\n");
        close_session();
    }
    stop_watcher(0);
    if (locked) LeaveCriticalSection(&lock);
    if (log_file) {
        fclose(log_file);
        log_file = NULL;
    }
    u48_capture_close();
}

static void record_close(HANDLE h, int taken)
{
    if (!u48_capture_on()) return;
    u48_cap_start(U48_CAP_CLOSE, u48_capture_call());
    u48_cap_u32((DWORD)(ULONG_PTR)h);
    u48_cap_u32((DWORD)taken);
    u48_cap_send();
}

BOOL WINAPI U48_CloseHandle(HANDLE h)
{
    int i, more = 0;
    if (lock_ready) {
        EnterCriticalSection(&lock);
        i = find_handle(h);
        if (i >= 0) {
            /* out of the table before the handle is really closed: Windows
               may reuse the value at once */
            handles[i] = NULL;
            for (i = 0; i < MAX_HANDLES; i++) more |= handles[i] != NULL;
            if (!more) close_session();
            log_printf("CloseHandle %p\n", (void *)h);
            record_close(h, 1);
        } else if ((i = find_other(h)) >= 0) {
            others[i] = NULL;
            others_windriver[i] = 0;
            log_printf("CloseHandle %p (not the shim's)\n", (void *)h);
            record_close(h, 0);
        }
        LeaveCriticalSection(&lock);
    }
    return CloseHandle(h);
}

/* ---- The kernel plug-in -------------------------------------------------------- */
static void show_problem(const char *text)
{
    log_printf("Problem: %s\n", text);
    MessageBoxA(NULL, text, "USB2LT48", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
}

/* A disconnect recovered without asking (u48_usb.c). */
static void tell(const char *text)
{
    int r = u48_tell(text);         /* returns at once; the box waits for OK */
    if (r > 0) log_printf("Telling: %s\n", text);
    else if (r == 0) log_printf("Telling: not shown, the earlier box is still open\n");
    else log_printf("Telling: the box could not be shown (Win32 error %lu)\n", (unsigned long)GetLastError());
}

/* While no adapter is connected: Retry or Ignore (u48_usb.c asks). */
static int ask_retry(const char *text)
{
    int retry;
    log_printf("Asking: %s\n", text);
    retry = u48_ask_retry_ignore(text, u48_usb_adapter_present);
    log_printf("Answer: %s\n", retry == 2 ? "Retry (pressed by itself)" : retry ? "Retry" : "Ignore");
    return retry;
}

/* The adapter is held by another program (u48_usb.c, or an LT48 server
   answering IN_USE or not answering at all): Abort, Retry or Ignore.
   Abort ends the program here, before it has used the hardware: a copy
   started by mistake while the first one runs. */
static int ask_in_use(const char *text)
{
    int answer;
    log_printf("Asking: %s\n", text);
    answer = u48_ask_abort_retry_ignore(text);
    log_printf("Answer: %s\n", answer < 0 ? "Abort: ending the program" : answer ? "Retry" : "Ignore");
    if (answer < 0) ExitProcess(1);
    return answer;
}

/* Several adapters and none remembered (u48_usb.c asks which). */
static int confirm(const char *text)
{
    int yes;
    log_printf("Asking: %s\n", text);
    yes = u48_confirm(text);
    log_printf("Answer: %s\n", yes ? "Yes" : "No");
    return yes;
}

static const char RESET_FAILED_TEXT[] =
    "The LabTool-48 did not restart when it was reset through the USB2LT48 Driver Board. "
    "It may not work correctly; if it does not, switch it off and on again.";

/* What entering USB2LT48_MODE answered, for the user (both back ends) */
static void report_enter(int rc)
{
    switch (rc) {
    case RC_SUCCESS: break;
    case RC_LT48_RESET_FAILED:
        show_problem(RESET_FAILED_TEXT);
        break;
    case RC_NO_DRIVER_BOARD:
        show_problem("The USB2LT48 Driver Board was not found on the USB2LPT adapter. "
                     "The board stays unpowered; the next transfer tries again.");
        break;
    case RC_LT48_UNPOWERED:
        show_problem("The LabTool-48 seems to be switched off (Driver Board found). "
                     "The next transfer tries again.");
        break;
    case RC_EXTENSION_CORRUPT:
        show_problem("The USB2LT48 firmware extension in the USB2LPT adapter is damaged "
                     "(its checksum does not match), and loading it again did not help. "
                     "The Driver Board was switched off. Unplug the adapter and plug it in again.");
        break;
    default:
        show_problem("The USB2LPT adapter did not accept USB2LT48_MODE.");
        break;
    }
}

/* ---- The remote back end: an LT48 server over the LT48 Server RPC Protocol ----------- */
/* The LT48 server owns the adapter, the extension and the session; the shim
   sends it hello, claim and enter at KP_OPEN, every hardware TT as a
   transfer, TT 0F/2B, reset_lt48 when the application asserts nReset, and
   release at KP_CLOSE. A lost link is a USB fault seen from here: the
   transfer times out at its first wait (as a pulled cable would look), and
   the next one connects again, asking Retry / Ignore while the LT48 server or
   its adapter is missing. After Ignore the session runs without it (every
   transfer a first-wait timeout) until the next KP_OPEN. */

/* Retry / Ignore for the remote back end. Nothing presses Retry by itself:
   probing the LT48 server would take its one client connection. */
static int ask_retry_remote(const char *text)
{
    int retry;
    log_printf("Asking: %s\n", text);
    retry = u48_ask_retry_ignore(text, NULL);
    log_printf("Answer: %s\n", retry ? "Retry" : "Ignore");
    return retry;
}

/* After a failed call: if the link has failed, close it (the next transfer
   connects again). */
static void check_remote_link(const char *what)
{
    if (!remote || !u48c_link_failed(remote)) return;
    log_printf("LT48 server %s:%d: the link failed (%s); the next transfer connects again\n",
               server_host, server_port, what);
    u48c_close(remote);
    remote = NULL;
}

/* Connects to the LT48 server, claims an adapter and enters USB2LT48_MODE
   (with an LT48 reset if reset_lt48). Asks Retry / Ignore while there is
   no LT48 server or no adapter; a refusal it cannot fix is told once, and counts
   as Ignore. Returns 1 if connected. */
static int remote_connect(int reset_lt48)
{
    char why[400], name[MAX_PATH + 40], text[600];
    const char *program;
    if (remote) return 1;
    if (remote_ignored) return 0;
    GetModuleFileNameA(NULL, name, sizeof name);
    program = strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name;
    _snprintf(text, sizeof text, "usb2lt48.dll %s in %s", U48_VER_FULL, program);
    text[sizeof text - 1] = 0;
    strcpy(name, text);
    if (GetEnvironmentVariableA("USB2LT48_EXTENSION", why, sizeof why))
        log_printf("USB2LT48_EXTENSION is not used with an LT48 server: it loads its own extension\n");

    for (;;) {
        MpWriter w;
        U48Reply r;
        int ok, code;
        U48Client *c = u48c_connect(server_host, server_port, name, why, sizeof why);
        if (!c) {
            log_printf("LT48 server %s:%d: %s\n", server_host, server_port, why);
            _snprintf(text, sizeof text,
                      "No LT48 server answers at %s:%d (%s).\n\n"
                      "Abort: end this program.\n"
                      "Retry: connect again (start lt48d there first).\n"
                      "Ignore: carry on without it.", server_host, server_port, why);
            text[sizeof text - 1] = 0;
            if (ask_in_use(text)) continue;
            remote_ignored = 1;
            return 0;
        }

        /* claim: any free adapter */
        mp_w_init(&w);
        mp_w_array(&w, 2);
        mp_w_str(&w, "");
        mp_w_map(&w, 1);
        mp_w_str(&w, "force_firmware");
        mp_w_bool(&w, GetEnvironmentVariableA("USB2LT48_FORCE_FIRMWARE", why, sizeof why) && strcmp(why, "0") != 0);
        ok = u48c_call(c, "claim", &w, &r);
        mp_w_free(&w);
        code = ok ? r.code : -1;
        if (ok && !code) {
            const MpVal *id = mp_map_get(r.result, "instance_id");
            log_printf("LT48 server %s:%d: claimed %.*s\n", server_host, server_port,
                       id && id->type == MP_STR ? (int)id->u.s.len : 0, id ? (const char *)id->u.s.p : "");
            u48c_reply_free(&r);
        } else {
            log_printf("LT48 server %s:%d: claim failed: %s (code %d)\n", server_host, server_port, r.text, code);
            if (code == U48C_NO_ADAPTER || code == U48C_IN_USE || code == -1) {
                _snprintf(text, sizeof text,
                          code == U48C_NO_ADAPTER
                          ? "No supported USB2LPT 1.7 (FX2) adapter is plugged in at the LT48 server "
                            "(%s:%d).\n\nPlug it in there, then press Retry.\nIgnore: carry on without it."
                          : code == U48C_IN_USE
                          ? "The LT48 server (%s:%d) says the adapter is in use: %s\n\n"
                            "Abort: end this program (perhaps it was started twice).\n"
                            "Retry: try again.\nIgnore: carry on without the adapter."
                          : "The link to the LT48 server (%s:%d) failed: %s\n\n"
                            "Is lt48d still running?\n"
                            "Retry: connect again.\nIgnore: carry on without it.",
                          server_host, server_port, r.text);
                text[sizeof text - 1] = 0;
                u48c_reply_free(&r);
                u48c_close(c);
                if (code == U48C_IN_USE ? ask_in_use(text) : ask_retry_remote(text)) continue;
            } else {
                _snprintf(text, sizeof text, "The LT48 server (%s:%d) could not take the adapter: %s",
                          server_host, server_port, r.text);
                text[sizeof text - 1] = 0;
                u48c_reply_free(&r);
                u48c_close(c);
                show_problem(text);
            }
            remote_ignored = 1;
            return 0;
        }

        /* enter, with the LT48 reset for the first session of the process */
        mp_w_init(&w);
        mp_w_array(&w, 1);
        mp_w_map(&w, 2);
        mp_w_str(&w, "reset_lt48"); mp_w_bool(&w, reset_lt48);
        mp_w_str(&w, "busy_duration_timeout"); mp_w_int(&w, remote_timeout);
        ok = u48c_call(c, "enter", &w, &r);
        mp_w_free(&w);
        if (!ok || r.code) {
            log_printf("LT48 server %s:%d: enter failed: %s (code %d)\n", server_host, server_port, r.text,
                       ok ? r.code : -1);
            u48c_reply_free(&r);
            u48c_close(c);
            _snprintf(text, sizeof text, "The LT48 server (%s:%d) did not enter USB2LT48_MODE.\n\n"
                      "Retry: connect again.\nIgnore: carry on without it.", server_host, server_port);
            text[sizeof text - 1] = 0;
            if (ask_retry_remote(text)) continue;
            remote_ignored = 1;
            return 0;
        }
        {
            int rc = (int)mp_get_int(r.result, "return_code", -1);
            log_printf("LT48 server %s:%d: entering USB2LT48_MODE%s: %d\n", server_host, server_port,
                       reset_lt48 ? " with an LT48 reset" : "", rc);
            u48c_reply_free(&r);
            remote = c;
            /* the reset was made or given up: later sessions do not reset */
            if (reset_lt48 && (rc == RC_SUCCESS || rc == RC_LT48_RESET_FAILED)) process_reset_done = 1;
            report_enter(rc);
        }
        return 1;
    }
}

/* TT 0F/2B in LT48 server mode: the timeout for the transfers that follow */
static void set_remote_timeout(int tt, DWORD timeout)
{
    char problem[400];
    remote_timeout = timeout;
    if (!remote || in_transfer) return;
    if (!u48c_set_timeout(remote, tt, timeout, problem, sizeof problem)) {
        log_printf("LT48 server: %s\n", problem);
        check_remote_link("timeout");
    }
}

/* KP_CLOSE in LT48 server mode: release the adapter and close the link */
static void close_remote(void)
{
    if (remote) {
        U48Reply r;
        if (u48c_call(remote, "release", NULL, &r)) u48c_reply_free(&r);
        u48c_close(remote);
        remote = NULL;
    }
    log_printf("Session closed (LT48 server %s:%d)\n", server_host, server_port);
    remote_session = 0;
    remote_ignored = 0;
    remote_adapter_ignored = 0;
    plugins_open = 0;
}

static void kp_open(WD_KERNEL_PLUGIN *kp)
{
    char why[300];
    DWORD timeout = default_timeout;
    if (kp->pOpenData) {
        timeout = ((LTPortSpec_t *)kp->pOpenData)->PortInitialTimeout;
        if (!port_base_from_tt && ((LTPortSpec_t *)kp->pOpenData)->PortIoBaseAddress)
            port_base = ((LTPortSpec_t *)kp->pOpenData)->PortIoBaseAddress;
    }
    {
        char name[100], path[MAX_PATH];
        log_printf("KP_OPEN %s, timeout %lu\n", safe_string(name, sizeof name, kp->pcDriverName),
                   (unsigned long)timeout);
        if (kp->pcDriverPath)
            log_printf("  plug-in path %s\n", safe_string(path, sizeof path, kp->pcDriverPath));
        choose_layout(kp->pcDriverName);
    }
    if (layout_xp && (!xp_on_lt48 || use_server)) {
        /* Another programmer: no adapter or LT48 server is opened and
           nothing is sent; the application's calls are only recorded */
        log_printf("  record only: the adapter is not used, every transfer ends as a timeout\n");
    } else if (use_server && !remote_session) {
        remote_session = 1;
        remote_timeout = timeout;
        remote_connect(!process_reset_done && !(options & U48_OPTION_NO_LT48_RESET));
    } else if (!usb && !remote_session) {
        int rc;
        usb = u48_usb_open(ask_retry, ask_in_use, tell, confirm, why, sizeof why);
        if (!usb) {
            if (why[0]) show_problem(why);
            kp->hKernelPlugIn = 0;
            return;
        }
        u48_session_init(&session, u48_usb_transport(usb), MODE_USB2LT48 | MODE_DRIVER_POWER, timeout);
        /* The first session of the process starts with a confirmed hard
           reset of the LT48 (shim spec 5.7, LT48_RESET; about 0.6 s), so
           it does not depend on the state an earlier program left it in.
           Later sessions of the same process do not: the old driver never
           touched the LT48 at KP_OPEN, and what the application loaded
           into it (soft opcodes, an FPGA configuration) must survive a
           KP_CLOSE and KP_OPEN. */
        if (!process_reset_done && !(options & U48_OPTION_NO_LT48_RESET))
            u48_session_request_reset(&session);
        u48_guard_reset(&guard);
        version_left = 0;
        version_byte = -1;
        rc = u48_session_enter(&session);
        /* Perhaps an adapter used as a printer port: try the others */
        while (rc == RC_NO_DRIVER_BOARD && u48_usb_has_next(usb)) {
            int found;
            u48_session_leave(&session);
            found = u48_usb_next(usb);
            rc = u48_session_enter(&session);
            if (!found) break;
        }
        if (rc == RC_SUCCESS || rc == RC_LT48_UNPOWERED || rc == RC_LT48_RESET_FAILED) u48_usb_keep(usb);
        report_enter(rc);
        start_watcher();
    } else if (usb) {
        u48_session_set_timeout(&session, timeout);
    } else if (remote_session) {
        set_remote_timeout(0x0F, timeout);
    }
    plugins_open++;
    /* any non-zero value: the application passes it back unchanged */
    kp->hKernelPlugIn = (DWORD)plugins_open;
}

/* For the capture: the class of a TT (u48_capture.h, TT_BEGIN) */
static int tt_class(int tt)
{
    switch (tt) {
    case 0x0E: case 0x2A: case 0x0F: case 0x2B: case 0x13: case 0x2F: return 2;
    case 0x46: case 0x47: case 0x48: case 0x49: case 0x4A:
        return layout_xp ? 1 : 0;               /* new with the 48XP */
    default: return u48_is_hardware_tt(tt) ? 1 : 0;
    }
}

/* Copies the application's LtTransfer_t, in either layout, into the LT48's.
   raw (sizeof(LtTransferXp_t) bytes, the larger) gets the bytes as they are.
   Returns 1, or 0 with *t cleared if it is not readable. */
static DWORD lt_raw_size(void)
{
    return layout_xp ? sizeof(LtTransferXp_t) : sizeof(LtTransfer_t);
}

static int read_lt_transfer(LtTransfer_t *t, BYTE *raw, const void *from)
{
    memset(t, 0, sizeof *t);
    if (u48_safe_copy(raw, from, lt_raw_size()) != lt_raw_size()) return 0;
    if (!layout_xp) {
        memcpy(t, raw, sizeof *t);
    } else {
        LtTransferXp_t x;
        memcpy(&x, raw, sizeof x);
        memcpy(t, x.up_to_buffer, sizeof x.up_to_buffer);
        t->BufferPtr = (BYTE *)(ULONG_PTR)x.BufferPtr;
        t->TestVecSize = x.TestVecSize;
        t->RequestSize = x.RequestSize;
        t->CheckFailed = x.CheckFailed;
        t->CheckBitsActual = x.CheckBitsActual;
        t->CheckBitsIgnore = x.CheckBitsIgnore;
    }
    return 1;
}

/* ---- Transfers in the log and the capture (shim and pass-through) ------------ */
/* The capture of one transfer: TT_BEGIN before it runs, TT_END after. The
   application's LtTransfer_t and buffer are read through u48_safe_copy
   only. The buffer is taken only as far as the TT can reach (the core
   knows, from the fields before the call), so a TT that does not use it,
   and whose BufferPtr may never have been set, records nothing; an
   undefined TT records up to 64 bytes in TT_BEGIN, in case they mean
   something. */
typedef struct {
    DWORD call;                     /* 0: not capturing */
    DWORD extent, n_before;
    BYTE *buffer_in;
    unsigned char *before;          /* the buffer over the extent, before (malloc) */
    unsigned request_size_in;
} TtCapture;

static void tt_begin(TtCapture *c, const WD_KERNEL_PLUGIN_CALL *call)
{
    LtTransfer_t t;
    BYTE raw[sizeof(LtTransferXp_t)];
    int tt = (int)call->dwMessage, cls = tt_class(tt);
    int have = read_lt_transfer(&t, raw, call->pData);
    memset(c, 0, sizeof *c);
    c->buffer_in = t.BufferPtr;
    c->request_size_in = t.RequestSize;
    if (have && cls == 0) {
        log_printf("TT %02X: not defined; BufferPtr %p\n", tt, (void *)t.BufferPtr);
        log_hex("LtTransfer_t", raw, lt_raw_size());
        log_hex("at BufferPtr (may never have been set)", t.BufferPtr, 64);
    }
    if (!u48_capture_on()) return;
    if (have && cls == 1) {
        U48Transfer x;
        memset(&x, 0, sizeof x);
        x.return_data = t.ReturnData_ResumeData;
        x.opcode_byte = (u8)t.OpcodeByte;
        x.padding_byte = (u8)t.PaddingByte;
        x.buffer = t.BufferPtr;
        x.test_vec_size = t.TestVecSize;
        x.request_size = t.RequestSize;
        /* 46h / 47h: test vectors like 34h and its resume 41h */
        c->extent = u48_buffer_extent(tt == 0x46 ? 0x34 : tt == 0x47 ? 0x41 : tt, &x);
    }
    c->call = u48_capture_call();
    u48_cap_start(U48_CAP_TT_BEGIN, c->call);
    u48_cap_u32(call->hKernelPlugIn);
    u48_cap_u32(call->dwMessage);
    u48_cap_u32((DWORD)cls);
    u48_cap_sized(call->pData, lt_raw_size());
    u48_cap_u32(c->extent);
    u48_cap_sized(have ? t.BufferPtr : NULL, cls == 0 ? 64 : 0);
    u48_cap_send();
    if (c->extent) {
        DWORD n = c->extent < 65536 ? c->extent : 65536;
        c->before = malloc(n);
        if (c->before) c->n_before = u48_safe_copy(c->before, c->buffer_in, n);
    }
}

static void tt_end(TtCapture *c, const WD_KERNEL_PLUGIN_CALL *call)
{
    LtTransfer_t t;
    BYTE raw[sizeof(LtTransferXp_t)];
    int tt = (int)call->dwMessage;
    if (read_lt_transfer(&t, raw, call->pData))
        log_printf("TT %02X op %02X p %02X %02X %02X pad %02X rs %u vs %u -> %lu rd %08lX rs %u cf %lu\n",
                   tt, (unsigned)t.OpcodeByte & 0xFF, (unsigned)t.ParamByte_1 & 0xFF,
                   (unsigned)t.ParamByte_2 & 0xFF, (unsigned)t.ParamByte_3 & 0xFF,
                   (unsigned)t.PaddingByte & 0xFF, c->request_size_in,
                   (unsigned)t.TestVecSize, (unsigned long)call->dwResult,
                   (unsigned long)t.ReturnData_ResumeData, (unsigned)t.RequestSize,
                   (unsigned long)t.CheckFailed);
    else
        log_printf("TT %02X -> %lu (LtTransfer_t not readable)\n", tt, (unsigned long)call->dwResult);
    if (c->call) {
        /* the buffer over the TT's extent (cut at 64 KB, or where it stops
           being readable), before and after */
        DWORD n = c->n_before;
        unsigned char *after = n ? malloc(n) : NULL;
        n = after ? u48_safe_copy(after, c->buffer_in, n) : 0;   /* still readable after the call? */
        u48_cap_start(U48_CAP_TT_END, c->call);
        u48_cap_u32(call->dwMessage);
        u48_cap_u32(call->dwResult);
        u48_cap_sized(call->pData, lt_raw_size());
        u48_cap_u32(c->extent);
        u48_cap_u32(n);
        u48_cap_bytes(c->before, n);
        u48_cap_bytes(after, n);
        u48_cap_send();
        free(after);
    }
    free(c->before);
    c->before = NULL;
}
/* Is the LT48 server's adapter plugged in (status "connected")? Also run by
   the Retry box's watcher thread while this thread waits in the box and
   leaves the link alone; the LT48 server connects the adapter again by itself
   as soon as it is back. */
static int remote_adapter_present(void)
{
    U48Reply r;
    int connected = 0;
    if (!remote || u48c_link_failed(remote)) return 0;
    if (u48c_call(remote, "status", NULL, &r)) {
        if (!r.code) connected = mp_get_bool(r.result, "connected", 0);
        u48c_reply_free(&r);
    }
    return connected;
}

/* Retry / Ignore while the LT48 server's adapter is unplugged: Retry presses
   itself when it is back. Returns 2 (pressed by itself), 1 (clicked), 0
   (Ignore). */
static int ask_remote_adapter(const char *first)
{
    char text[700];
    int answer;
    _snprintf(text, sizeof text, first, server_host, server_port);
    text[sizeof text - 1] = 0;
    log_printf("Asking: %s\n", text);
    in_transfer = 1;                /* window messages may call in while the box is open */
    answer = u48_ask_retry_ignore(text, remote_adapter_present);
    in_transfer = 0;
    log_printf("Answer: %s\n", answer == 2 ? "Retry (pressed by itself)" : answer ? "Retry" : "Ignore");
    return answer;
}

static const char REMOTE_UNPLUGGED_TEXT[] =
    "The USB2LPT adapter at the LT48 server (%s:%d) is unplugged.\n\n"
    "Plug it in there: the USB2LT48 shim carries on by itself (Retry).\n"
    "Ignore: carry on without it. Transfers fail until it is plugged in again.";
static const char REMOTE_LOST_TEXT[] =
    "The USB2LPT adapter at the LT48 server (%s:%d) was disconnected. The operation in "
    "progress failed, and data may have been corrupted: if a device was being programmed, "
    "verify it or program it again.\n\n"
    "Plug it in there: the USB2LT48 shim carries on by itself (Retry).\n"
    "Ignore: carry on without it. Transfers fail until it is plugged in again.";
static const char REMOTE_RECOVERED_TEXT[] =
    "The USB link to the USB2LPT adapter at the LT48 server was interrupted (a bumped "
    "cable?) and has been recovered.\n\n"
    "The operation in progress failed, and data may have been corrupted. "
    "If a device was being programmed, verify it or program it again.";

/* The adapter went during a transfer (adapter_lost, draft 5.8.2): the
   transfer has returned its timeout. As with USB: wait until it is back
   or Ignore, and if it came back without a click on Retry, say what
   happened. */
static void remote_adapter_lost(void)
{
    const char *text = REMOTE_LOST_TEXT;
    int answer;
    log_printf("LT48 server %s:%d: the adapter was lost during the transfer\n", server_host, server_port);
    if (remote_adapter_present()) {
        log_printf("LT48 server %s:%d: the adapter is back already\n", server_host, server_port);
        show_problem(REMOTE_RECOVERED_TEXT);
        return;
    }
    if (remote_adapter_ignored) return;
    for (;;) {
        answer = ask_remote_adapter(text);
        if (!answer) {
            remote_adapter_ignored = 1;
            return;
        }
        check_remote_link("status");
        if (!remote) return;        /* the next transfer connects again and asks */
        if (remote_adapter_present()) {
            if (answer == 2) show_problem(REMOTE_RECOVERED_TEXT);
            return;
        }
        text = REMOTE_UNPLUGGED_TEXT;
    }
}

/* A hardware TT in LT48 server mode. The application's LtTransfer_t gets only
   the fields the transfer wrote (U48Transfer.written, the client keeps the
   rest), so it ends up as with the session in-process. An unplugged
   adapter at the LT48 server (NO_ADAPTER: nothing was done) is asked about, and
   the transfer sent again on Retry; after Ignore it is a first-wait
   timeout, without asking, until the adapter is back. */
static void remote_transfer(WD_KERNEL_PLUGIN_CALL *call, LtTransfer_t *t, int tt)
{
    U48Transfer x;
    char problem[400];
    int code;
    /* called again from inside a transfer (window messages while a box is
       open): a first-wait timeout, as with USB */
    if (in_transfer) {
        call->dwResult = tt < TT_GEN2_FIRST ? 0 : 2;
        return;
    }
    /* connect again after a lost link (asks while the LT48 server is missing) */
    if (!remote) {
        in_transfer = 1;
        remote_connect(0);
        in_transfer = 0;
        if (!remote) {
            call->dwResult = tt < TT_GEN2_FIRST ? 0 : 2;
            return;
        }
    }
    for (;;) {
        memset(&x, 0, sizeof x);
        x.return_data = t->ReturnData_ResumeData;
        x.padding_byte = (u8)t->PaddingByte;
        x.opcode_byte = (u8)t->OpcodeByte;
        x.param[0] = (u8)t->ParamByte_1;
        x.param[1] = (u8)t->ParamByte_2;
        x.param[2] = (u8)t->ParamByte_3;
        x.buffer = t->BufferPtr;
        x.test_vec_size = t->TestVecSize;
        x.request_size = t->RequestSize;
        x.check_failed = t->CheckFailed;
        x.check_bits_actual = t->CheckBitsActual;
        x.check_bits_ignore = t->CheckBitsIgnore;
        in_transfer = 1;
        call->dwResult = u48c_transfer(remote, tt, &x, problem, sizeof problem);
        in_transfer = 0;
        code = u48c_transfer_code(remote);
        if (problem[0] && (code != U48C_NO_ADAPTER || !remote_adapter_ignored))
            log_printf("LT48 server: %s\n", problem);
        if (code != U48C_NO_ADAPTER || remote_adapter_ignored) break;
        if (!ask_remote_adapter(REMOTE_UNPLUGGED_TEXT)) {
            remote_adapter_ignored = 1;
            break;
        }
        check_remote_link("status");
        if (!remote) break;         /* a first-wait timeout; the next transfer connects again */
    }
    if (remote && !code) {
        if (u48c_adapter_lost(remote)) remote_adapter_lost();
        else remote_adapter_ignored = 0;   /* it ran: ask again next time it is missing */
    }
    if (problem[0]) check_remote_link("transfer");
    if (x.written & (U48_WROTE_RETURN_DATA | U48_WROTE_RESUME_DATA)) t->ReturnData_ResumeData = x.return_data;
    if (x.written & U48_WROTE_REQUEST_SIZE) t->RequestSize = x.request_size;
    if (x.written & U48_WROTE_CHECK_FAILED) t->CheckFailed = x.check_failed;
    if (x.written & U48_WROTE_CHECK_BITS_ACTUAL) t->CheckBitsActual = x.check_bits_actual;
    t->BufferPtr += x.buffer_advance;
}

/* The text for the port in use: version_text */
static void choose_version_text(void)
{
    static char chosen[128];
    const char *p = version_texts, *end;
    int skip = port_base == 0x3BC ? 1 : port_base == 0x278 ? 2 : 0;
    size_t n;
    while (skip-- && (end = strchr(p, '|')) != NULL) p = end + 1;
    end = strchr(p, '|');
    n = end ? (size_t)(end - p) : strlen(p);
    if (n > sizeof chosen - 1) n = sizeof chosen - 1;
    memcpy(chosen, p, n);
    chosen[n] = 0;
    version_text = chosen;
}

/* Everything off on the LT48 (LABTOOL_OP_49) if VCCP may be on a pin, and a
   supply or ground command that was refused halfway brought to its end. An
   LT48 reset if the LT48 may be out of step, or a program may still run: it
   could take the command as its own data. */
static void xp_make_safe(const char *why)
{
    U48Transfer own;
    U48Guard next;
    u8 rest[8], panic[3] = { 0x49, 0xAA, 0x55 };
    int step, ok = !guard.lost && !guard.running, n = guard.lost ? 0 : u48_guard_rest(&guard, rest);
    if ((!n && !guard.powered) || !usb || in_transfer || !u48_usb_ready(usb)) return;
    log_printf("GUARD: %s: everything off\n", why);
    for (step = n ? 0 : 1; step < 2 && ok; step++) {
        memset(&own, 0, sizeof own);
        own.buffer = step ? panic : rest;
        own.request_size = (u16)(step ? 3 : n);
        if ((ok = u48_guard_check(&guard, &next, 0x36, &own)) != 0) {
            in_transfer = 1;
            u48_guard_done(&guard, &next, 0x36, u48_session_transfer(&session, 0x36, &own), &own);
            in_transfer = 0;
            ok = !guard.lost;
        }
    }
    if (!ok || guard.powered) {
        u32 rc;
        in_transfer = 1;
        rc = (u32)u48_session_reset(&session);
        in_transfer = 0;
        log_printf("GUARD: LT48 reset instead: result %lu%s\n", (unsigned long)rc,
                   rc == RC_LT48_RESET_FAILED ? ". SWITCH THE LT48 OFF" : "");
        if (rc == RC_LT48_RESET_FAILED) show_problem(RESET_FAILED_TEXT);
        else u48_guard_reset(&guard);
        version_left = 0;
        version_byte = -1;
    }
    guard.refused = 1;
}

/* The length of the LT48's version string has just been read (the last byte
   of *x): reads the string, and puts the length of version_text in *x. */
static void replace_version(U48Transfer *x)
{
    U48Transfer own;
    U48Guard next;
    u8 text[256];
    memset(&own, 0, sizeof own);
    own.buffer = text;
    own.request_size = (u16)guard.left;
    if (!u48_guard_check(&guard, &next, 0x2E, &own)) return;
    in_transfer = 1;
    u48_guard_done(&guard, &next, 0x2E, u48_session_transfer(&session, 0x2E, &own), &own);
    in_transfer = 0;
    if (guard.lost) return;
    choose_version_text();
    version_left = (int)strlen(version_text) + 1;
    if (x->buffer_advance > 0) x->buffer[x->buffer_advance - 1] = (u8)version_left;
    else x->return_data = (x->return_data & ~0xFFUL) | (u32)version_left;
    log_printf("The LT48's version string (%d bytes) replaced: \"%s\"\n", (int)own.buffer_advance, version_text);
}

/* A hardware transfer of the 48XP's software: recorded only, or with
   USB2LT48_XP_ON_LT48 sent to the LT48 if the guard lets it through. A
   first-wait timeout otherwise, with nothing written. */
static void xp_transfer(WD_KERNEL_PLUGIN_CALL *call, int tt)
{
    LtTransferXp_t *t = call->pData;
    U48Transfer x;
    U48Guard next;
    u32 writes_done;
    int k, may_run = 0, was_running = guard.running;
    call->dwResult = 2;
    if (!xp_on_lt48 || use_server || !usb || in_transfer || !u48_usb_ready(usb)) return;
    memset(&x, 0, sizeof x);
    x.return_data = t->up_to_buffer[2];
    x.padding_byte = (u8)t->up_to_buffer[3];
    x.opcode_byte = (u8)t->up_to_buffer[4];
    x.param[0] = (u8)t->up_to_buffer[5];
    x.param[1] = (u8)t->up_to_buffer[6];
    x.param[2] = (u8)t->up_to_buffer[7];
    x.buffer = (u8 *)(ULONG_PTR)t->BufferPtr;
    x.test_vec_size = t->TestVecSize;
    x.request_size = t->RequestSize;
    x.check_failed = t->CheckFailed;
    x.check_bits_actual = t->CheckBitsActual;
    x.check_bits_ignore = t->CheckBitsIgnore;
    if (version_left) {                     /* reading the replaced string */
        int n = t->RequestSize;
        if ((tt != 0x2E && tt != 0x37) || n > version_left) {
            log_printf("GUARD: TT %02X not sent: the version string is not read to its end\n", tt);
            version_left = 0;
            return;
        }
        memcpy(x.buffer, version_text + strlen(version_text) + 1 - version_left, n);
        version_left -= n;
        t->BufferPtr += (DWORD)n;
        t->RequestSize = 0xFFFF;
        call->dwResult = 1;
        return;
    }
    if (!u48_guard_check(&guard, &next, tt, &x)) {
        int why = guard.lost ? -3 : guard.blocked;
        if (why != guard_told) {            /* the application retries for seconds */
            if (guard.lost) log_printf("GUARD: an earlier transfer failed, nothing more is sent\n");
            else if (why < 0) log_printf("GUARD: TT %02X not sent (its kind, or its bytes do not fit the command)\n", tt);
            else if (why == 0x39 || why == 0x3A || why == 0x42 || why == 0x43)
                log_printf("GUARD: TT %02X not sent: opcode %02X, memory %04lX, %lu byte(s)\n", tt, (unsigned)why,
                           (unsigned long)guard.address, (unsigned long)guard.length);
            else log_printf("GUARD: TT %02X not sent: opcode %02X\n", tt, (unsigned)why);
        }
        guard_told = why;
        xp_make_safe("a transfer refused");
        return;
    }
    guard_told = -2;
    if (next.memory_ops != guard.memory_ops)    /* never the bytes: they may be the vendor's code */
        log_printf("Memory %s: %04lX, %lu byte(s)\n", next.op == 0x39 || next.op == 0x42 ? "write" : "read",
                   (unsigned long)next.address, (unsigned long)next.length);
    in_transfer = 1;
    call->dwResult = u48_session_transfer(&session, tt, &x);
    in_transfer = 0;
    writes_done = guard.writes_done;
    if (next.images != guard.images) log_printf("FPGA image loaded\n");
    u48_guard_done(&guard, &next, tt, call->dwResult, &x);
    if (guard.lost) xp_make_safe("a transfer failed");
    for (k = 0; k < U48_GUARD_PROGRAMS; k++)
        if (guard.ready[k].length && guard.ready[k].address == guard.entry) may_run = 1;
    if (next.running && next.op == 0x3B && !was_running)
        log_printf("Program at %04lX called: result %lu\n", (unsigned long)(next.last[3] | (u32)next.last[0] << 8),
                   (unsigned long)call->dwResult);
    if (guard.writes_done != writes_done)
        log_printf("Memory written: %04lX, fingerprint %016I64X%s\n", (unsigned long)guard.entry, guard.fingerprint,
                   may_run ? " (may be run)" : "");
    if (version_texts[0] && next.want_count && !guard.want_count && !guard.lost) replace_version(&x);
    t->up_to_buffer[2] = x.return_data;
    t->BufferPtr += (DWORD)x.buffer_advance;
    t->RequestSize = x.request_size;
    t->CheckFailed = x.check_failed;
    t->CheckBitsActual = x.check_bits_actual;
}

static void kp_call(WD_KERNEL_PLUGIN_CALL *call)
{
    LtTransfer_t *t = call->pData;
    int tt = (int)call->dwMessage;
    TtCapture cap;

    if (!t) { call->dwResult = TT_UNDEFINED_RESULT; return; }
    tt_begin(&cap, call);
    switch (tt) {
    case 0x0E: case 0x2A:                       /* base address: kept, to recognise */
        port_base = t->ConfigTimeout_BaseAddr;  /* the control register (nReset) */
        port_base_from_tt = 1;
        call->dwResult = 1;
        break;
    case 0x0F: case 0x2B:                       /* timeout */
        if (usb) u48_session_set_timeout(&session, t->ConfigTimeout_BaseAddr);
        if (remote_session) set_remote_timeout(tt, t->ConfigTimeout_BaseAddr);
        default_timeout = t->ConfigTimeout_BaseAddr;
        call->dwResult = 1;
        break;
    case 0x13: case 0x2F:                       /* plug-in version */
        if (t->VersionInfoPtr) {
            memset(t->VersionInfoPtr, 0, sizeof *t->VersionInfoPtr);
            t->VersionInfoPtr->dwVer = layout_xp ? PLUGIN_VERSION_XP : PLUGIN_VERSION;
            strcpy(t->VersionInfoPtr->cVer, PLUGIN_TEXT);
        }
        call->dwResult = 1;
        break;
    default:
        if (tt_class(tt) == 0) {
            call->dwResult = TT_UNDEFINED_RESULT;
        } else if (layout_xp) {
            xp_transfer(call, tt);      /* another structure, another programmer */
        } else if (remote_session) {
            remote_transfer(call, t, tt);
        } else if (!usb || in_transfer || !u48_usb_ready(usb)) {
            /* No adapter (none at KP_OPEN, or gone and Ignore chosen), or
               called again from inside a transfer (the application's
               window messages run while the Retry / Ignore box is open):
               as a first-wait timeout, without touching the session. */
            call->dwResult = tt < TT_GEN2_FIRST ? 0 : 2;
        } else {
            U48Transfer x;
            memset(&x, 0, sizeof x);
            x.return_data = t->ReturnData_ResumeData;
            x.padding_byte = (u8)t->PaddingByte;
            x.opcode_byte = (u8)t->OpcodeByte;
            x.param[0] = (u8)t->ParamByte_1;
            x.param[1] = (u8)t->ParamByte_2;
            x.param[2] = (u8)t->ParamByte_3;
            x.buffer = t->BufferPtr;
            x.test_vec_size = t->TestVecSize;
            x.request_size = t->RequestSize;
            x.check_failed = t->CheckFailed;
            x.check_bits_actual = t->CheckBitsActual;
            x.check_bits_ignore = t->CheckBitsIgnore;
            in_transfer = 1;
            call->dwResult = u48_session_transfer(&session, tt, &x);
            in_transfer = 0;
            t->ReturnData_ResumeData = x.return_data;
            t->BufferPtr += x.buffer_advance;
            t->RequestSize = x.request_size;
            t->CheckFailed = x.check_failed;
            t->CheckBitsActual = x.check_bits_actual;
        }
        break;
    }
    tt_end(&cap, call);
}

/* ---- Card lock ------------------------------------------------------------------ */
/* IOCTL_55 and IOCTL_2A pass a WD_CARD_REGISTER (driver spec 3.3). The
   application needs a non-zero hCard back; nothing is locked. */
static DWORD last_card_handle;

static void card_lock(void *in, DWORD in_size)
{
    WD_CARD_REGISTER *reg = in;
    DWORD items, i;
    if (!in || in_size < sizeof *reg) {
        log_printf("CARD_LOCK (%lu bytes, too short for WD_CARD_REGISTER)\n", (unsigned long)in_size);
        return;
    }
    reg->hCard = ++last_card_handle;
    log_printf("CARD_LOCK %lu item(s) -> hCard %lu\n", (unsigned long)reg->Card.dwItems,
               (unsigned long)reg->hCard);
    items = reg->Card.dwItems < WD_CARD_ITEMS ? reg->Card.dwItems : WD_CARD_ITEMS;
    for (i = 0; i < items; i++) {
        const WD_ITEMS *item = &reg->Card.Item[i];
        if (item->item == ITEM_IO) {
            log_printf("  I/O %lX, %lu byte(s)%s\n", (unsigned long)item->I.IO.pAddr,
                       (unsigned long)item->I.IO.dwBytes, item->fNotSharable ? ", exclusive" : "");
            if (!port_base_from_tt && !port_base) port_base = (DWORD)item->I.IO.pAddr;
        } else
            log_printf("  item type %lu\n", (unsigned long)item->item);
    }
}

/* The application writes the printer port's control register. nReset
   asserted (bit 1 from 0 to 1, the pin's falling edge): reset the LT48,
   as the LT48 itself does on that edge (parallel spec, section 5.3).
   Holding it low and releasing it do nothing, so the application's own
   pulse timing (IOCTL_26_SLEEP) does not matter; the FX2 makes the pulse
   and confirms the restart. */
static void control_write(DWORD value)
{
    int was_asserted = (control_written & CONTROL_NRESET) != 0;
    control_written = value;
    if (was_asserted || !(value & CONTROL_NRESET)) return;
    if (remote_session) {
        U48Reply r;
        if (!remote || in_transfer) {
            log_printf("nReset asserted: LT48 reset not done (no link to the LT48 server)\n");
            return;
        }
        log_printf("nReset asserted: resetting the LT48 (LT48 server)\n");
        in_transfer = 1;
        if (u48c_call(remote, "reset_lt48", NULL, &r) && !r.code) {
            if (mp_get_int(r.result, "return_code", -1) == RC_LT48_RESET_FAILED) show_problem(RESET_FAILED_TEXT);
        } else {
            log_printf("LT48 server: reset_lt48: %s (code %d)\n", r.text, r.code);
        }
        u48c_reply_free(&r);
        in_transfer = 0;
        check_remote_link("reset_lt48");
        return;
    }
    if (!usb || in_transfer || !u48_usb_ready(usb)) {
        log_printf("nReset asserted: LT48 reset not done (no session)\n");
        return;
    }
    log_printf("nReset asserted: resetting the LT48\n");
    in_transfer = 1;
    u48_guard_reset(&guard);
    version_left = 0;
    version_byte = -1;
    if (u48_session_reset(&session) == RC_LT48_RESET_FAILED) show_problem(RESET_FAILED_TEXT);
    in_transfer = 0;
}

/* The 48XP's software tries the bus through the port's EPP registers
   before it makes any transfer (docs/notes/lt48xp-scoping.md): an address
   write is a Command Mode strobe, a data write a Default Mode strobe, a
   data read the byte the LT48 returned last. With USB2LT48_XP_ON_LT48 they
   go to the LT48 as such, through the guard. Returns the byte read. */
static DWORD xp_epp_access(int reg, int write, DWORD value)
{
    U48Transfer x;
    U48Guard next;
    u32 result;
    int tt = !write ? 0x29 : reg == EPP_ADDRESS_REGISTER ? 0x1D : 0x25;
    if (!usb || remote_session || in_transfer || !u48_usb_ready(usb)) return 0;
    if (!write && reg == EPP_ADDRESS_REGISTER) return 0;    /* never seen; no meaning known */
    if (version_left && write) {            /* a strobe: the next byte of the replaced string */
        version_byte = (u8)version_text[strlen(version_text) + 1 - version_left--];
        return 0;
    }
    if (write) version_byte = -1;
    else if (version_byte >= 0) return (DWORD)version_byte;
    memset(&x, 0, sizeof x);
    x.opcode_byte = x.param[0] = (u8)value;
    if (!u48_guard_check(&guard, &next, tt, &x)) {
        log_printf("GUARD: EPP %s %02lX not sent\n", reg == EPP_ADDRESS_REGISTER ? "address" : "data",
                   (unsigned long)value);
        xp_make_safe("an EPP access refused");
        return 0;
    }
    in_transfer = 1;
    result = u48_session_transfer(&session, tt, &x);
    in_transfer = 0;
    u48_guard_done(&guard, &next, tt, result, &x);
    if (version_texts[0] && next.want_count && !guard.want_count && !guard.lost) replace_version(&x);
    if (result != 1) log_printf("EPP access: result %lu\n", (unsigned long)result);
    return result == 1 && !write ? x.return_data & 0xFF : 0;
}

/* ---- IOCTL records ------------------------------------------------------------------ */
static void record_ioctl_begin(DWORD call, HANDLE h, DWORD code, const void *in, DWORD in_size,
                               DWORD out_size, int taken)
{
    u48_cap_start(U48_CAP_IOCTL_BEGIN, call);
    u48_cap_u32((DWORD)(ULONG_PTR)h);
    u48_cap_u32(code);
    u48_cap_u32(in_size);
    u48_cap_u32(out_size);
    u48_cap_u32((DWORD)taken);
    u48_cap_sized(in, in_size);
    u48_cap_send();
}

static void record_ioctl_end(DWORD call, HANDLE h, DWORD code, BOOL ok, DWORD error, DWORD returned,
                             const void *in, DWORD in_size, const void *out, DWORD out_size)
{
    u48_cap_start(U48_CAP_IOCTL_END, call);
    u48_cap_u32((DWORD)(ULONG_PTR)h);
    u48_cap_u32(code);
    u48_cap_u32((DWORD)ok);
    u48_cap_u32(error);
    u48_cap_u32(returned);
    u48_cap_sized(in, in_size);
    u48_cap_sized(out, out_size);
    u48_cap_send();
}

/* Pass-through, after a call on the real WinDriver device: what the
   program asked and what the driver answered, as the shim logs its own */
static void log_real_driver(DWORD code, const void *in, DWORD in_size, BOOL ok)
{
    if (code == IOCTL_1A_KP_OPEN && in_size >= sizeof(WD_KERNEL_PLUGIN)) {
        WD_KERNEL_PLUGIN kp;
        LTPortSpec_t spec;
        char name[100], path[MAX_PATH];
        if (u48_safe_copy(&kp, in, sizeof kp) != sizeof kp) return;
        log_printf("KP_OPEN %s (real driver) -> hKernelPlugIn %lu%s\n",
                   safe_string(name, sizeof name, kp.pcDriverName), (unsigned long)kp.hKernelPlugIn,
                   ok ? "" : ", refused");
        if (kp.pcDriverPath) log_printf("  plug-in path %s\n", safe_string(path, sizeof path, kp.pcDriverPath));
        choose_layout(kp.pcDriverName);
        if (u48_safe_copy(&spec, kp.pOpenData, sizeof spec) == sizeof spec)
            log_printf("  open data: base %lX, timeout %lu\n", (unsigned long)spec.PortIoBaseAddress,
                       (unsigned long)spec.PortInitialTimeout);
    } else if (ok && code == IOCTL_0F_WINDRIVER_VERSION && in_size >= sizeof(WD_VERSION)) {
        WD_VERSION v;
        if (u48_safe_copy(&v, in, sizeof v) != sizeof v) return;
        v.cVer[sizeof v.cVer - 1] = 0;
        log_printf("WINDRIVER_VERSION (real driver): %lu \"%s\"\n", (unsigned long)v.dwVer, v.cVer);
    }
}

/* The plug-in's own version answer (TT 13h / 2Fh), from the real driver */
static void log_real_plugin_version(const WD_KERNEL_PLUGIN_CALL *call)
{
    LtTransfer_t t;
    BYTE raw[sizeof(LtTransferXp_t)];
    WD_VERSION v;
    if (call->dwMessage != 0x13 && call->dwMessage != 0x2F) return;
    if (!read_lt_transfer(&t, raw, call->pData)) return;
    if (u48_safe_copy(&v, t.VersionInfoPtr, sizeof v) != sizeof v) return;
    v.cVer[sizeof v.cVer - 1] = 0;
    log_printf("  plug-in version (real driver): %lu \"%s\"\n", (unsigned long)v.dwVer, v.cVer);
}

/* An IOCTL on another device (not the shim's): to Windows, recorded. On
   the real WinDriver device in pass-through (windriver = 1) a KP_CALL is
   also recorded as a transfer (TT_BEGIN / TT_END), as the shim's are. */
static BOOL other_ioctl(HANDLE h, DWORD code, LPVOID in, DWORD in_size, LPVOID out, DWORD out_size,
                        LPDWORD returned, LPOVERLAPPED overlapped, int windriver)
{
    DWORD call = 0, error, n = 0;
    BOOL ok;
    WD_KERNEL_PLUGIN_CALL kcall;
    TtCapture cap;
    int transfer = windriver && code == IOCTL_1C_KP_CALL
                   && u48_safe_copy(&kcall, in, sizeof kcall) == sizeof kcall;
    if (u48_capture_on()) {
        call = u48_capture_call();
        record_ioctl_begin(call, h, code, in, in_size, out_size, 0);
    }
    if (transfer) tt_begin(&cap, &kcall);
    ok = DeviceIoControl(h, code, in, in_size, out, out_size, returned ? returned : &n, overlapped);
    error = ok ? 0 : GetLastError();
    if (returned) n = *returned;
    if (transfer) {
        u48_safe_copy(&kcall, in, sizeof kcall);        /* dwResult, from the driver */
        tt_end(&cap, &kcall);
        if (ok) log_real_plugin_version(&kcall);
        if (!ok) log_printf("  KP_CALL refused by the driver: error %lu\n", (unsigned long)error);
    }
    if (!transfer) {
        log_printf("IOCTL %08lX on %p (%s): %lu bytes in, %lu out%s -> %s %lu, %lu returned\n",
                   (unsigned long)code, (void *)h, windriver ? "the real driver" : "not the shim's",
                   (unsigned long)in_size, (unsigned long)out_size,
                   overlapped ? ", OVERLAPPED" : "", ok ? "ok" : "error", (unsigned long)error, (unsigned long)n);
        log_hex("input", in, in_size);
        if (ok) log_hex("output", out, n < out_size ? n : out_size);
        if (windriver) log_real_driver(code, in, in_size, ok);
    }
    if (call) record_ioctl_end(call, h, code, ok, error, n, in, in_size, out, out_size);
    SetLastError(error);
    return ok;
}

BOOL WINAPI U48_DeviceIoControl(HANDLE h, DWORD code, LPVOID in, DWORD in_size, LPVOID out,
                                DWORD out_size, LPDWORD returned, LPOVERLAPPED overlapped)
{
    int mine;
    DWORD cap_call = 0;
    if (!lock_ready) return DeviceIoControl(h, code, in, in_size, out, out_size, returned, overlapped);
    EnterCriticalSection(&lock);
    mine = find_handle(h) >= 0;
    if (!mine) {
        int other = find_other(h);
        int windriver = other >= 0 && others_windriver[other];
        LeaveCriticalSection(&lock);
        if (other >= 0) return other_ioctl(h, code, in, in_size, out, out_size, returned, overlapped, windriver);
        return DeviceIoControl(h, code, in, in_size, out, out_size, returned, overlapped);
    }
    if (overlapped) {                           /* shim spec 5.4 */
        log_printf("IOCTL %08lX with an OVERLAPPED: refused (ERROR_NOT_SUPPORTED)\n", (unsigned long)code);
        LeaveCriticalSection(&lock);
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    if (returned) *returned = 0;
    if (u48_capture_on()) {
        cap_call = u48_capture_call();
        record_ioctl_begin(cap_call, h, code, in, in_size, out_size, 1);
    }

    switch (code) {
    case IOCTL_0F_WINDRIVER_VERSION:
        if (in) {
            WD_VERSION *v = in;
            memset(v, 0, sizeof *v);
            v->dwVer = FRAMEWORK_VERSION;
            strcpy(v->cVer, FRAMEWORK_TEXT);
        }
        log_printf("WINDRIVER_VERSION\n");
        break;
    case IOCTL_1A_KP_OPEN:
        if (in) kp_open(in);
        break;
    case IOCTL_1B_KP_CLOSE:
        log_printf("KP_CLOSE\n");
        if (plugins_open > 0 && --plugins_open == 0) close_session();
        break;
    case IOCTL_1C_KP_CALL:
        if (in) kp_call(in);
        break;
    case IOCTL_26_SLEEP:
        if (in) Sleep((((WD_SLEEP *)in)->dwMicroSeconds + 999) / 1000);
        break;
    case IOCTL_02_INOUT_PORT:
    case IOCTL_03_INOUT_PORT_MACRO: {
        /* Port mode settings and PC speaker beeps: not emulated (driver
           spec 3.9). Reads return 0. A write to the control register that
           releases nReset after asserting it is the application resetting
           the LT48: done as a confirmed hard reset (shim spec 5.7). */
        WD_TRANSFER *tr = in;
        DWORD n = in ? in_size / sizeof *tr : 0, i;
        for (i = 0; i < n; i++) {
            int ecr = ecr_set && port_base && tr[i].dwPort == port_base + ECR_REGISTER;
            log_printf("INOUT_PORT cmd %02lX port %lX data %02lX\n", (unsigned long)tr[i].cmdTrans,
                       (unsigned long)tr[i].dwPort, (unsigned long)tr[i].Data);
            if (ecr && tr[i].cmdTrans == WP_BYTE) ecr_value = tr[i].Data & 0xFF;
            if (tr[i].cmdTrans == RP_BYTE) {
                tr[i].Data = ecr ? ecr_value
                           : status_set && port_base && tr[i].dwPort == port_base + STATUS_REGISTER ? status_value : 0;
                if (ecr) log_printf("  the ECR: %02lX\n", (unsigned long)ecr_value);
            }
            if (xp_on_lt48 && layout_xp && port_base && (tr[i].cmdTrans == RP_BYTE || tr[i].cmdTrans == WP_BYTE)
                && (tr[i].dwPort == port_base + EPP_ADDRESS_REGISTER || tr[i].dwPort == port_base + EPP_DATA_REGISTER)) {
                int write = tr[i].cmdTrans == WP_BYTE;
                DWORD got = xp_epp_access((int)(tr[i].dwPort - port_base), write, tr[i].Data & 0xFF);
                if (!write) {
                    tr[i].Data = got;
                    log_printf("  EPP data read: %02lX\n", (unsigned long)got);
                }
            }
            if (tr[i].cmdTrans == WP_BYTE && port_base && tr[i].dwPort == port_base + CONTROL_REGISTER)
                control_write((DWORD)(tr[i].Data & 0xFF));
        }
        break;
    }
    case IOCTL_51_DO_LICENSE:
        log_printf("DO_LICENSE (accepted, nothing to do)\n");
        break;
    case IOCTL_55_CARD_LOCK_V50:
        card_lock(in, in_size);
        break;
    case IOCTL_2A_CARD_UNLOCK_V40:
        if (in && in_size >= sizeof(WD_CARD_REGISTER))
            log_printf("CARD_UNLOCK hCard %lu\n", (unsigned long)((WD_CARD_REGISTER *)in)->hCard);
        else
            log_printf("CARD_UNLOCK (%lu bytes)\n", (unsigned long)in_size);
        break;
    default:
        log_printf("IOCTL %08lX: not known, accepted (WINDRVR %02lXh, %lu bytes in, %lu out)\n",
                   (unsigned long)code, (unsigned long)(((code >> 2) & 0xFFF) - FUNCTION_WINDRVR),
                   (unsigned long)in_size,
                   (unsigned long)out_size);
        log_hex("input", in, in_size);
        break;
    }
    if (cap_call)
        record_ioctl_end(cap_call, h, code, TRUE, 0, returned ? *returned : 0, in, in_size, out, out_size);
    LeaveCriticalSection(&lock);
    return TRUE;
}
