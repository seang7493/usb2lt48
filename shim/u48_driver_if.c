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
 * record every call, transfer type and result.
 */
#include "u48_driver_if.h"
#include "u48_usb.h"
#include "u48_notice.h"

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

/* What the application is told (driver spec 3.1 and 4.1.3). It wants a
   framework version of at least 505, and cuts the plug-in text at " for". */
#define FRAMEWORK_VERSION   505
#define FRAMEWORK_TEXT      "WinDriver V5.05 compatible (USB2LT48 shim)"
#define PLUGIN_VERSION      158
#define PLUGIN_TEXT         "USB2LT48 shim V0.1 for USB2LT48"   /* shown up to " for": 18 chars, as the original */

/* ---- State ----------------------------------------------------------------- */
#define MAX_HANDLES 8
static HANDLE handles[MAX_HANDLES];
static CRITICAL_SECTION lock;
static int lock_ready;

static U48Usb *usb;
static U48Session session;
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
#define CONTROL_NRESET      0x02

static FILE *log_file;

static void log_printf(const char *format, ...)
{
    va_list ap;
    if (!log_file) return;
    va_start(ap, format);
    vfprintf(log_file, format, ap);
    va_end(ap);
    fflush(log_file);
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

void u48_driver_if_init(void)
{
    char path[MAX_PATH];
    if (lock_ready) return;
    InitializeCriticalSection(&lock);
    lock_ready = 1;
    if (GetEnvironmentVariableA("USB2LT48_LOG", path, sizeof path) && path[0]) {
        log_file = fopen(path, "a");
        if (log_file) {
            u48_log = log_printf;
            log_printf("---- USB2LT48 shim loaded\n");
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
static int is_windrvr_a(const char *name)
{
    return name && _stricmp(name, "\\\\.\\WINDRVR") == 0;
}

static int is_windrvr_w(const wchar_t *name)
{
    return name && _wcsicmp(name, L"\\\\.\\WINDRVR") == 0;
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
    return h;
}

HANDLE WINAPI U48_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                              DWORD disposition, DWORD flags, HANDLE template_file)
{
    /* FILE_FLAG_OVERLAPPED is accepted and ignored (shim spec 5.4) */
    if (is_windrvr_a(name)) return open_windrvr();
    return CreateFileA(name, access, share, sa, disposition, flags, template_file);
}

HANDLE WINAPI U48_CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                              DWORD disposition, DWORD flags, HANDLE template_file)
{
    if (is_windrvr_w(name)) return open_windrvr();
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

static void close_session(void)
{
    if (!usb) return;
    /* The reset was done or given up (not still waiting for the Driver
       Board): later sessions of this process do not reset again. */
    if (!session.reset_pending) process_reset_done = 1;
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
    if (usb) {
        log_printf("Process ending with the plug-in still open: closing the session\n");
        close_session();
    }
    stop_watcher(0);
    if (locked) LeaveCriticalSection(&lock);
    if (log_file) {
        fclose(log_file);
        log_file = NULL;
    }
}

BOOL WINAPI U48_CloseHandle(HANDLE h)
{
    int i, others = 0;
    if (lock_ready) {
        EnterCriticalSection(&lock);
        i = find_handle(h);
        if (i >= 0) {
            /* out of the table before the handle is really closed: Windows
               may reuse the value at once */
            handles[i] = NULL;
            for (i = 0; i < MAX_HANDLES; i++) others |= handles[i] != NULL;
            if (!others) close_session();
            log_printf("CloseHandle %p\n", (void *)h);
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
    log_printf("Telling: %s\n", text);
    u48_tell(text);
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

static const char RESET_FAILED_TEXT[] =
    "The LabTool-48 did not restart when it was reset through the USB2LT48 Driver Board. "
    "It may not work correctly; if it does not, switch it off and on again.";

static void kp_open(WD_KERNEL_PLUGIN *kp)
{
    char why[300];
    DWORD timeout = default_timeout;
    if (kp->pOpenData) {
        timeout = ((LTPortSpec_t *)kp->pOpenData)->PortInitialTimeout;
        if (!port_base_from_tt && ((LTPortSpec_t *)kp->pOpenData)->PortIoBaseAddress)
            port_base = ((LTPortSpec_t *)kp->pOpenData)->PortIoBaseAddress;
    }
    log_printf("KP_OPEN %s, timeout %lu\n", kp->pcDriverName ? kp->pcDriverName : "(null)",
               (unsigned long)timeout);
    if (!usb) {
        usb = u48_usb_open(ask_retry, tell, why, sizeof why);
        if (!usb) {
            if (why[0]) show_problem(why);
            kp->hKernelPlugIn = 0;
            return;
        }
        u48_session_init(&session, u48_usb_transport(usb), MODE_USB2LT48 | MODE_DRIVER_POWER, timeout);
        /* The first session of the process starts with a confirmed hard
           reset of the LT48 (shim spec 5.7, LT48_RESET; about 0.36 s), so
           it does not depend on the state an earlier program left it in.
           Later sessions of the same process do not: the old driver never
           touched the LT48 at KP_OPEN, and what the application loaded
           into it (soft opcodes, an FPGA configuration) must survive a
           KP_CLOSE and KP_OPEN. */
        if (!process_reset_done && !(options & U48_OPTION_NO_LT48_RESET))
            u48_session_request_reset(&session);
        switch (u48_session_enter(&session)) {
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
        start_watcher();
    } else {
        u48_session_set_timeout(&session, timeout);
    }
    plugins_open++;
    /* any non-zero value: the application passes it back unchanged */
    kp->hKernelPlugIn = (DWORD)plugins_open;
}

static void kp_call(WD_KERNEL_PLUGIN_CALL *call)
{
    LtTransfer_t *t = call->pData;
    int tt = (int)call->dwMessage;
    unsigned request_size_in;

    if (!t) { call->dwResult = TT_UNDEFINED_RESULT; return; }
    request_size_in = t->RequestSize;
    switch (tt) {
    case 0x0E: case 0x2A:                       /* base address: kept, to recognise */
        port_base = t->ConfigTimeout_BaseAddr;  /* the control register (nReset) */
        port_base_from_tt = 1;
        call->dwResult = 1;
        break;
    case 0x0F: case 0x2B:                       /* timeout */
        if (usb) u48_session_set_timeout(&session, t->ConfigTimeout_BaseAddr);
        default_timeout = t->ConfigTimeout_BaseAddr;
        call->dwResult = 1;
        break;
    case 0x13: case 0x2F:                       /* plug-in version */
        if (t->VersionInfoPtr) {
            memset(t->VersionInfoPtr, 0, sizeof *t->VersionInfoPtr);
            t->VersionInfoPtr->dwVer = PLUGIN_VERSION;
            strcpy(t->VersionInfoPtr->cVer, PLUGIN_TEXT);
        }
        call->dwResult = 1;
        break;
    default:
        if (!u48_is_hardware_tt(tt)) {
            call->dwResult = TT_UNDEFINED_RESULT;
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
    if (log_file)
        log_printf("TT %02X op %02X p %02X %02X %02X pad %02X rs %u vs %u -> %lu rd %08lX rs %u cf %lu\n",
                   tt, (unsigned)t->OpcodeByte & 0xFF, (unsigned)t->ParamByte_1 & 0xFF,
                   (unsigned)t->ParamByte_2 & 0xFF, (unsigned)t->ParamByte_3 & 0xFF,
                   (unsigned)t->PaddingByte & 0xFF, request_size_in,
                   (unsigned)t->TestVecSize, (unsigned long)call->dwResult,
                   (unsigned long)t->ReturnData_ResumeData, (unsigned)t->RequestSize,
                   (unsigned long)t->CheckFailed);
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
    if (!usb || in_transfer || !u48_usb_ready(usb)) {
        log_printf("nReset asserted: LT48 reset not done (no session)\n");
        return;
    }
    log_printf("nReset asserted: resetting the LT48\n");
    in_transfer = 1;
    if (u48_session_reset(&session) == RC_LT48_RESET_FAILED) show_problem(RESET_FAILED_TEXT);
    in_transfer = 0;
}

BOOL WINAPI U48_DeviceIoControl(HANDLE h, DWORD code, LPVOID in, DWORD in_size, LPVOID out,
                                DWORD out_size, LPDWORD returned, LPOVERLAPPED overlapped)
{
    int mine;
    if (!lock_ready) return DeviceIoControl(h, code, in, in_size, out, out_size, returned, overlapped);
    EnterCriticalSection(&lock);
    mine = find_handle(h) >= 0;
    if (!mine) {
        LeaveCriticalSection(&lock);
        return DeviceIoControl(h, code, in, in_size, out, out_size, returned, overlapped);
    }
    if (overlapped) {                           /* shim spec 5.4 */
        LeaveCriticalSection(&lock);
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    if (returned) *returned = 0;
    (void)out; (void)out_size;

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
            log_printf("INOUT_PORT cmd %02lX port %lX data %02lX\n", (unsigned long)tr[i].cmdTrans,
                       (unsigned long)tr[i].dwPort, (unsigned long)tr[i].Data);
            if (tr[i].cmdTrans == RP_BYTE) tr[i].Data = 0;
            else if (tr[i].cmdTrans == WP_BYTE && port_base && tr[i].dwPort == port_base + CONTROL_REGISTER)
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
        log_printf("IOCTL %08lX: not known, accepted\n", (unsigned long)code);
        break;
    }
    LeaveCriticalSection(&lock);
    return TRUE;
}
