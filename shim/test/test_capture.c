/*
 * test_capture.c - makes transfers in the LT48's or the LabTool-48XP's
 * LtTransfer_t layout through the DLL, for the capture. No hardware: the
 * DLL runs in pass-through with \\.\NUL standing in for the WinDriver
 * device, so every call is refused by Windows but recorded all the same.
 *
 *   test_capture PLUGIN DEVICE      e.g. LTKPB1 \\.\NUL
 *
 * With DEVICE \\.\WINDRVR and no pass-through the shim itself answers; only
 * for the 48XP's plug-ins, which it records without opening an adapter.
 * Then KP_OPEN must succeed, every transfer time out (dwResult 2), and the
 * plug-in version be 163; the ECR (base 378h + 402h) must read as
 * USB2LT48_ECR says, then as written.
 *
 * Run by test_capture.py, which sets the environment and reads the capture.
 * Exit code 0: the calls were made and no structure or buffer changed.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WINDRVR_IOCTL(n) ((DWORD)CTL_CODE(0x8000 + 5432, 0x0901 + (n), METHOD_NEITHER, FILE_ANY_ACCESS))
#define KP_OPEN  WINDRVR_IOCTL(0x1A)
#define KP_CALL  WINDRVR_IOCTL(0x1C)
#define PORT_IO  WINDRVR_IOCTL(0x02)

typedef struct { DWORD hKernelPlugIn; const char *name; const char *path; void *open_data; } KernelPlugin;
typedef struct { DWORD hKernelPlugIn; DWORD tt; void *data; DWORD result; } KernelPluginCall;

typedef HANDLE (WINAPI *CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef BOOL (WINAPI *DeviceIoControl_t)(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *CloseHandle_t)(HANDLE);

static void put(BYTE *at, DWORD value, int bytes)
{
    while (bytes--) { *at++ = (BYTE)value; value >>= 8; }
}

int main(int argc, char **argv)
{
    /* TT, then the request: 46h and 47h are the 48XP's test vectors (3 of
       4 bytes; the resume reaches one byte further), 48h has no buffer */
    static const DWORD tts[] = { 0x2C, 0x34, 0x46, 0x47, 0x48 };
    HMODULE dll = LoadLibraryA("usb2lt48.dll");
    CreateFileA_t create;
    DeviceIoControl_t control;
    CloseHandle_t close;
    HANDLE h;
    KernelPlugin plugin;
    DWORD port_spec[2] = { 0x378, 20000 };         /* base address, timeout */
    DWORD returned, i;
    int xp, shim, changed = 0;

    if (argc != 3 || !dll) { printf("usage: test_capture PLUGIN DEVICE (with usb2lt48.dll)\n"); return 2; }
    create = (CreateFileA_t)GetProcAddress(dll, "U48_CreateFileA");
    control = (DeviceIoControl_t)GetProcAddress(dll, "U48_DeviceIoControl");
    close = (CloseHandle_t)GetProcAddress(dll, "U48_CloseHandle");
    if (!create || !control || !close) { printf("exports missing\n"); return 2; }
    xp = strncmp(argv[1], "LTKPB", 5) == 0 || strncmp(argv[1], "LTKPE", 5) == 0;

    shim = _stricmp(argv[2], "\\\\.\\WINDRVR") == 0;
    if (shim && !xp) { printf("only with a 48XP plug-in: anything else opens the adapter\n"); return 2; }

    h = create(argv[2], GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { printf("cannot open %s: %lu\n", argv[2], GetLastError()); return 2; }
    memset(&plugin, 0, sizeof plugin);
    plugin.name = argv[1];
    plugin.open_data = port_spec;
    control(h, KP_OPEN, &plugin, sizeof plugin, NULL, 0, &returned, NULL);
    if (shim) {
        BYTE t[64];
        struct { DWORD version; char text[100]; } v;
        KernelPluginCall call;
        memset(t, 0, sizeof t);
        memset(&v, 0, sizeof v);
        memset(&call, 0, sizeof call);
        put(t + 4, (DWORD)(ULONG_PTR)&v, 4);            /* VersionInfoPtr */
        call.hKernelPlugIn = plugin.hKernelPlugIn;
        call.tt = 0x2F;
        call.data = t;
        control(h, KP_CALL, &call, sizeof call, NULL, 0, &returned, NULL);
        {
            /* cmdTrans (0Ah read, 0Dh write a byte), port, 3 unused, data */
            DWORD read[6] = { 0x0A, 0x77A }, write[6] = { 0x0D, 0x77A, 1, 0, 0, 0x75 }, other[6] = { 0x0A, 0x37A };
            DWORD status[6] = { 0x0A, 0x379 };
            const char *st = getenv("USB2LT48_STATUS");
            const char *ecr = getenv("USB2LT48_ECR");
            DWORD want = ecr ? strtoul(ecr, NULL, 16) : 0;
            control(h, PORT_IO, read, sizeof read, NULL, 0, &returned, NULL);
            control(h, PORT_IO, other, sizeof other, NULL, 0, &returned, NULL);
            control(h, PORT_IO, status, sizeof status, NULL, 0, &returned, NULL);
            if (status[5] != (st ? strtoul(st, NULL, 16) : 0)) {
                printf("status register %02lX\n", status[5]);
                changed = 1;
            }
            if (read[5] != want || other[5] != 0) {
                printf("ECR %02lX, control register %02lX\n", read[5], other[5]);
                changed = 1;
            }
            control(h, PORT_IO, write, sizeof write, NULL, 0, &returned, NULL);
            control(h, PORT_IO, read, sizeof read, NULL, 0, &returned, NULL);
            if (read[5] != (ecr ? 0x75u : 0u)) {
                printf("ECR %02lX after writing 75\n", read[5]);
                changed = 1;
            }
        }
        if (!plugin.hKernelPlugIn || call.result != 1 || v.version != 163) {
            printf("KP_OPEN handle %lu, version %lu\n", plugin.hKernelPlugIn, v.version);
            changed = 1;
        }
    }

    for (i = 0; i < sizeof tts / sizeof tts[0]; i++) {
        BYTE t[64], t_was[64], buffer[32], buffer_was[32];
        KernelPluginCall call;
        DWORD k, at = xp ? 0x2C : 0x28;
        for (k = 0; k < sizeof buffer; k++) buffer[k] = (BYTE)(0xA0 + k);
        memset(t, 0, sizeof t);
        put(t + 0x0C, 0xD0, 4);                         /* PaddingByte */
        put(t + 0x10, 0x3B, 4);                         /* OpcodeByte */
        put(t + 0x14, 0x11, 4);
        put(t + 0x24, (DWORD)(ULONG_PTR)buffer, 4);     /* BufferPtr */
        put(t + at, 4, 2);                              /* TestVecSize */
        put(t + at + 2, 3, 2);                          /* RequestSize */
        put(t + at + 4, 0x12345678, 4);                 /* CheckFailed */
        t[at + 8] = 0x5A;                               /* CheckBitsActual */
        t[at + 9] = 0xC3;                               /* CheckBitsIgnore */
        memcpy(t_was, t, sizeof t);
        memcpy(buffer_was, buffer, sizeof buffer);
        memset(&call, 0, sizeof call);
        call.hKernelPlugIn = 1;
        call.tt = tts[i];
        call.data = t;
        control(h, KP_CALL, &call, sizeof call, NULL, 0, &returned, NULL);
        if (shim && call.result != 2) {
            printf("TT %02lX: dwResult %lu, not a timeout\n", tts[i], call.result);
            changed = 1;
        }
        if (memcmp(t, t_was, sizeof t) || memcmp(buffer, buffer_was, sizeof buffer)) {
            printf("TT %02lX: the structure or the buffer changed\n", tts[i]);
            changed = 1;
        }
    }
    close(h);
    return changed;
}
