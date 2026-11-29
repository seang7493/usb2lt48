/*
 * test_shim_hw.c - layer 4 test: talks to a real LT48 through the shim DLL
 * in normal-DLL mode, the way LT48WDR.exe talks to the old driver
 * (CreateFile on \\.\WINDRVR, the WinDriver IOCTLs, kernel plug-in calls).
 *
 * Only harmless LT48 commands are used (parallel interface spec, section
 * 8): NOP, Set LEDs, Echo, Echo Many, Delay and the firmware version
 * string. Keep the ZIF socket empty.
 *
 * Needs: the extension loaded (usb2lt48_load), the Driver Board and a
 * powered LT48, and usb2lt48.dll next to this program.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <string.h>

#define WINDRVR_IOCTL(n) ((DWORD)CTL_CODE(0x8000 + 5432, 0x0901 + (n), METHOD_NEITHER, FILE_ANY_ACCESS))
#define IOCTL_0F_WINDRIVER_VERSION WINDRVR_IOCTL(0x0F)
#define IOCTL_1A_KP_OPEN           WINDRVR_IOCTL(0x1A)
#define IOCTL_1B_KP_CLOSE          WINDRVR_IOCTL(0x1B)
#define IOCTL_1C_KP_CALL           WINDRVR_IOCTL(0x1C)
#define IOCTL_02_INOUT_PORT        WINDRVR_IOCTL(0x02)
#define IOCTL_26_SLEEP             WINDRVR_IOCTL(0x26)
#define WP_BYTE 0x0D

typedef struct { DWORD cmdTrans, dwPort, dwBytes, fAutoinc, dwOptions, Data; } WD_TRANSFER;
typedef struct { DWORD dwMicroSeconds, dwOptions; } WD_SLEEP;

/* Padding bytes: D0h, as the vendor's application (parallel interface spec,
   5.1). Taken as an opcode it is 50h, the soft reset, which only acts with
   AA 55 after it; taken as FPGA data it names socket pin 52, which does
   not exist. (00h would drive socket pin 0 low.) */
#define PADDING 0xD0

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

static CreateFileA_t u48_CreateFileA;
static DeviceIoControl_t u48_DeviceIoControl;
static CloseHandle_t u48_CloseHandle;
static HANDLE drv;
static DWORD plugin;
static int failures;

static void check(int ok, const char *what, const char *detail)
{
    printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, detail ? "  " : "", detail ? detail : "");
    if (!ok) failures++;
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

/* A fixed-length TT with an opcode and up to three parameters */
static DWORD fixed(DWORD tt, BYTE op, BYTE p1, BYTE p2, BYTE p3, BYTE *returned)
{
    LtTransfer_t t;
    DWORD r;
    memset(&t, 0, sizeof t);
    t.OpcodeByte = op; t.ParamByte_1 = p1; t.ParamByte_2 = p2; t.ParamByte_3 = p3;
    r = kp_call(tt, &t);
    if (returned) *returned = (BYTE)t.ReturnData_ResumeData;
    return r;
}

int main(void)
{
    HMODULE dll = LoadLibraryA("usb2lt48.dll");
    WD_VERSION version;
    WD_KERNEL_PLUGIN kp;
    LTPortSpec_t port = { 0x378, 20000 };
    LtTransfer_t t;
    char detail[200];
    BYTE b, buffer[600];
    DWORD n, r, i;
    LARGE_INTEGER f, t0, t1;

    if (!dll) { printf("usb2lt48.dll not found\n"); return 1; }
    u48_CreateFileA = (CreateFileA_t)GetProcAddress(dll, "U48_CreateFileA");
    u48_DeviceIoControl = (DeviceIoControl_t)GetProcAddress(dll, "U48_DeviceIoControl");
    u48_CloseHandle = (CloseHandle_t)GetProcAddress(dll, "U48_CloseHandle");
    if (!u48_CreateFileA || !u48_DeviceIoControl || !u48_CloseHandle) { printf("exports missing\n"); return 1; }

    drv = u48_CreateFileA("\\\\.\\WINDRVR", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    check(drv != INVALID_HANDLE_VALUE, "CreateFileA \\\\.\\WINDRVR", NULL);
    memset(&version, 0, sizeof version);
    u48_DeviceIoControl(drv, IOCTL_0F_WINDRIVER_VERSION, &version, sizeof version, NULL, 0, &n, NULL);
    sprintf(detail, "%lu \"%s\"", (unsigned long)version.dwVer, version.cVer);
    check(version.dwVer >= 505, "WinDriver version >= 505", detail);

    QueryPerformanceFrequency(&f);
    memset(&kp, 0, sizeof kp);
    kp.pcDriverName = "LTKP1";
    kp.pOpenData = &port;
    QueryPerformanceCounter(&t0);
    u48_DeviceIoControl(drv, IOCTL_1A_KP_OPEN, &kp, sizeof kp, NULL, 0, &n, NULL);
    QueryPerformanceCounter(&t1);
    plugin = kp.hKernelPlugIn;
    sprintf(detail, "%.0f ms", (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart);
    check(plugin != 0, "KP_OPEN LTKP1 (adapter found, Driver Board powered)", detail);
    if (!plugin) return 1;
    check((t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart >= 300,
          "KP_OPEN took the LT48 reset's time (LT48_RESET, >= 300 ms)", detail);

    memset(&t, 0, sizeof t);
    t.VersionInfoPtr = &version;
    r = kp_call(0x2F, &t);
    sprintf(detail, "%lu \"%s\"", (unsigned long)version.dwVer, version.cVer);
    check(r == 1 && strstr(version.cVer, " for") != NULL, "TT 2F plug-in version (contains \" for\")", detail);

    check(fixed(0x1D, 0x00, 0, 0, 0, NULL) == 1, "TT 1D: NOP", NULL);
    check(fixed(0x1E, 0x40, 0x07, 0, 0, NULL) == 1, "TT 1E: Set LEDs, all on", NULL);

    /* Closing and opening again (DataMan-48 does) is a new session but not
       a new process: the LT48 is not reset again, so what the application
       loaded into it survives. The reopen is quicker than the first open
       by about the reset's time. */
    {
        double first = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart, again;
        u48_DeviceIoControl(drv, IOCTL_1B_KP_CLOSE, &kp, sizeof kp, NULL, 0, &n, NULL);
        kp.hKernelPlugIn = 0;
        QueryPerformanceCounter(&t0);
        u48_DeviceIoControl(drv, IOCTL_1A_KP_OPEN, &kp, sizeof kp, NULL, 0, &n, NULL);
        QueryPerformanceCounter(&t1);
        plugin = kp.hKernelPlugIn;
        again = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
        sprintf(detail, "%.0f ms (first open %.0f ms)", again, first);
        check(plugin != 0 && again < first - 200,
              "KP_CLOSE, KP_OPEN again: no LT48 reset (>= 200 ms quicker)", detail);
        if (!plugin) return 1;
        check(fixed(0x1D, 0x00, 0, 0, 0, NULL) == 1, "TT 1D: NOP after reopening", NULL);
    }

    /* The application's own LT48 reset: nReset asserted through the
       control register (base + 2, bit 1), a sleep, then released. The
       shim resets the LT48 when it is asserted (the pin's falling edge,
       about 0.36 s); asserting it again while asserted, and releasing it,
       do nothing. */
    {
        WD_TRANSFER io = { WP_BYTE, 0x378 + 2, 1, 0, 0, 0x0C | 0x02 };
        WD_SLEEP sl = { 100000, 0 };
        double ms;
        QueryPerformanceCounter(&t0);
        u48_DeviceIoControl(drv, IOCTL_02_INOUT_PORT, &io, sizeof io, NULL, 0, &n, NULL);
        QueryPerformanceCounter(&t1);
        ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
        sprintf(detail, "%.0f ms", ms);
        check(ms >= 300, "IOCTL_02: nReset asserted -> LT48 reset (>= 300 ms)", detail);
        QueryPerformanceCounter(&t0);
        u48_DeviceIoControl(drv, IOCTL_02_INOUT_PORT, &io, sizeof io, NULL, 0, &n, NULL);
        u48_DeviceIoControl(drv, IOCTL_26_SLEEP, &sl, sizeof sl, NULL, 0, &n, NULL);
        io.Data = 0x0C;
        u48_DeviceIoControl(drv, IOCTL_02_INOUT_PORT, &io, sizeof io, NULL, 0, &n, NULL);
        QueryPerformanceCounter(&t1);
        ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
        sprintf(detail, "%.0f ms", ms);
        check(ms < 250, "IOCTL_02: asserted again, IOCTL_26 sleep 100 ms, released -> no reset (< 250 ms)",
              detail);
        check(fixed(0x1D, 0x00, 0, 0, 0, NULL) == 1, "TT 1D: NOP after the reset", NULL);
    }

    /* Echo Single Byte: 4C, Di, padding; Do is read after the third strobe */
    {
        static const BYTE values[] = { 0x00, 0xFF, 0x12, 0x5A, 0xA5, 0x80, 0x01 };
        int ok = 1;
        for (i = 0; i < sizeof values; i++) {
            r = fixed(0x23, 0x4C, values[i], PADDING, 0, &b);
            if (r != 1 || b != values[i]) {
                ok = 0;
                sprintf(detail, "sent %02X, got %02X (result %lu)", values[i], b, (unsigned long)r);
            }
        }
        check(ok, "TT 23: Echo Single Byte, 7 values", ok ? NULL : detail);
    }

    /* Firmware version string: 51 AA 55 + padding gives the length, then TT 2E
       receives it (the data lines still hold the padding byte) */
    r = fixed(0x24, 0x51, 0xAA, 0x55, PADDING, &b);
    memset(buffer, 0, sizeof buffer);
    memset(&t, 0, sizeof t);
    t.BufferPtr = buffer;
    t.RequestSize = b;
    n = kp_call(0x2E, &t);
    sprintf(detail, "length %u: \"%s\"", b, (char *)buffer);
    check(r == 1 && n == 1 && t.RequestSize == 0xFFFF && t.BufferPtr == buffer + b
          && strncmp((char *)buffer, "LabTool-48", 10) == 0,
          "TT 24 + TT 2E: firmware version string", detail);

    /* Echo Many Bytes: 4D AA 55 (N-1), then N pairs (Di, padding) with TT 38;
       the status image after each padding strobe holds Di's low nibble */
    {
        DWORD pairs = 250, bad = 0;
        BYTE sent[250];
        double ms;
        r = fixed(0x20, 0x4D, 0xAA, 0x55, (BYTE)(pairs - 1), NULL);
        for (i = 0; i < pairs; i++) {
            sent[i] = (BYTE)(i * 37 + 11);
            buffer[2 * i] = sent[i];
            buffer[2 * i + 1] = PADDING;
        }
        memset(&t, 0, sizeof t);
        t.BufferPtr = buffer;
        t.RequestSize = (WORD)(2 * pairs);
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        n = kp_call(0x38, &t);
        QueryPerformanceCounter(&t1);
        ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
        for (i = 0; i < pairs; i++)
            if (buffer[2 * i + 1] != (BYTE)(0x80 | ((sent[i] & 0x0F) << 3) | 0x07)) bad++;
        sprintf(detail, "%lu of %lu wrong, %.1f ms for %lu strobes", (unsigned long)bad,
                (unsigned long)pairs, ms, (unsigned long)(2 * pairs));
        check(r == 1 && n == 1 && bad == 0 && t.BufferPtr == buffer + 2 * pairs,
              "TT 20 + TT 38: Echo Many Bytes, 250 pairs, status images", detail);
    }

    /* A timeout: Delay 100 ms (4F E8 03) with a 10 ms timeout. TT 23 waits
       after its third strobe: timeout code 6. TT 29 then collects the byte
       once the LT48 is ready again. */
    memset(&t, 0, sizeof t);
    t.ConfigTimeout_BaseAddr = 2500;            /* x 4 us = 10 ms */
    kp_call(0x2B, &t);
    /* The LT48 clears Busy once it has the Delay's last parameter, then
       delays: the next byte (a NOP) stays unaccepted until the delay ends. */
    r = fixed(0x1F, 0x4F, 0xE8, 0x03, 0, NULL);
    check(r == 1, "TT 1F: Delay 100 ms (4F E8 03)", NULL);
    QueryPerformanceCounter(&t0);
    r = fixed(0x21, 0x00, 0, 0, 0, NULL);
    QueryPerformanceCounter(&t1);
    sprintf(detail, "result %lu after %.1f ms", (unsigned long)r,
            (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart);
    check(r == 6, "TT 21: NOP during the delay, 10 ms timeout -> code 6", detail);
    r = fixed(0x1D, 0x00, 0, 0, 0, NULL);
    check(r == 2, "TT 1D while still busy -> code 2 (first wait)", NULL);
    Sleep(150);
    r = fixed(0x29, 0, 0, 0, 0, &b);
    check(r == 1, "TT 29 after the delay: resumes, byte returned", NULL);
    memset(&t, 0, sizeof t);
    t.ConfigTimeout_BaseAddr = 20000;
    kp_call(0x2B, &t);
    check(fixed(0x1D, 0x00, 0, 0, 0, NULL) == 1, "TT 1D: NOP again", NULL);

    check(fixed(0x1E, 0x40, 0x00, 0, 0, NULL) == 1, "TT 1E: Set LEDs, all off", NULL);

    u48_DeviceIoControl(drv, IOCTL_1B_KP_CLOSE, &kp, sizeof kp, NULL, 0, &n, NULL);
    check(u48_CloseHandle(drv), "KP_CLOSE and CloseHandle (Driver Board off)", NULL);
    printf(failures ? "%d FAILED\n" : "ALL PASS\n", failures);
    return failures ? 1 : 0;
}
