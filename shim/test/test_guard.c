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
 *   test_guard hw supply   also the supply: VCCP (5 V) to pin 40, refused
 *                     commands halfway, and everything off again when the
 *                     plug-in closes (see the log; a relay cycle each).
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

/* A program of our own for the LT48 (20 bytes, for B000h): saves A and DPTR,
   writes 5Ah to B014h, restores them, returns. And its fingerprint. */
static const char own_program[] = "\xC0\xE0\xC0\x82\xC0\x83\x90\xB0\x14\x74\x5A\xF0\xD0\x83\xD0\x82\xD0\xE0\x22\x00";

static unsigned long long fingerprint(const char *p, int n)
{
    unsigned long long h = 0xCBF29CE484222325ull;
    while (n--) h = (h ^ (u8)*p++) * 0x100000001B3ull;
    return h;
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
    static const int allowed[] = { 0x00, 0x0F, 0x11, 0x1D, 0x1E, 0x38, 0x39, 0x3A, 0x3E, 0x40, 0x42, 0x43, 0x47, 0x49, 0x4C, 0x4E, 0x4F, 0x50, 0x51, 0x54 };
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
    {   /* memory: only the data RAM, 4800..BFFF */
        static const struct { const char *bytes; int ok; } headers[] = {
            { "\x39\xAA\x55\x00\xB0\x13\x00", 1 }, { "\x3A\xAA\x55\x00\xB0\x13\x00", 1 },
            { "\x39\xAA\x55\x00\x48\xFF\x77", 1 },    /* all of it: 4800, 7800h bytes */
            { "\x39\xAA\x55\x00\x48\x00\x78", 0 },    /* one more */
            { "\x39\xAA\x55\xFF\xBF\x00\x00", 1 }, { "\x39\xAA\x55\xFF\xBF\x01\x00", 0 },
            { "\x39\xAA\x55\xFF\x47\x00\x00", 0 }, { "\x39\xAA\x55\x00\x40\x00\x00", 0 },
            { "\x39\xAA\x55\x00\xC0\x00\x00", 0 }, { "\x3A\xAA\x55\x00\xC8\x00\x00", 0 },
            { "\x39\xAA\x55\x00\xB0\xFF\xFF", 0 }, { "\x39\xAA\x54\x00\xB0\x13\x00", 0 },
        };
        for (i = 0; i < (int)(sizeof headers / sizeof headers[0]); i++) {
            u48_guard_reset(&g);
            if (pass(0x36, 0, 0, 0, 0, headers[i].bytes, 7, (u8)headers[i].bytes[6]) != headers[i].ok) {
                failures++;
                printf("FAIL memory header %d\n", i);
            }
        }
        u48_guard_reset(&g);
        check(pass(0x36, 0, 0, 0, 0, "\x39\xAA\x55\x00\xB0\x13\x00", 7, 0) && g.address == 0xB000 && g.length == 20
              && pass(0x2C, 0, 0, 0, 0, NULL, 19, 0) && ends_after_next(), "memory write of 20 bytes");
        check(!pass(0x1D, 0x3B, 0, 0, 0, NULL, 0, 0) && !pass(0x1D, 0x3C, 0, 0, 0, NULL, 0, 0)
              && !pass(0x1D, 0x3D, 0, 0, 0, NULL, 0, 0) && !pass(0x1D, 0x75, 0, 0, 0, NULL, 0, 0), "running code");
        check(pass(0x36, 0, 0, 0, 0, "\x42\x00\xB0\x11", 4, 0x11) && pass(0x36, 0, 0, 0, 0, "\x43\x00\xB0", 3, 0xB0)
              && ends_after_next(), "memory, single bytes");
        check(!pass(0x36, 0, 0, 0, 0, "\x42\x00\xC0\x11", 4, 0), "a DAC written as memory");
        u48_guard_reset(&g);
    }
    {   /* running: only the allowed program, where it was written */
        const char *write = "\x39\xAA\x55\x00\xB0\x13\x00", *run = "\x3B\xAA\x55\x00\xB0";
        char other[20];
        g.allowed[0] = 0x1234;              /* several may be allowed */
        g.allowed[1] = fingerprint(own_program, 20);
        u48_guard_reset(&g);
        check(!pass(0x36, 0, 0, 0, 0, run, 5, 0xB0), "run before it is written");
        check(pass(0x36, 0, 0, 0, 0, write, 7, 0) && pass(0x36, 0, 0, 0, 0, own_program, 20, 0), "program written");
        check(!pass(0x36, 0, 0, 0, 0, "\x3B\xAA\x55\x01\xB0", 5, 0xB0), "run one byte further on");
        check(pass(0x36, 0, 0, 0, 0, run, 5, 0xB0) && g.running && pass(0x2E, 0, 0, 0, 0, NULL, 200, 0)
              && pass(0x1D, 0x05, 0, 0, 0, NULL, 0, 0) && g.running && pass(0x1D, 0, 0, 0, 0, NULL, 0, 0) && g.running
              && !pass(0x1D, 0x10, 0, 0, 0, NULL, 0, 0) && !pass(0x1D, 0x20, 0, 0, 0, NULL, 0, 0)
              && pass(0x37, 0, 0, 0, 0, NULL, 200, 0) && pass(0x1D, 0, 0, 0, 0, NULL, 0, 0) && pass(0x25, 0, 0x55, 0, 0, NULL, 0, 0), "run, and its bytes");
        check(pass(0x36, 0, 0, 0, 0, "\x39\xAA\x55\x00\x50\x03\x00", 7, 0) && !g.running
              && pass(0x36, 0, 0, 0, 0, "abcd", 4, 0) && pass(0x36, 0, 0, 0, 0, run, 5, 0xB0), "run after a write elsewhere");
        check(!pass(0x36, 0, 0, 0, 0, "\x3B\xAA\x55\x00\x50", 5, 0x50), "not what was written there");
        check(pass(0x36, 0, 0, 0, 0, "\x42\x05\xB0\x11", 4, 0x11) && !pass(0x36, 0, 0, 0, 0, run, 5, 0xB0), "run, changed since");
        memcpy(other, own_program, 20);
        other[10] ^= 1;
        check(pass(0x36, 0, 0, 0, 0, write, 7, 0) && pass(0x36, 0, 0, 0, 0, other, 20, 0)
              && !pass(0x36, 0, 0, 0, 0, run, 5, 0xB0) && g.blocked == 0x3B, "run another program");
        memset(g.allowed, 0, sizeof g.allowed);
        u48_guard_reset(&g);
        check(pass(0x36, 0, 0, 0, 0, write, 7, 0) && pass(0x36, 0, 0, 0, 0, own_program, 20, 0)
              && !pass(0x36, 0, 0, 0, 0, run, 5, 0xB0), "run with none allowed");
        u48_guard_reset(&g);
    }
    check(!pass(0x36, 0, 0, 0, 0, "\x50\xAA\x3F", 3, 0), "a wrong confirmation byte");
    u48_guard_reset(&g);
    check(pass(0x34, 0, 0, 0, 0, "\x02", 1, 0) && pass(0x2D, 0, 0, 0, 0, "\x02\x06", 2, 0), "vectors, FPGA bytes");
    check(pass(0x1D, 0x4C, 0, 0, 0, NULL, 0, 0) && !pass(0x34, 0, 0, 0, 0, "\x00\x00", 2, 0)
          && !pass(0x2D, 0, 0, 0, 0, "\x00\x00", 2, 0), "vectors inside a command");
    u48_guard_reset(&g);
    check(!pass(0x1D, 0x3F, 0, 0, 0, NULL, 0, 0) && !pass(0x34, 0, 0, 0, 0, "\x00", 1, 0), "vectors after a refused command");
    u48_guard_reset(&g);
    check(pass(0x36, 0, 0, 0, 0, "\x47\xAA\x55", 3, 0x55) && pass(0x2E, 0, 0, 0, 0, NULL, 11, 0) && ends_after_next(), "gentle sense");
    check(pass(0x36, 0, 0, 0, 0, "\x0F\x0F", 2, 0x0F) && !pass(0x36, 0, 0, 0, 0, "\x10\x00\x64", 3, 0x64),
          "pull-up DAC, not the supply DACs");
    u48_guard_reset(&g);
    check(pass(0x1D, 0x1D, 0, 0, 0, NULL, 0, 0) && ends_after_next(), "ground relay, its pin in the next transfer");
    check(!pass(0x1D, 0x1C, 0, 0, 0, NULL, 0, 0), "not the VCC relays");
    u48_guard_reset(&g);
    check(pass(0x1D, 0x1E, 0, 0, 0, NULL, 0, 0) && ends_after_next(), "virtual ground");
    check(!pass(0x1D, 0x20, 0, 0, 0, NULL, 0, 0), "not VHH1A");
    /* P1 past pin 48: 1Eh would change a bit in the LT48's internal RAM */
    u48_guard_reset(&g);
    check(pass(0x36, 0, 0, 0, 0, "\x1E\x5E", 2, 0x5E) && pass(0x36, 0, 0, 0, 0, "\x1E\x5F", 2, 0x5F), "virtual ground, pin 48");
    check(!pass(0x36, 0, 0, 0, 0, "\x1E\x60", 2, 0x60) && g.blocked == 0x1E && !pass(0x36, 0, 0, 0, 0, "\x1E\x61", 2, 0x61)
          && !pass(0x36, 0, 0, 0, 0, "\x1E\xD0", 2, 0xD0) && !pass(0x36, 0, 0, 0, 0, "\x1E\xFF", 2, 0xFF), "virtual ground past pin 48");
    check(!pass(0x36, 0, 0, 0, 0, "\x1D\x60", 2, 0x60) && !pass(0x36, 0, 0, 0, 0, "\x1D\xFF", 2, 0xFF), "ground relay past pin 48");
    u48_guard_reset(&g);
    check(pass(0x1D, 0x1E, 0, 0, 0, NULL, 0, 0) && !pass(0x1D, 0x60, 0, 0, 0, NULL, 0, 0), "past pin 48 in the next transfer");
    {   /* the supply: none unless allowed, then VCCP to one pin only */
        u8 rest[8];
        u48_guard_reset(&g);
        check(!pass(0x36, 0, 0, 0, 0, "\x1C\x4F", 2, 0x4F) && !pass(0x36, 0, 0, 0, 0, "\x10\x00\x64", 3, 0x64)
              && !pass(0x36, 0, 0, 0, 0, "\x56\x0A\x01", 3, 1), "no supply by default");
        g.supply_pin = 40;
        u48_guard_reset(&g);
        check(pass(0x36, 0, 0, 0, 0, "\x56\x0A\x01", 3, 1) && pass(0x36, 0, 0, 0, 0, "\x10\x00\x64", 3, 0x64), "limit, VCCP 5 V");
        check(pass(0x36, 0, 0, 0, 0, "\x10\x00\x6E", 3, 0x6E) && !pass(0x36, 0, 0, 0, 0, "\x10\x00\x6F", 3, 0x6F), "VCCP 5.5 V, not 5.55 V");
        check(!pass(0x36, 0, 0, 0, 0, "\x10\x01\x10", 3, 0x10) && !pass(0x36, 0, 0, 0, 0, "\x10\x03\x10", 3, 0x10), "no VHH");
        check(pass(0x36, 0, 0, 0, 0, "\x12\x00\x00\x64\x05\x01\x01", 7, 1) && !pass(0x36, 0, 0, 0, 0, "\x12\x00\x00\x64\x07\x01\x01", 7, 1)
              && !pass(0x36, 0, 0, 0, 0, "\x12\x00\x00\x64\x00\x01\x01", 7, 1) && !pass(0x36, 0, 0, 0, 0, "\x12\x00\x00\xC8\x05\x01\x01", 7, 1), "ramps");
        check(pass(0x36, 0, 0, 0, 0, "\x13\x00\x00\x64", 4, 0x64) && !pass(0x36, 0, 0, 0, 0, "\x14\x00\x00\x00", 4, 0), "fast ramp, no waveform");
        check(!pass(0x36, 0, 0, 0, 0, "\x1C\x47", 2, 0x47) && !pass(0x36, 0, 0, 0, 0, "\x20\x4F", 2, 0x4F) && !g.powered, "VCCP to pin 36, VHH1A to 40");
        check(!pass(0x36, 0, 0, 0, 0, "\x1D\x4F", 2, 0x4F) && !pass(0x36, 0, 0, 0, 0, "\x1E\x4F", 2, 0x4F)
              && pass(0x36, 0, 0, 0, 0, "\x1E\x2F", 2, 0x2F), "no ground on the supply pin");
        check(pass(0x36, 0, 0, 0, 0, "\x1C\x5E", 2, 0x5E) && !pass(0x36, 0, 0, 0, 0, "\x1C\x60", 2, 0x60)
              && !pass(0x36, 0, 0, 0, 0, "\x1C\xCF", 2, 0xCF), "VCC relay past pin 48");
        check(pass(0x1D, 0x1C, 0, 0, 0, NULL, 0, 0) && pass(0x1D, 0x4F, 0, 0, 0, NULL, 0, 0) && g.powered, "VCCP to pin 40");
        check(pass(0x36, 0, 0, 0, 0, "\x49\xAA\x55", 3, 0x55) && !g.powered, "off with the safe state");
        check(pass(0x1D, 0x1C, 0, 0, 0, NULL, 0, 0) && !pass(0x1D, 0x47, 0, 0, 0, NULL, 0, 0)
              && u48_guard_rest(&g, rest) == 1 && rest[0] == 0 && pass(0x36, 0, 0, 0, 0, "\x00", 1, 0) && g.left == 0, "refused halfway: relay");
        check(pass(0x1D, 0x12, 0, 0, 0, NULL, 0, 0) && u48_guard_rest(&g, rest) == 6
              && pass(0x36, 0, 0, 0, 0, (const char *)rest, 6, 0) && g.left == 0, "refused halfway: ramp");
        check(pass(0x1D, 0x4C, 0, 0, 0, NULL, 0, 0) && u48_guard_rest(&g, rest) == 0, "no rest of an echo");
        g.supply_pin = 0;
    }
    u48_guard_reset(&g);
    {   /* an FPGA image: 0ADAh bytes, in pieces */
        int rest = 0x0ADA - 1;
        check(pass(0x36, 0, 0, 0, 0, "\x38\xAA\x55", 3, 0x55), "FPGA image, opcode");
        for (; rest > 256; rest -= 256) check(pass(0x2C, 0, 0, 0, 0, NULL, 256, 0), "FPGA image, data");
        check(pass(0x36, 0, 0, 0, 0, NULL, rest, 0) && g.images == 0 && ends_after_next() && g.images == 1, "FPGA image, end");
    }
    u48_guard_reset(&g);
    check(!pass(0x3E, 0, 0, 0, 0, "\x00", 1, 0), "vectors, resumes");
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

static void on_the_lt48(int supply)
{
    HMODULE dll;
    CreateFileA_t create;
    CloseHandle_t close;
    struct { DWORD handle; const char *name, *path; void *data; } kp = { 0, "LTKPB1", NULL, NULL };
    BYTE echo[2] = { 0x4C, 0x55 }, back = 0, text[256], before[4] = { 0 }, after[4] = { 0 };
    BYTE write[6] = { 0x3F, 0xAA, 0x55, 0x40, 0x30, 0x01 };
    DWORD returned, count = 0;

    SetEnvironmentVariableA("USB2LT48_XP_ON_LT48", "1");
    SetEnvironmentVariableA("USB2LT48_XP_SUPPLY", supply ? "40" : NULL);
    {
        char text_fp[20];
        sprintf(text_fp, "%016I64X", fingerprint(own_program, 20));
        SetEnvironmentVariableA("USB2LT48_XP_RUN", text_fp);
    }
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
    {
        BYTE level[2] = { 0x0F, 0x0F }, on[2] = { 0x11, 0x0F }, off[2] = { 0x11, 0x00 };
        BYTE sense[3] = { 0x47, 0xAA, 0x55 }, pins[12] = { 0 };
        int k;
        check(transfer(0x36, 0, 0, level, 2, NULL) == 1 && transfer(0x36, 0, 0, on, 2, NULL) == 1
              && transfer(0x36, 0, 0, off, 2, NULL) == 1, "pull-ups");
        check(transfer(0x36, 0, 0, "\x54\x54", 2, NULL) == 1, "over-current check, twice");
        check(transfer(0x36, 0, 0, sense, 3, NULL) == 1 && transfer(0x2E, 0, 0, pins, 12, NULL) == 1, "gentle sense");
        {   /* no ground relay (1Dh) here: even a disconnect adds to a relay
               cycle counter in the LT48's EEPROM */
            BYTE vccp[2] = { 0x1C, (40 - 1) << 1 }, vgnd[2] = { 0x1E, (24 - 1) << 1 };
            check(transfer(0x36, 0, 0, vgnd, 2, NULL) == 1, "virtual ground, disconnect pin 24");
            if (!supply) check(transfer(0x36, 0, 0, vccp, 2, NULL) == 2, "VCC relay refused");
        }
        printf("Socket pins, sensed:");
        for (k = 0; k < 12; k++) printf(" %02X", pins[k]);
        printf("\n");
    }
    {
        BYTE wr[7] = { 0x39, 0xAA, 0x55, 0x00, 0xB0, 0x13, 0x00 }, rd[7] = { 0x3A, 0xAA, 0x55, 0x00, 0xB0, 0x13, 0x00 };
        BYTE dac[7] = { 0x39, 0xAA, 0x55, 0x00, 0xC0, 0x00, 0x00 }, run[5] = { 0x3B, 0xAA, 0x55, 0x00, 0xB0 };
        BYTE data[20], got[20] = { 0 };
        int k;
        for (k = 0; k < 20; k++) data[k] = (BYTE)(0x91 + 7 * k);
        check(transfer(0x36, 0, 0, wr, 7, NULL) == 1 && transfer(0x2C, 0, 0, data, 20, NULL) == 1
              && transfer(0x36, 0, 0, rd, 7, NULL) == 1 && transfer(0x2E, 0, 0, got, 20, NULL) == 1
              && memcmp(data, got, 20) == 0, "data RAM written and read back");
        check(transfer(0x36, 0, 0, dac, 7, NULL) == 2 && transfer(0x36, 0, 0, run, 5, NULL) == 2,
              "a DAC and a call refused");
        {   /* our program, allowed below; then one strobe for its "answer", a
               plain FPGA byte here, as ours returns none */
            BYTE clear[4] = { 0x42, 0x14, 0xB0, 0x00 }, peek[3] = { 0x43, 0x14, 0xB0 }, mark = 0, answer;
            check(transfer(0x36, 0, 0, clear, 4, NULL) == 1 && transfer(0x36, 0, 0, wr, 7, NULL) == 1
                  && transfer(0x36, 0, 0, (void *)own_program, 20, NULL) == 1 && transfer(0x36, 0, 0, run, 5, NULL) == 1
                  && transfer(0x2E, 0, 0, &answer, 1, NULL) == 1 && transfer(0x36, 0, 0, peek, 3, NULL) == 1
                  && transfer(0x2E, 0, 0, &mark, 1, NULL) == 1 && mark == 0x5A, "our own program runs");
        }
    }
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
    if (supply && !failures) {
        BYTE sense[3] = { 0x47, 0xAA, 0x55 }, pins[12] = { 1 }, zero[12] = { 0 };
        BYTE limit[3] = { 0x56, 0x0A, 0x01 }, volts[3] = { 0x10, 0x00, 100 }, high[3] = { 0x10, 0x00, 0xC8 };
        if (transfer(0x36, 0, 0, sense, 3, NULL) != 1 || transfer(0x2E, 0, 0, pins, 12, NULL) != 1
            || memcmp(pins, zero, 12)) {
            check(0, "the socket is empty");
        } else {
            check(transfer(0x1D, 0x1C, 0, NULL, 0, NULL) == 1 && transfer(0x1D, (36 - 1) << 1 | 1, 0, NULL, 0, NULL) == 2,
                  "VCCP to pin 36 refused halfway");
            check(transfer(0x36, 0, 0, echo, 2, NULL) == 1 && transfer(0x2E, 0, 0, &back, 1, NULL) == 1 && back == 0x55,
                  "in step after it");
            check(transfer(0x36, 0, 0, limit, 3, NULL) == 1 && transfer(0x36, 0, 0, high, 3, NULL) == 2
                  && transfer(0x36, 0, 0, volts, 3, NULL) == 1, "current limit, VCCP 5 V, not 10 V");
            check(transfer(0x1D, 0x1C, 0, NULL, 0, NULL) == 1 && transfer(0x1D, (40 - 1) << 1 | 1, 0, NULL, 0, NULL) == 1,
                  "VCCP to pin 40");
            check(transfer(0x36, 0, 0, echo, 2, NULL) == 1 && transfer(0x2E, 0, 0, &back, 1, NULL) == 1 && back == 0x55,
                  "echo with VCCP on");
            {   /* refused while a program may run: off with an LT48 reset */
                BYTE wr[7] = { 0x39, 0xAA, 0x55, 0x00, 0xB0, 0x13, 0x00 }, run[5] = { 0x3B, 0xAA, 0x55, 0x00, 0xB0 };
                check(transfer(0x36, 0, 0, wr, 7, NULL) == 1 && transfer(0x36, 0, 0, (void *)own_program, 20, NULL) == 1
                      && transfer(0x36, 0, 0, run, 5, NULL) == 1 && transfer(0x36, 0, 0, write, 6, NULL) == 2,
                      "refused while a program may run");
                check(transfer(0x36, 0, 0, echo, 2, NULL) == 1 && transfer(0x2E, 0, 0, &back, 1, NULL) == 1 && back == 0x55,
                      "echo after the LT48 reset");
            }
        }
    }

    control(drv, WINDRVR_IOCTL(0x1B), &kp, sizeof kp, NULL, 0, &returned, NULL);
    close(drv);
}

int main(int argc, char **argv)
{
    without_hardware();
    if (argc > 1 && strcmp(argv[1], "hw") == 0) on_the_lt48(argc > 2 && strcmp(argv[2], "supply") == 0);
    if (failures) printf("FAILED: %d\n", failures);
    else printf("ALL PASS\n");
    return failures != 0;
}
