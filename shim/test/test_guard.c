/*
 * test_guard.c - the guard for the LabTool-48XP's software on an LT48
 * (u48_guard.h).
 *
 *   With USB2LT48_VERSION_TEXT set, "hw" must read that text instead.
 *
 *   test_guard        no hardware: transfers, and whether they may be sent
 *   test_guard hw     on the real LT48 through the DLL, as the 48XP's
 *                     software would: its layout, its plug-in name. Echo,
 *                     version string, EEPROM read and an FPGA byte (02:
 *                     socket pin 1 an input) must work; an EEPROM write
 *                     must be refused and the EEPROM read the same
 *                     afterwards. ZIF socket empty.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../u48_guard.h"

static int failures;

static void check(int ok, const char *what)
{
    if (!ok) { failures++; printf("FAIL %s\n", what); }
}

/* ---- Without hardware --------------------------------------------------------- */
static U48Guard g;

/* One transfer: the fields, and whether it passes. If so it is taken as
   sent, with return_data the (last) byte read. */
static int pass(int tt, int op, int p1, int p2, int p3, const char *bytes, int n, u32 return_data)
{
    U48Transfer x;
    U48Guard next;
    u8 buffer[300];
    memset(&x, 0, sizeof x);
    memset(buffer, 0, sizeof buffer);
    if (bytes) memcpy(buffer, bytes, n);
    x.opcode_byte = (u8)op;
    x.param[0] = (u8)p1; x.param[1] = (u8)p2; x.param[2] = (u8)p3;
    x.buffer = buffer;
    x.request_size = (u16)n;
    x.test_vec_size = 1;
    if (!u48_guard_check(&g, &next, tt, &x)) return 0;
    x.return_data = return_data;
    x.buffer_advance = n;
    if (n) buffer[n - 1] = (u8)return_data;
    u48_guard_done(&g, &next, tt, 1, &x);
    return 1;
}

/* The command in progress takes exactly one more strobe: 3Fh is then the
   byte of a read, and after it a refused opcode */
static int ends_after_next(void)
{
    return pass(0x1D, 0x3F, 0, 0, 0, NULL, 0, 0) && !pass(0x1D, 0x3F, 0, 0, 0, NULL, 0, 0) && g.blocked == 0x3F;
}

static void without_hardware(void)
{
    static const int allowed[] = { 0x00, 0x3E, 0x40, 0x49, 0x4C, 0x4E, 0x4F, 0x50, 0x51 };
    int op, i, round;

    for (op = 0; op < 256; op++) {              /* every opcode, by itself */
        int want = 0;
        for (i = 0; i < (int)(sizeof allowed / sizeof allowed[0]); i++) want |= allowed[i] == (op & 0x7F);
        u48_guard_reset(&g);
        if (pass(0x1D, op, 0, 0, 0, NULL, 0, 0) != want) { failures++; printf("FAIL opcode %02X\n", op); }
        u48_guard_reset(&g);
        check(pass(0x25, 0, op, 0, 0, NULL, 0, 0), "an FPGA byte");
    }
    u48_guard_reset(&g);
    for (round = 0; round < 2; round++) {       /* the 48XP software's own start */
        check(pass(0x36, 0, 0, 0, 0, "\x4C\x55", 2, 0), "echo, opcode and byte");
        check(pass(0x2E, 0, 0, 0, 0, NULL, 1, 0), "echo, read");
        check(pass(0x1D, 0x51, 0, 0, 0, NULL, 0, 0), "version, opcode");
        check(pass(0x25, 0, 0xAA, 0, 0, NULL, 0, 0) && pass(0x25, 0, 0x55, 0, 0, NULL, 0, 0)
              && pass(0x25, 0, 0, 0, 0, NULL, 0, 0), "version, AA 55 00");
        check(!pass(0x2E, 0, 0, 0, 0, NULL, 1, 0), "version: strobes before the count is read");
        check(pass(0x29, 0, 0, 0, 0, NULL, 0, 33), "version, count");
        check(pass(0x2E, 0, 0, 0, 0, NULL, 32, 0) && ends_after_next(), "version, text");
        check(pass(0x36, 0, 0, 0, 0, "\x51\xAA\x55", 3, 0) && pass(0x37, 0, 0, 0, 0, NULL, 1, 33), "version again");
        check(pass(0x37, 0, 0, 0, 0, NULL, 32, 0) && ends_after_next(), "version again, text");
        check(pass(0x36, 0, 0, 0, 0, "\x3E\x40\x30\x01", 4, 0), "EEPROM read");
        check(pass(0x2E, 0, 0, 0, 0, NULL, 3, 0) && ends_after_next(), "EEPROM read, two words");
        check(!pass(0x36, 0, 0, 0, 0, "\x3F\xAA\x55\x40\x30\x01", 6, 0) && g.blocked == 0x3F, "EEPROM write");
        check(!pass(0x2C, 0, 0, 0, 0, "\x12\x34", 2, 0), "EEPROM write, data");
        check(pass(0x1D, 0, 0, 0, 0, NULL, 0, 0) && pass(0x2C, 0, 0, 0, 0, "\x02\x06", 2, 0), "FPGA bytes after a NOP");
    }
    check(!pass(0x36, 0, 0, 0, 0, "\x4C\x55\x00\x3F", 4, 0) && g.blocked == 0x3F, "a write after an echo");
    check(!pass(0x36, 0, 0, 0, 0, "\x50\xAA\x3F", 3, 0), "a wrong confirmation byte");
    check(!pass(0x34, 0, 0, 0, 0, "\x00", 1, 0) && !pass(0x3E, 0, 0, 0, 0, "\x00", 1, 0), "vectors, resumes");
    {
        U48Guard next;
        U48Transfer x;
        memset(&x, 0, sizeof x);
        check(u48_guard_check(&g, &next, 0x1D, &x), "NOP");
        u48_guard_done(&g, &next, 0x1D, 2, &x);
        check(!pass(0x1D, 0, 0, 0, 0, NULL, 0, 0), "nothing after a timeout");
        u48_guard_reset(&g);
        check(pass(0x1D, 0, 0, 0, 0, NULL, 0, 0), "again after a reset");
    }
}

/* ---- On the LT48 ------------------------------------------------------------------ */
#define WINDRVR_IOCTL(n) ((DWORD)CTL_CODE(0x8000 + 5432, 0x0901 + (n), METHOD_NEITHER, FILE_ANY_ACCESS))
typedef HANDLE (WINAPI *CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef BOOL (WINAPI *DeviceIoControl_t)(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *CloseHandle_t)(HANDLE);
static DeviceIoControl_t control;
static HANDLE drv;
static DWORD plugin_handle;

#pragma pack(push, 1)
typedef struct {
    DWORD first[2], return_data, padding, opcode, param[3], unused;
    DWORD buffer, buffer_high;
    WORD vec_size, request_size;
    DWORD check_failed;
    BYTE actual, ignore;
} TransferXp;
#pragma pack(pop)

static DWORD transfer(DWORD tt, int op, int p1, void *buffer, int n, DWORD *return_data)
{
    TransferXp t;
    struct { DWORD plugin, tt; void *data; DWORD result; } call;
    DWORD returned;
    memset(&t, 0, sizeof t);
    t.opcode = (DWORD)op;
    t.param[0] = (DWORD)p1;
    t.buffer = (DWORD)(ULONG_PTR)buffer;
    t.request_size = (WORD)n;
    call.plugin = plugin_handle;
    call.tt = tt;
    call.data = &t;
    call.result = 0;
    control(drv, WINDRVR_IOCTL(0x1C), &call, sizeof call, NULL, 0, &returned, NULL);
    if (return_data) *return_data = t.return_data;
    return call.result;
}

static int eeprom_read(BYTE *data)
{
    BYTE command[4] = { 0x3E, 0x40, 0x30, 0x01 };
    return transfer(0x36, 0, 0, command, 4, NULL) == 1 && transfer(0x2E, 0, 0, data, 4, NULL) == 1;
}

/* A port access through the driver interface: the byte read */
static DWORD port_io(DWORD command, DWORD port, DWORD data)
{
    DWORD tr[6] = { 0 }, returned;
    tr[0] = command;
    tr[1] = port;
    tr[2] = 1;
    tr[5] = data;
    control(drv, WINDRVR_IOCTL(0x02), tr, sizeof tr, NULL, 0, &returned, NULL);
    return tr[5] & 0xFF;
}

/* One echo through the EPP registers, as the 48XP's software makes it */
static int epp_echo(DWORD base, DWORD value)
{
    port_io(0x0D, base + 3, 0x4C);
    port_io(0x0D, base + 4, value);
    port_io(0x0D, base + 4, 0);
    return port_io(0x0A, base + 1, 0) == 0xA0 && port_io(0x0A, base + 4, 0) == value;
}

static void on_the_lt48(void)
{
    HMODULE dll;
    CreateFileA_t create;
    CloseHandle_t close;
    struct { DWORD handle; const char *name, *path; void *data; } kp = { 0, "LTKPB1", NULL, NULL };
    BYTE echo[2] = { 0x4C, 0x55 }, back = 0, text[256], before[4] = { 0 }, after[4] = { 0 };
    BYTE write[6] = { 0x3F, 0xAA, 0x55, 0x40, 0x30, 0x01 };
    DWORD returned, count = 0;

    SetEnvironmentVariableA("USB2LT48_XP_ON_LT48", "1");
    dll = LoadLibraryA("usb2lt48.dll");
    if (!dll) { check(0, "usb2lt48.dll"); return; }
    create = (CreateFileA_t)GetProcAddress(dll, "U48_CreateFileA");
    control = (DeviceIoControl_t)GetProcAddress(dll, "U48_DeviceIoControl");
    close = (CloseHandle_t)GetProcAddress(dll, "U48_CloseHandle");
    drv = create("\\\\.\\WINDRVR", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    control(drv, WINDRVR_IOCTL(0x1A), &kp, sizeof kp, NULL, 0, &returned, NULL);
    plugin_handle = kp.handle;
    check(kp.handle != 0, "KP_OPEN");
    if (!kp.handle) return;

    check(transfer(0x36, 0, 0, echo, 2, NULL) == 1 && transfer(0x2E, 0, 0, &back, 1, NULL) == 1 && back == 0x55, "echo");
    memset(text, 0, sizeof text);
    check(transfer(0x1D, 0x51, 0, NULL, 0, NULL) == 1 && transfer(0x25, 0, 0xAA, NULL, 0, NULL) == 1
          && transfer(0x25, 0, 0x55, NULL, 0, NULL) == 1 && transfer(0x25, 0, 0, NULL, 0, NULL) == 1
          && transfer(0x29, 0, 0, NULL, 0, &count) == 1, "version, up to the count");
    count &= 0xFF;
    check(transfer(0x2E, 0, 0, text, (int)count, NULL) == 1, "version, text");
    text[255] = 0;
    {
        BYTE ask[3] = { 0x51, 0xAA, 0x55 }, n = 0, again[256] = { 0 };     /* as the software asks next */
        check(transfer(0x36, 0, 0, ask, 3, NULL) == 1 && transfer(0x37, 0, 0, &n, 1, NULL) == 1 && n == count
              && transfer(0x37, 0, 0, again, n, NULL) == 1 && memcmp(again, text, n) == 0, "version again");
    }
    {
        char wanted[128];
        if (GetEnvironmentVariableA("USB2LT48_VERSION_TEXT", wanted, sizeof wanted)) {
            if (strchr(wanted, '|')) *strchr(wanted, '|') = 0;
            check(count == strlen(wanted) + 1 && strcmp((char *)text, wanted) == 0, "the replaced version string");
        }
    }
    printf("Version (%lu bytes): \"%s\"\n", count, (char *)text);
    check(eeprom_read(before), "EEPROM read");
    {
        DWORD spec[2] = { 0x378, 20000 };
        struct { DWORD plugin, tt; void *data; DWORD result; } call;
        BYTE t[54] = { 0 };
        memcpy(t, spec, 4);
        call.plugin = plugin_handle;
        call.tt = 0x2A;                 /* the port's base address */
        call.data = t;
        call.result = 0;
        control(drv, WINDRVR_IOCTL(0x1C), &call, sizeof call, NULL, 0, &returned, NULL);
        check(epp_echo(0x378, 0x55) && epp_echo(0x378, 0xAA) && epp_echo(0x378, 0x00) && epp_echo(0x378, 0xFF),
              "echo through the EPP registers");
        {
            char got[128] = "", wanted[128];        /* the version string the same way */
            DWORD n, i;
            port_io(0x0D, 0x37B, 0x51);
            port_io(0x0D, 0x37C, 0xAA);
            port_io(0x0D, 0x37C, 0x55);
            port_io(0x0D, 0x37C, 0);
            n = port_io(0x0A, 0x37C, 0);
            for (i = 0; i < n && i < sizeof got; i++) {
                port_io(0x0D, 0x37C, 0);
                got[i] = (char)port_io(0x0A, 0x37C, 0);
            }
            got[127] = 0;
            if (!GetEnvironmentVariableA("USB2LT48_VERSION_TEXT", wanted, sizeof wanted)) strcpy(wanted, (char *)text);
            if (strchr(wanted, '|')) *strchr(wanted, '|') = 0;
            check(n == strlen(wanted) + 1 && strcmp(got, wanted) == 0, "version string through the EPP registers");
            check(epp_echo(0x378, 0x5A), "echo after it");
        }
    }
    check(transfer(0x36, 0, 0, write, 6, NULL) == 2, "EEPROM write refused");
    check(transfer(0x25, 0, 0x02, NULL, 0, NULL) == 2, "a byte after it refused");
    check(eeprom_read(after) && memcmp(before, after, 4) == 0, "EEPROM unchanged");
    check(transfer(0x25, 0, 0x02, NULL, 0, NULL) == 1, "FPGA byte");
    check(eeprom_read(after) && memcmp(before, after, 4) == 0, "in step after the FPGA byte");
    printf("EEPROM select 40, words 30, 31: %02X %02X %02X %02X\n", after[0], after[1], after[2], after[3]);

    control(drv, WINDRVR_IOCTL(0x1B), &kp, sizeof kp, NULL, 0, &returned, NULL);
    close(drv);
}

int main(int argc, char **argv)
{
    without_hardware();
    if (argc > 1 && strcmp(argv[1], "hw") == 0) on_the_lt48();
    if (failures) printf("FAILED: %d\n", failures);
    else printf("ALL PASS\n");
    return failures != 0;
}
