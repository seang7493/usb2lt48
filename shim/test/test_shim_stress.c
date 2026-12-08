/*
 * test_shim_stress.c - LT48 stress test (test plan 7.2): the real LT48
 * through the shim DLL in normal-DLL mode, in random rounds, every byte
 * checked. Each round type exercises one of the extension's byte loops:
 *
 *   echo38   Echo Many Bytes (4D), N pairs (Di, padding) with TT 38: the
 *            read loop, low nibble; the status image after each padding
 *            strobe must hold Di's low nibble
 *   vectors  Echo Many Bytes with TT 2D, vectors of (Di, padding): the
 *            ArrayTest loop. A random CheckBitsIgnore; every Di has the
 *            tested bits at 1, except in every other round one planted
 *            failing vector, which must be reported exactly there. The
 *            pairs after it are then sent with TT 2C (the wait loop) to
 *            finish the Echo Many.
 *   ver2E    Firmware version string (51 AA 55) with TT 2E: whole bytes
 *   ver35    The same with TT 35 (overlapped: the length byte, then the
 *            32 characters; the last strobe clocks out the zero, unread)
 *   echo23   Echo Single Byte (4C) with TT 23, a random byte
 *
 * Only harmless LT48 commands (parallel interface spec, section 8). Keep
 * the ZIF socket empty.
 *
 * Usage: test_shim_stress [--seconds N] [--seed S]   (Ctrl+C stops)
 * The LT48's LEDs are orange while it runs and green when it has finished.
 * Needs: the extension loaded, the Driver Board and a powered LT48, and
 * usb2lt48.dll next to this program.
 *
 * On Linux the same rounds run through the shim's session directly (no
 * DLL, no driver interface) over the libusb transport
 * (tools/linux/u48_usb_linux.c), which loads the extension from
 * build/usb2lt48.hex (--extension HEX or USB2LT48_EXTENSION), from the
 * repository root:
 *   gcc -Wall -Wextra -O2 -I shim -I tools/linux -I tools/common
 *       -o /tmp/usb2lt48/test_shim_stress shim/test/test_shim_stress.c
 *       shim/u48_session.c shim/u48_core.c tools/linux/u48_usb_linux.c
 *       tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c
 *       $(pkg-config --cflags --libs libusb-1.0)
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>

#define WINDRVR_IOCTL(n) ((DWORD)CTL_CODE(0x8000 + 5432, 0x0901 + (n), METHOD_NEITHER, FILE_ANY_ACCESS))
#define IOCTL_1A_KP_OPEN           WINDRVR_IOCTL(0x1A)
#define IOCTL_1B_KP_CLOSE          WINDRVR_IOCTL(0x1B)
#define IOCTL_1C_KP_CALL           WINDRVR_IOCTL(0x1C)

typedef struct { DWORD dwVer; char cVer[100]; } WD_VERSION;
typedef struct { DWORD hKernelPlugIn; const char *pcDriverName; const char *pcDriverPath; void *pOpenData; } WD_KERNEL_PLUGIN;
typedef struct { DWORD PortIoBaseAddress; DWORD PortInitialTimeout; } LTPortSpec_t;
typedef struct { DWORD hKernelPlugIn; DWORD dwMessage; void *pData; DWORD dwResult; } WD_KERNEL_PLUGIN_CALL;
typedef struct {
    DWORD ConfigTimeout_BaseAddr; WD_VERSION *VersionInfoPtr; DWORD ReturnData_ResumeData;
    DWORD PaddingByte, OpcodeByte, ParamByte_1, ParamByte_2, ParamByte_3, unused_20;
    BYTE *BufferPtr; WORD TestVecSize, RequestSize; DWORD CheckFailed;
    BYTE CheckBitsActual, CheckBitsIgnore, unused_32, unused_33; DWORD unused_34;
} LtTransfer_t;

typedef HANDLE (WINAPI *CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef BOOL (WINAPI *DeviceIoControl_t)(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *CloseHandle_t)(HANDLE);
#else
#include "u48_usb_linux.h"
#include "u48_client.h"
#include <signal.h>
#include <time.h>
typedef unsigned char BYTE;
typedef unsigned short WORD;
typedef unsigned long DWORD;        /* as on Windows, for the %lu formats */
/* The fields of LtTransfer_t this test uses, in native layout: nothing
   crosses a driver interface here. */
typedef struct {
    DWORD ReturnData_ResumeData;
    DWORD PaddingByte, OpcodeByte, ParamByte_1, ParamByte_2, ParamByte_3;
    BYTE *BufferPtr; WORD TestVecSize, RequestSize; DWORD CheckFailed;
    BYTE CheckBitsActual, CheckBitsIgnore;
} LtTransfer_t;
#endif

#define PADDING     0xD0            /* as the vendor's application: harmless as an
                                       opcode (50h needs AA 55) and as FPGA data
                                       (pin 52); parallel interface spec 5.1 */
#define MAX_PAIRS   256             /* Echo Many takes N-1 in one byte */
#define VERSION_LEN 33              /* "LabTool-48 Firmware Version 2.20" and a zero */
#define LED_ORANGE  0x01            /* LABTOOL_OP_40 bits */
#define LED_GREEN   0x04

#ifdef _WIN32
static CreateFileA_t u48_CreateFileA;
static DeviceIoControl_t u48_DeviceIoControl;
static CloseHandle_t u48_CloseHandle;
static HANDLE drv;
static DWORD plugin;
static volatile LONG stop_requested;
static LARGE_INTEGER freq;
#else
static U48UsbLinux *usb;
static U48Session session;
static U48Client *server;           /* --server: the session runs in lt48d */
static volatile sig_atomic_t stop_requested;
#endif
static DWORD rng = 1;

enum { R_ECHO38, R_VECTORS, R_VER2E, R_VER35, R_ECHO23, ROUND_TYPES };
static const char *round_names[ROUND_TYPES] = { "echo38", "vectors", "ver2E", "ver35", "echo23" };
static struct {
    unsigned long rounds, failures;
    unsigned long long strobes;
    double ms;
} stats[ROUND_TYPES];
static unsigned long planted, caught, failures_described;
static BYTE version_ref[VERSION_LEN];

static DWORD rnd(void)                         /* xorshift32 */
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

#ifdef _WIN32
static BOOL WINAPI on_ctrl_c(DWORD type)
{
    (void)type;
    InterlockedExchange(&stop_requested, 1);
    return TRUE;
}

static double now_ms(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)freq.QuadPart;
}

static DWORD kp_call(DWORD tt, LtTransfer_t *t)
{
    WD_KERNEL_PLUGIN_CALL call = { 0 };
    DWORD n;
    call.hKernelPlugIn = plugin;
    call.dwMessage = tt;
    call.pData = t;
    u48_DeviceIoControl(drv, IOCTL_1C_KP_CALL, &call, sizeof call, NULL, 0, &n, NULL);
    return call.dwResult;
}
#else
static void on_signal(int sig)
{
    (void)sig;
    stop_requested = 1;
}

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static void log_to_stderr(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);
}

/* A hardware TT straight to the session, as the driver interface's
   kp_call does with the application's LtTransfer_t. */
static DWORD kp_call(DWORD tt, LtTransfer_t *t)
{
    U48Transfer x;
    DWORD result;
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
    if (server) {
        char problem[400];
        result = u48c_transfer(server, (int)tt, &x, problem, sizeof problem);
        if (problem[0]) printf("     LT48 server: %s\n", problem);
    } else {
        result = u48_session_transfer(&session, (int)tt, &x);
    }
    t->ReturnData_ResumeData = x.return_data;
    t->BufferPtr += x.buffer_advance;
    t->RequestSize = x.request_size;
    t->CheckFailed = x.check_failed;
    t->CheckBitsActual = x.check_bits_actual;
    return result;
}
#endif

static DWORD fixed(DWORD tt, BYTE op, BYTE p1, BYTE p2, BYTE p3, BYTE *returned)
{
    LtTransfer_t t;
    DWORD r;
    memset(&t, 0, sizeof t);
    t.OpcodeByte = op; t.ParamByte_1 = p1; t.ParamByte_2 = p2; t.ParamByte_3 = p3;
    t.PaddingByte = PADDING;
    r = kp_call(tt, &t);
    if (returned) *returned = (BYTE)t.ReturnData_ResumeData;
    return r;
}

static DWORD buffer_tt(DWORD tt, BYTE *buf, WORD size, LtTransfer_t *t)
{
    memset(t, 0, sizeof *t);
    t->BufferPtr = buf;
    t->RequestSize = size;
    t->PaddingByte = PADDING;
    return kp_call(tt, t);
}

static int fail(int type, const char *format, ...)
{
    va_list ap;
    stats[type].failures++;
    if (failures_described++ < 20) {
        printf("FAIL %s: ", round_names[type]);
        va_start(ap, format);
        vprintf(format, ap);
        va_end(ap);
        printf("\n");
    }
    return 0;
}

/* After a failure the LT48 may be in the middle of a command: feed it
   padding until any Echo Many is surely over, then check it echoes again.
   TT 2C sends with nCommand high, so once the command is over the rest
   goes to the FPGA: D0h is pin number 52, which acts as pin number 36 and
   pulls socket pin 37 low (parallel spec, section 6); harmless with the
   ZIF socket empty, as this test needs. */
static void resynchronise(void)
{
    static BYTE padding[2 * MAX_PAIRS + 8];
    LtTransfer_t t;
    BYTE b = 0;
    memset(padding, PADDING, sizeof padding);
    buffer_tt(0x2C, padding, sizeof padding, &t);
    fixed(0x23, 0x4C, 0x5A, PADDING, 0, &b);
    printf("     resynchronised: echo %s\n", b == 0x5A ? "OK" : "still wrong");
}

/* ---- Rounds ------------------------------------------------------------- */
static int round_echo38(void)
{
    BYTE buf[2 * MAX_PAIRS], sent[MAX_PAIRS];
    LtTransfer_t t;
    DWORD pairs = 1 + rnd() % MAX_PAIRS, i, r, n;
    for (i = 0; i < pairs; i++) {
        sent[i] = (BYTE)rnd();
        buf[2 * i] = sent[i];
        buf[2 * i + 1] = PADDING;
    }
    if ((r = fixed(0x20, 0x4D, 0xAA, 0x55, (BYTE)(pairs - 1), NULL)) != 1)
        return fail(R_ECHO38, "TT 20 (4D) result %lu", r);
    n = buffer_tt(0x38, buf, (WORD)(2 * pairs), &t);
    stats[R_ECHO38].strobes += 4 + 2 * pairs;
    if (n != 1 || t.BufferPtr != buf + 2 * pairs)
        return fail(R_ECHO38, "TT 38 result %lu, %u of %lu bytes", n,
                    (unsigned)(t.BufferPtr - buf), (unsigned long)(2 * pairs));
    for (i = 0; i < pairs; i++) {
        BYTE expected = (BYTE)(0x80 | ((sent[i] & 0x0F) << 3) | 0x07);
        if (buf[2 * i + 1] != expected)
            return fail(R_ECHO38, "pair %lu of %lu: sent %02X, status image %02X, expected %02X",
                        i, pairs, sent[i], buf[2 * i + 1], expected);
    }
    return 1;
}

static int round_vectors(void)
{
    BYTE buf[2 * MAX_PAIRS], sent[MAX_PAIRS];
    LtTransfer_t t;
    DWORD pairs = 1 + rnd() % MAX_PAIRS, i, r, n, bad = (DWORD)-1;
    BYTE ignore = (BYTE)rnd(), tested = (BYTE)~ignore;
    if (tested && (rnd() & 1)) {
        BYTE bit;
        do bit = (BYTE)(1 << (rnd() % 8)); while (!(bit & tested));
        bad = rnd() % pairs;
        for (i = 0; i < pairs; i++) sent[i] = (BYTE)(rnd() | tested);
        sent[bad] &= (BYTE)~bit;
        planted++;
    } else {
        for (i = 0; i < pairs; i++) sent[i] = (BYTE)(rnd() | tested);
    }
    for (i = 0; i < pairs; i++) {
        buf[2 * i] = sent[i];
        buf[2 * i + 1] = PADDING;
    }
    if ((r = fixed(0x20, 0x4D, 0xAA, 0x55, (BYTE)(pairs - 1), NULL)) != 1)
        return fail(R_VECTORS, "TT 20 (4D) result %lu", r);
    memset(&t, 0, sizeof t);
    t.BufferPtr = buf;
    t.RequestSize = (WORD)pairs;
    t.TestVecSize = 2;
    t.CheckBitsIgnore = ignore;
    n = kp_call(0x2D, &t);
    if (bad == (DWORD)-1) {
        stats[R_VECTORS].strobes += 4 + 2 * pairs;
        if (n != 1 || t.CheckFailed || t.RequestSize != 0xFFFF || t.BufferPtr != buf + 2 * pairs
            || t.CheckBitsActual != sent[pairs - 1])
            return fail(R_VECTORS, "%lu vectors, ignore %02X: result %lu, CheckFailed %lu, RS %u, "
                        "%u bytes sent, CheckBitsActual %02X (expected pass, last %02X)",
                        pairs, ignore, n, t.CheckFailed, t.RequestSize, (unsigned)(t.BufferPtr - buf),
                        t.CheckBitsActual, sent[pairs - 1]);
        return 1;
    }
    stats[R_VECTORS].strobes += 4 + 2 * (bad + 1);
    if (n != 1 || !t.CheckFailed || t.RequestSize != pairs - bad - 1
        || t.BufferPtr != buf + 2 * (bad + 1) || t.CheckBitsActual != sent[bad]) {
        fail(R_VECTORS, "%lu vectors, ignore %02X, planted %02X at %lu: result %lu, CheckFailed %lu, "
             "RS %u, %u bytes sent, CheckBitsActual %02X", pairs, ignore, sent[bad], bad, n,
             t.CheckFailed, t.RequestSize, (unsigned)(t.BufferPtr - buf), t.CheckBitsActual);
        resynchronise();
        return 0;
    }
    caught++;
    /* finish the Echo Many with the pairs after the failing one */
    if (pairs - bad - 1 > 0) {
        BYTE *rest = t.BufferPtr;
        n = buffer_tt(0x2C, rest, (WORD)(2 * (pairs - bad - 1)), &t);
        stats[R_VECTORS].strobes += 2 * (pairs - bad - 1);
        if (n != 1 || t.BufferPtr != buf + 2 * pairs)
            return fail(R_VECTORS, "TT 2C for the rest: result %lu", n);
    }
    return 1;
}

static int round_ver2e(BYTE *out)
{
    BYTE buf[VERSION_LEN + 8], len = 0;
    LtTransfer_t t;
    DWORD r, n;
    if ((r = fixed(0x24, 0x51, 0xAA, 0x55, PADDING, &len)) != 1 || len != VERSION_LEN)
        return fail(R_VER2E, "TT 24 (51): result %lu, length %u", r, len);
    memset(buf, 0, sizeof buf);
    n = buffer_tt(0x2E, buf, VERSION_LEN, &t);
    stats[R_VER2E].strobes += 4 + VERSION_LEN;
    if (out) { memcpy(out, buf, VERSION_LEN); return n == 1; }
    if (n != 1 || memcmp(buf, version_ref, VERSION_LEN) != 0)
        return fail(R_VER2E, "TT 2E result %lu, \"%.33s\"", n, (char *)buf);
    return 1;
}

static int round_ver35(void)
{
    BYTE buf[VERSION_LEN + 8], len = 0;
    LtTransfer_t t;
    DWORD r, n;
    if ((r = fixed(0x24, 0x51, 0xAA, 0x55, PADDING, &len)) != 1 || len != VERSION_LEN)
        return fail(R_VER35, "TT 24 (51): result %lu, length %u", r, len);
    memset(buf, 0, sizeof buf);
    /* Read before each of the 33 strobes: the length again, then characters
       0..31. The last strobe clocks out the terminating zero, unread. */
    n = buffer_tt(0x35, buf, VERSION_LEN, &t);
    stats[R_VER35].strobes += 4 + VERSION_LEN;
    if (n != 1 || buf[0] != VERSION_LEN || memcmp(buf + 1, version_ref, VERSION_LEN - 1) != 0)
        return fail(R_VER35, "TT 35 result %lu: %02X \"%.32s\"", n, buf[0], (char *)buf + 1);
    return 1;
}

static int round_echo23(void)
{
    BYTE v = (BYTE)rnd(), b = 0;
    DWORD r = fixed(0x23, 0x4C, v, PADDING, 0, &b);
    stats[R_ECHO23].strobes += 3;
    if (r != 1 || b != v) return fail(R_ECHO23, "sent %02X, got %02X, result %lu", v, b, r);
    return 1;
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    HMODULE dll;
    WD_KERNEL_PLUGIN kp;
    LTPortSpec_t port = { 0x378, 20000 };
    DWORD n, seed = GetTickCount() | 1;
#else
    const char *hex_path = "build/usb2lt48.hex";
    int server_port = 0;
    char why[600];
    int rc;
    DWORD seed = (DWORD)time(NULL) | 1;
#endif
    double seconds = 60, start, last_report, now;
    unsigned long total = 0, total_failures = 0;
    int i;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = strtoul(argv[++i], NULL, 0) | 1;
#ifndef _WIN32
        else if (!strcmp(argv[i], "--extension") && i + 1 < argc) hex_path = argv[++i];
        else if (!strcmp(argv[i], "--server") && i + 1 < argc) server_port = atoi(argv[++i]);
#endif
        else { printf("usage: test_shim_stress [--seconds N] [--seed S]%s\n",
#ifdef _WIN32
                      ""
#else
                      " [--extension HEX | --server PORT]"
#endif
                      ); return 2; }
    }
    rng = seed;
#ifdef _WIN32
    QueryPerformanceFrequency(&freq);
    SetConsoleCtrlHandler(on_ctrl_c, TRUE);

    dll = LoadLibraryA("usb2lt48.dll");
    if (!dll) { printf("usb2lt48.dll not found\n"); return 1; }
    u48_CreateFileA = (CreateFileA_t)GetProcAddress(dll, "U48_CreateFileA");
    u48_DeviceIoControl = (DeviceIoControl_t)GetProcAddress(dll, "U48_DeviceIoControl");
    u48_CloseHandle = (CloseHandle_t)GetProcAddress(dll, "U48_CloseHandle");
    if (!u48_CreateFileA || !u48_DeviceIoControl || !u48_CloseHandle) { printf("exports missing\n"); return 1; }
    drv = u48_CreateFileA("\\\\.\\WINDRVR", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    memset(&kp, 0, sizeof kp);
    kp.pcDriverName = "LTKP1";
    kp.pOpenData = &port;
    u48_DeviceIoControl(drv, IOCTL_1A_KP_OPEN, &kp, sizeof kp, NULL, 0, &n, NULL);
    plugin = kp.hKernelPlugIn;
    if (!plugin) { printf("KP_OPEN failed\n"); return 1; }
#else
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    u48_log = log_to_stderr;
    if (server_port) {
        /* The same, through the server on this machine: claim the first
           adapter, enter the mode with the LT48 reset. */
        MpWriter w;
        U48Reply r;
        server = u48c_connect("127.0.0.1", server_port, "test_shim_stress", why, sizeof why);
        if (!server) { printf("%s\n", why); return 1; }
        mp_w_init(&w);
        mp_w_array(&w, 2);
        mp_w_str(&w, "");
        mp_w_map(&w, 0);
        if (!u48c_call(server, "claim", &w, &r) || r.code) {
            printf("claim: %s (code %d)\n", r.text, r.code);
            return 1;
        }
        printf("LT48 server: claimed %.*s\n", (int)mp_map_get(r.result, "instance_id")->u.s.len,
               (const char *)mp_map_get(r.result, "instance_id")->u.s.p);
        u48c_reply_free(&r);
        mp_w_free(&w);
        mp_w_init(&w);
        mp_w_array(&w, 1);
        mp_w_map(&w, 1);
        mp_w_str(&w, "reset_lt48");
        mp_w_bool(&w, 1);
        rc = u48c_call(server, "enter", &w, &r) && !r.code ? (int)mp_get_int(r.result, "return_code", -1) : -1;
        mp_w_free(&w);
        u48c_reply_free(&r);
        if (rc != RC_SUCCESS) {
            printf("enter: ReturnCode %d\n", rc);
            u48c_close(server);
            return 1;
        }
    } else {
        usb = u48_usb_linux_open(NULL, hex_path, 0, NULL, why, sizeof why);
        if (!usb) { printf("%s\n", why); return 1; }
        /* As KP_OPEN, the first in a process: enter the mode with the Driver
           Board powered, and reset the LT48 (shim spec 5.7). */
        u48_session_init(&session, u48_usb_linux_transport(usb), MODE_USB2LT48 | MODE_DRIVER_POWER, 20000);
        u48_session_request_reset(&session);
        rc = u48_session_enter(&session);
        if (rc != RC_SUCCESS) {
            printf("Entering USB2LT48_MODE: ReturnCode %d (7 no Driver Board, 8 LT48 unpowered, "
                   "10 LT48 reset failed)\n", rc);
            u48_session_leave(&session);
            u48_usb_linux_close(usb);
            return 1;
        }
    }
#endif

    if (fixed(0x1D, 0x00, 0, 0, 0, NULL) != 1 || !round_ver2e(version_ref)
        || memcmp(version_ref, "LabTool-48", 10) != 0) {
        printf("The LT48 does not answer (version string \"%.33s\")\n", (char *)version_ref);
        return 1;
    }
    printf("LT48: \"%s\". Seed %lu, %.0f s (Ctrl+C stops)\n", (char *)version_ref,
           (unsigned long)seed, seconds);
    /* The LT48's LEDs show the run across the room (LABTOOL_OP_40):
       orange while it runs, green when it has finished. */
    fixed(0x1E, 0x40, LED_ORANGE, 0, 0, NULL);

    start = last_report = now_ms();
    while (!stop_requested && (now = now_ms()) - start < seconds * 1000.0) {
        int type = (int)(rnd() % 10);
        double t0;
        type = type < 3 ? R_ECHO38 : type < 6 ? R_VECTORS : type < 7 ? R_VER2E : type < 8 ? R_VER35 : R_ECHO23;
        t0 = now_ms();
        switch (type) {
        case R_ECHO38:  round_echo38(); break;
        case R_VECTORS: round_vectors(); break;
        case R_VER2E:   round_ver2e(NULL); break;
        case R_VER35:   round_ver35(); break;
        default:        round_echo23(); break;
        }
        stats[type].ms += now_ms() - t0;
        stats[type].rounds++;
        total++;
        if (now - last_report >= 10000.0) {
            unsigned long long strobes = 0;
            total_failures = 0;
            for (i = 0; i < ROUND_TYPES; i++) { strobes += stats[i].strobes; total_failures += stats[i].failures; }
            printf("[%6.0f s] rounds %lu  strobes %llu  failures %lu\n", (now - start) / 1000.0,
                   total, strobes, total_failures);
            last_report = now;
        }
    }

    total_failures = 0;
    printf("\nAfter %.1f s, seed %lu:\n", (now_ms() - start) / 1000.0, (unsigned long)seed);
    printf("  %-8s %9s %9s %12s %10s\n", "round", "rounds", "failures", "strobes", "us/strobe");
    for (i = 0; i < ROUND_TYPES; i++) {
        printf("  %-8s %9lu %9lu %12llu %10.2f\n", round_names[i], stats[i].rounds, stats[i].failures,
               stats[i].strobes, stats[i].strobes ? stats[i].ms * 1000.0 / (double)stats[i].strobes : 0.0);
        total_failures += stats[i].failures;
    }
    printf("  planted failing vectors %lu, reported exactly %lu\n", planted, caught);

    fixed(0x1D, 0x00, 0, 0, 0, NULL);
    fixed(0x1E, 0x40, LED_GREEN, 0, 0, NULL);
#ifdef _WIN32
    u48_DeviceIoControl(drv, IOCTL_1B_KP_CLOSE, &kp, sizeof kp, NULL, 0, &n, NULL);
    u48_CloseHandle(drv);
#else
    if (server) {
        U48Reply r;
        if (u48c_call(server, "release", NULL, &r)) u48c_reply_free(&r);
        u48c_close(server);
    } else {
        u48_session_leave(&session);
        u48_usb_linux_close(usb);
    }
#endif
    printf(total_failures ? "RESULT: %lu FAILURES\n" : "RESULT: no failures\n", total_failures);
    return total_failures ? 1 : 0;
}
