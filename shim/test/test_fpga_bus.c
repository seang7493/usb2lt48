/*
 * test_fpga_bus.c - the XC3030A reached from the LT48's own MCU (external
 * address F000h) instead of through the parallel port, with the default
 * logic-map: does it act the same? (docs/notes/broader-platform-support.md,
 * "The device engine: one FPGA image, algorithms as soft opcodes")
 *
 * The LT48 side is firmware/lt48_test/lt48_fpga_bus.a51 (build\
 * lt48_fpga_bus.hex), loaded into the soft opcode buffers 4300h..44FFh:
 *   LABTOOL_OP_73  writes each byte of a list to F000h + offset (00h..3Fh,
 *                  the FPGA's A5..A0) and reads that address after it
 *   LABTOOL_OP_74  writes three bytes to F000h in turn, Rounds times (for
 *                  a scope)
 *
 * Usage:
 *   test_fpga_bus compare [--no-reset]
 *       one list of bytes for socket pins 0 and 1 (pin number field), sent
 *       once through the port (FPGA bytes, nCommand high, TT 2D one byte at
 *       a time) and once through LABTOOL_OP_73; the replies compared
 *   test_fpga_bus seq [--addr NN] HEX...
 *       the given bytes through LABTOOL_OP_73 only (at F000h + NN, hex,
 *       00..3F), replies printed
 *   test_fpga_bus illegal
 *       bytes for pin numbers 48..63 (C0h..FFh): do they change any of the
 *       48 real pins? (all pins pulled up in turn)
 *   test_fpga_bus pullup DAC EN BYTE
 *       pull-up level (OP_0F), pull-up enable (OP_11, 0 or F), then one
 *       FPGA byte; left as set, for a scope (--no-reset keeps it later)
 *   test_fpga_bus addrscan
 *       the same pin bytes at each of F000h..F03Fh, replies compared with
 *       F000h's; then writes at each address read back at F000h
 *   test_fpga_bus toggle A B C ROUNDS [REPEAT]
 *       LABTOOL_OP_74 (hex bytes, decimal rounds, at most 3000), REPEAT
 *       calls in a row; the LEDs orange while it runs, green after
 * Each run resets the LT48 when it opens it (default logic-map, soft
 * opcodes RET), loads the handlers and reads them back, unless --no-reset
 * (then the handlers are loaded again anyway).
 *
 * SAFETY: bytes for pin numbers 0..2, or D0h (the vendor's padding: pin
 * number 52, which acts as 36 and pulls socket pin 37 low); `illegal` sets all 48 pins high and low in turn and
 * writes pin numbers 48..63. With the default logic-map a byte can only pull
 * a socket pin low, put it at the Vp level or make it an input. The ZIF
 * socket must be EMPTY. seq and toggle send what they are given.
 *
 * Needs: the extension loaded, the Driver Board, a powered LT48 with the ZIF
 * socket EMPTY, usb2lt48.dll next to this program, build\lt48_fpga_bus.hex.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
typedef DWORD (WINAPI *SetOptions_t)(DWORD);

#define PADDING         0xD0        /* parallel interface spec 5.1 */
#define U48_OPTION_NO_LT48_RESET 0x00000001u    /* shim/u48_driver_if.h */
#define HANDLER_HEX     "build\\lt48_fpga_bus.hex"
#define CODE_START      0x4300      /* LABTOOL_OP_73 */
#define CODE_END        0x4500      /* end of LABTOOL_OP_74's buffer */
#define OP_SEQUENCE     0x73
#define OP_TOGGLE       0x74
#define TOGGLE_PARAMS   0x50        /* internal RAM, lt48_fpga_bus.a51 */
#define LAST_HANDLER    0x55
#define SEQ_ADDRESS     0x56        /* offset 00h..3Fh from F000h */
#define SEQ_COUNT       0x57
#define SEQ_REPLIES     0x68
#define SEQ_MAX         16          /* bytes per LABTOOL_OP_73 */
#define LIST_MAX        64
#define TOGGLE_MAX      3000        /* 5.5 us a round: 16.5 ms < 20 ms */

static CreateFileA_t u48_CreateFileA;
static DeviceIoControl_t u48_DeviceIoControl;
static CloseHandle_t u48_CloseHandle;
static HANDLE drv;
static DWORD plugin;
static WD_KERNEL_PLUGIN kp;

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

static DWORD buffer_tt(DWORD tt, BYTE *buf, WORD size)
{
    LtTransfer_t t;
    memset(&t, 0, sizeof t);
    t.BufferPtr = buf;
    t.RequestSize = size;
    t.PaddingByte = PADDING;
    return kp_call(tt, &t);
}

static int open_lt48(int reset)
{
    HMODULE dll = LoadLibraryA("usb2lt48.dll");
    static LTPortSpec_t port = { 0x378, 20000 };
    DWORD n;
    if (!dll) { printf("usb2lt48.dll not found\n"); return 0; }
    u48_CreateFileA = (CreateFileA_t)GetProcAddress(dll, "U48_CreateFileA");
    u48_DeviceIoControl = (DeviceIoControl_t)GetProcAddress(dll, "U48_DeviceIoControl");
    u48_CloseHandle = (CloseHandle_t)GetProcAddress(dll, "U48_CloseHandle");
    if (!u48_CreateFileA || !u48_DeviceIoControl || !u48_CloseHandle) { printf("exports missing\n"); return 0; }
    if (!reset) {
        SetOptions_t set_options = (SetOptions_t)GetProcAddress(dll, "U48_SetOptions");
        if (!set_options) { printf("usb2lt48.dll is too old (it needs U48_SetOptions)\n"); return 0; }
        set_options(U48_OPTION_NO_LT48_RESET);
    }
    drv = u48_CreateFileA("\\\\.\\WINDRVR", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    memset(&kp, 0, sizeof kp);
    kp.pcDriverName = "LTKP1";
    kp.pOpenData = &port;
    u48_DeviceIoControl(drv, IOCTL_1A_KP_OPEN, &kp, sizeof kp, NULL, 0, &n, NULL);
    plugin = kp.hKernelPlugIn;
    if (!plugin) { printf("KP_OPEN failed\n"); return 0; }
    return 1;
}

static void close_lt48(void)
{
    DWORD n;
    u48_DeviceIoControl(drv, IOCTL_1B_KP_CLOSE, &kp, sizeof kp, NULL, 0, &n, NULL);
    u48_CloseHandle(drv);
}

/* The version string (51 AA 55): the LT48 answers and is in step. */
static int lt48_answers(void)
{
    BYTE buf[40], len = 0;
    memset(buf, 0, sizeof buf);
    if (fixed(0x1D, 0x00, 0, 0, 0, NULL) != 1) return 0;
    if (fixed(0x24, 0x51, 0xAA, 0x55, PADDING, &len) != 1 || len < 10 || len > 33) return 0;
    if (buffer_tt(0x2E, buf, len) != 1) return 0;
    return memcmp(buf, "LabTool-48", 10) == 0;
}

/* LABTOOL_OP_39 XMem Write Array: 39 AA 55 Xl Xm Nl Nm Di... (N = count - 1) */
static int xmem_write(WORD addr, const BYTE *data, WORD n)
{
    BYTE *copy = (BYTE *)malloc(n);
    WORD last = (WORD)(n - 1);
    int ok;
    memcpy(copy, data, n);
    ok = n >= 1
        && fixed(0x20, 0x39, 0xAA, 0x55, (BYTE)addr, NULL) == 1
        && fixed(0x3A, 0, (BYTE)(addr >> 8), (BYTE)last, (BYTE)(last >> 8), NULL) == 1
        && buffer_tt(0x2C, copy, n) == 1;
    free(copy);
    return ok;
}

/* LABTOOL_OP_3A XMem Read Array: 3A AA 55 Xl Xm Nl Nm Do... */
static int xmem_read(WORD addr, BYTE *data, WORD n)
{
    WORD last = (WORD)(n - 1);
    return n >= 1
        && fixed(0x20, 0x3A, 0xAA, 0x55, (BYTE)addr, NULL) == 1
        && fixed(0x3A, 0, (BYTE)(addr >> 8), (BYTE)last, (BYTE)(last >> 8), NULL) == 1
        && buffer_tt(0x2E, data, n) == 1;
}

/* LABTOOL_OP_53 Write Internal RAM: 53 AA 55 Xi Nn Di... (Nn = count - 1) */
static int iram_write(BYTE addr, const BYTE *data, BYTE n)
{
    BYTE copy[256];
    memcpy(copy, data, n);
    return fixed(0x20, 0x53, 0xAA, 0x55, addr, NULL) == 1
        && fixed(0x25, 0, (BYTE)(n - 1), 0, 0, NULL) == 1
        && buffer_tt(0x2C, copy, n) == 1;
}

/* LABTOOL_OP_52 Read Internal RAM: 52 AA 55 Xi Nn Do... */
static int iram_read(BYTE addr, BYTE *data, BYTE n)
{
    return fixed(0x20, 0x52, 0xAA, 0x55, addr, NULL) == 1
        && fixed(0x25, 0, (BYTE)(n - 1), 0, 0, NULL) == 1
        && buffer_tt(0x2E, data, n) == 1;
}

/* RET (22h) at both entries: never leave half-written code behind a soft
   opcode (LABTOOL_OP_42, one byte each) */
static void disarm_handlers(void)
{
    fixed(0x20, 0x42, CODE_START & 0xFF, CODE_START >> 8, 0x22, NULL);
    fixed(0x20, 0x42, (CODE_START + 0x100) & 0xFF, (CODE_START + 0x100) >> 8, 0x22, NULL);
}

static int load_handlers(void)
{
    static BYTE image[CODE_END - CODE_START], back[CODE_END - CODE_START];
    FILE *f = fopen(HANDLER_HEX, "r");
    char line[600];
    int end = 0, i;
    memset(image, 0x22, sizeof image);
    if (!f) { printf("%s not found: run tools\\build_firmware.cmd\n", HANDLER_HEX); return 0; }
    while (fgets(line, sizeof line, f)) {
        unsigned count, addr, type, k, b;
        if (line[0] != ':' || sscanf(line + 1, "%2x%4x%2x", &count, &addr, &type) != 3) continue;
        if (type != 0) continue;
        for (k = 0; k < count; k++) {
            unsigned a = addr + k;
            if (sscanf(line + 9 + 2 * k, "%2x", &b) != 1 || a < CODE_START || a >= CODE_END) {
                printf("%s: byte at %04X outside 4300h..44FFh\n", HANDLER_HEX, a);
                fclose(f);
                return 0;
            }
            image[a - CODE_START] = (BYTE)b;
            if ((int)(a - CODE_START + 1) > end) end = (int)(a - CODE_START + 1);
        }
    }
    fclose(f);
    if (!end) { printf("%s is empty\n", HANDLER_HEX); return 0; }
    if (!xmem_write(CODE_START, image, (WORD)end)) { disarm_handlers(); printf("writing the handlers failed\n"); return 0; }
    memset(back, 0, sizeof back);
    if (!xmem_read(CODE_START, back, (WORD)end)) { disarm_handlers(); printf("reading the handlers back failed\n"); return 0; }
    for (i = 0; i < end; i++)
        if (back[i] != image[i]) {
            disarm_handlers();
            printf("handler code differs at %04X: %02X, wrote %02X\n", CODE_START + i, back[i], image[i]);
            return 0;
        }
    printf("handlers loaded at %04X..%04X and read back\n", CODE_START, CODE_START + end - 1);
    return 1;
}

/* One FPGA byte through the port (nCommand high), TT 2D, one vector of one
   byte; the reply as the FX2 read it (CheckBitsActual). -1: failed. */
static int port_exchange(BYTE b)
{
    LtTransfer_t t;
    memset(&t, 0, sizeof t);
    t.BufferPtr = &b;
    t.RequestSize = 1;
    t.TestVecSize = 1;
    t.CheckBitsIgnore = 0xFF;
    if (kp_call(0x2D, &t) != 1 || t.CheckFailed) return -1;
    return t.CheckBitsActual;
}

/* The bytes through LABTOOL_OP_73; replies[] gets one per byte. */
static BYTE seq_offset;            /* F000h + this, for LABTOOL_OP_73 */

static int bus_sequence(const BYTE *bytes, int n, BYTE *replies)
{
    BYTE count = (BYTE)n, last = 0, offset = (BYTE)(seq_offset & 0x3F);
    if (n < 1 || n > SEQ_MAX) return 0;
    if (!iram_write(SEQ_ADDRESS, &offset, 1)) return 0;
    if (!iram_write(SEQ_COUNT, &count, 1) || !iram_write(SEQ_COUNT + 1, bytes, (BYTE)n)) return 0;
    if (!iram_write(LAST_HANDLER, &last, 1)) return 0;
    if (fixed(0x1D, OP_SEQUENCE, 0, 0, 0, NULL) != 1) return 0;
    if (!lt48_answers()) { printf("the LT48 does not answer after LABTOOL_OP_73\n"); return 0; }
    if (!iram_read(LAST_HANDLER, &last, 1) || last != OP_SEQUENCE) {
        printf("LABTOOL_OP_73 did not run (55h = %02X)\n", last);
        return 0;
    }
    return iram_read(SEQ_REPLIES, replies, (BYTE)n);
}

/* Any number of bytes (up to LIST_MAX), SEQ_MAX per LABTOOL_OP_73; the
   FPGA keeps its state between the calls. */
static int bus_list(const BYTE *bytes, int n, BYTE *replies)
{
    int done = 0;
    while (done < n) {
        int k = n - done > SEQ_MAX ? SEQ_MAX : n - done;
        if (!bus_sequence(bytes + done, k, replies + done)) return 0;
        done += k;
    }
    return 1;
}

/* Socket pins 0 and 1 (pin number field) low first, the same in both runs;
   D0h strobes carry out a pending low (usb2lpt-findings.md, "The FPGA path
   and socket pin 0"). */
static const BYTE prefix[] = { 0x00, 0xD0, 0x04, 0xD0 };
static const BYTE body[] = {
    0x01, 0xD0,             /* pin 0 released (high) */
    0x00, 0xD0,             /* pin 0 low (at the 00 itself: scope) */
    0x01, 0x02, 0xD0,       /* high, then state 2: reads the pin */
    0x01, 0x03, 0xD0,       /* high, then state 3 */
    0x02, 0x03, 0xD0,       /* states 2 and 3 on a low pin */
    0x05, 0x06, 0xD0,       /* pin 1 high, then state 2 */
    0x01, 0x05, 0x02, 0x06, /* both high, both read */
    0xD0, 0x03, 0x07, 0xD0,
    0x00, 0xD0, 0x04, 0xD0  /* both low at the end */
};

static int cmd_compare(void)
{
    BYTE all[LIST_MAX], mcu[LIST_MAX];
    int port[LIST_MAX], n = 0, i, bit0_diff = 0, other_diff = 0;
    memcpy(all, prefix, sizeof prefix); n += sizeof prefix;
    memcpy(all + n, body, sizeof body); n += sizeof body;
    /* pull-up DAC level F, as in the earlier measurements */
    if (fixed(0x1E, 0x0F, 0x0F, 0, 0, NULL) != 1) { printf("LABTOOL_OP_0F failed\n"); return 1; }
    for (i = 0; i < n; i++)
        if ((port[i] = port_exchange(all[i])) < 0) { printf("FPGA byte %02X through the port failed\n", all[i]); return 1; }
    if (!lt48_answers()) { printf("the LT48 does not answer after the port bytes\n"); return 1; }
    if (!bus_list(all, n, mcu)) { printf("RESULT FAIL the LT48-side sequence did not run\n"); return 1; }
    printf(" #  byte  port  F000h\n");
    for (i = 0; i < n; i++) {
        int d = (port[i] ^ mcu[i]) & 0xFF;
        if (d & 1) bit0_diff++;
        if (d & 0xFE) other_diff++;
        printf("%2d   %02X    %02X    %02X%s%s\n", i, all[i], port[i], mcu[i],
               d & 1 ? "   bit 0 differs" : "", d & 0xFE ? "   bits 7..1 differ" : "");
    }
    printf("RESULT %s bytes %d, bit 0 differs %d, bits 7..1 differ %d\n",
           bit0_diff ? "FAIL" : "PASS", n, bit0_diff, other_diff);
    return bit0_diff ? 1 : 0;
}

static int cmd_seq(int argc, char **argv)
{
    BYTE bytes[LIST_MAX], replies[LIST_MAX];
    int n = 0, i;
    for (i = 0; i < argc && n < LIST_MAX; i++)
        if (!strcmp(argv[i], "--addr") && i + 1 < argc) {
            unsigned long a = strtoul(argv[++i], NULL, 16);
            if (a > 0x3F) { printf("seq: --addr 00..3F\n"); return 1; }
            seq_offset = (BYTE)a;
        } else bytes[n++] = (BYTE)strtoul(argv[i], NULL, 16);
    if (!n) { printf("seq: no bytes\n"); return 1; }
    if (!bus_list(bytes, n, replies)) { printf("RESULT FAIL\n"); return 1; }
    for (i = 0; i < n; i++) printf("SENT %02X REPLY %02X\n", bytes[i], replies[i]);
    printf("RESULT PASS\n");
    return 0;
}

/* addrscan: the same bytes at each offset, replies compared with offset 0.
   Pins 0 and 1 (pin number field): each 02/06 reads its pin right after
   the byte before it (states 2 and 3 fall slowly), so the replies show
   whether the writes at that address reached the pins. */
static const BYTE scan_bytes[] = {
    0x00, 0x02, 0x01, 0x02, 0x00, 0x02, 0x04, 0x06, 0x05, 0x06,
    0x04, 0x06, 0x01, 0x05, 0x03, 0x07, 0x00, 0x04, 0xD0
};

static int cmd_addrscan(void)
{
    BYTE ref[sizeof scan_bytes], got[sizeof scan_bytes];
    BYTE hi = 0x01, lo = 0x00, rd = 0x02, r1, r2;
    int n = (int)sizeof scan_bytes, a, i, differ = 0, cross_bad = 0;
    if (fixed(0x1E, 0x0F, 0x0F, 0, 0, NULL) != 1) { printf("LABTOOL_OP_0F failed\n"); return 1; }
    seq_offset = 0;
    if (!bus_list(scan_bytes, n, ref)) { printf("RESULT FAIL at F000h\n"); return 1; }
    printf("F000h:");
    for (i = 0; i < n; i++) printf(" %02X>%02X", scan_bytes[i], ref[i]);
    printf("\n");
    for (a = 0; a < 0x40; a++) {
        int d = 0;
        seq_offset = (BYTE)a;
        if (!bus_list(scan_bytes, n, got)) { printf("RESULT FAIL at F0%02Xh\n", a); return 1; }
        for (i = 0; i < n; i++) if (got[i] != ref[i]) d++;
        if (d) {
            differ++;
            printf("F0%02Xh differs:", a);
            for (i = 0; i < n; i++) printf(" %02X>%02X", scan_bytes[i], got[i]);
            printf("\n");
        }
    }
    printf("same replies as F000h at %d of 64 addresses\n", 64 - differ);
    /* written at F000h + a, read at F000h: 01 then 02 reads high, 00 then
       02 reads low, if the write reached pin 0 */
    for (a = 0; a < 0x40; a++) {
        seq_offset = (BYTE)a;
        if (!bus_sequence(&hi, 1, &r1)) return 1;
        seq_offset = 0;
        if (!bus_sequence(&rd, 1, &r1)) return 1;
        seq_offset = (BYTE)a;
        if (!bus_sequence(&lo, 1, &r2)) return 1;
        seq_offset = 0;
        if (!bus_sequence(&rd, 1, &r2)) return 1;
        if ((r1 & 1) != 1 || (r2 & 1) != 0) {
            cross_bad++;
            printf("written at F0%02Xh, read at F000h: after 01 %02X, after 00 %02X\n", a, r1, r2);
        }
    }
    printf("writes reached the pin from %d of 64 addresses\n", 64 - cross_bad);
    printf("RESULT %s\n", differ || cross_bad ? "DIFFERENT" : "PASS");
    return differ || cross_bad ? 1 : 0;
}

/* illegal: are pin numbers fully decoded? Bytes for pin numbers 48..63
   (C0h..FFh, all four states) must not change any of the 48 real pins.
   All 48 pins set high (state 1) or low (state 0), one illegal byte, then
   every pin read (state 2: right after state 1 a pin still reads high,
   states 2 and 3 fall within microseconds). Seen: a high pin going low or
   becoming an input, a low pin going high. Not seen: a low pin becoming an
   input (it stays low). Two legal bytes as controls, and all 64 illegal
   bytes in a row. Socket pins are pulled up in turn: ZIF socket EMPTY. */
static int set_all(BYTE state)
{
    BYTE b[48], r[48];
    int p;
    for (p = 0; p < 48; p++) b[p] = (BYTE)((p << 2) | state);
    return bus_list(b, 48, r);
}

/* Reads every pin; returns the number of pins whose bit 0 is not as
   expected (expect[p]), printing them; -1 if the LT48 failed. */
static int check_all(const BYTE *expect, const char *what)
{
    BYTE b[48], r[48];
    int p, bad = 0;
    for (p = 0; p < 48; p++) b[p] = (BYTE)((p << 2) | 2);
    if (!bus_list(b, 48, r)) return -1;
    for (p = 0; p < 48; p++)
        if ((r[p] & 1) != expect[p]) {
            if (!bad) printf("%s:", what);
            printf(" pin %d reads %d", p + 1, r[p] & 1);
            bad++;
        }
    if (bad) printf("\n");
    return bad;
}

static int try_bytes(BYTE level, const BYTE *bytes, int n, const BYTE *expect, const char *what)
{
    BYTE r[LIST_MAX];
    if (!set_all(level) || !bus_list(bytes, n, r)) return -1;
    return check_all(expect, what);
}

static int cmd_illegal(void)
{
    BYTE high[48], low[48], expect[48], all[64], b;
    char what[64];
    int p, k, r, changed = 0, tried = 0, control_ok = 1;
    for (p = 0; p < 48; p++) { high[p] = 1; low[p] = 0; }
    if (fixed(0x1E, 0x0F, 0x0F, 0, 0, NULL) != 1) { printf("LABTOOL_OP_0F failed\n"); return 1; }

    /* controls: a legal byte must be seen, on its pin only */
    memcpy(expect, high, 48); expect[0] = 0;
    b = 0x00;
    r = try_bytes(1, &b, 1, expect, "control 00 among high");
    if (r != 0) control_ok = 0;
    memcpy(expect, low, 48); expect[0] = 1;
    b = 0x01;
    r = try_bytes(0, &b, 1, expect, "control 01 among low");
    if (r != 0) control_ok = 0;
    memcpy(expect, high, 48); expect[47] = 0;
    b = 0xBC;                                   /* pin 48, state 0 */
    r = try_bytes(1, &b, 1, expect, "control BC among high");
    if (r != 0) control_ok = 0;
    printf("controls %s\n", control_ok ? "seen as expected" : "NOT as expected");
    if (!control_ok) { set_all(0); printf("RESULT FAIL the method does not work\n"); return 1; }

    for (k = 0; k < 64; k++) {
        b = (BYTE)(0xC0 + k);
        all[k] = b;
        sprintf(what, "%02X among high", b);
        if ((r = try_bytes(1, &b, 1, high, what)) < 0) { printf("RESULT FAIL LT48\n"); return 1; }
        changed += r > 0; tried++;
        sprintf(what, "%02X among low", b);
        if ((r = try_bytes(0, &b, 1, low, what)) < 0) { printf("RESULT FAIL LT48\n"); return 1; }
        changed += r > 0; tried++;
    }
    if ((r = try_bytes(1, all, 64, high, "all 64 among high")) < 0) { printf("RESULT FAIL LT48\n"); return 1; }
    changed += r > 0; tried++;
    if ((r = try_bytes(0, all, 64, low, "all 64 among low")) < 0) { printf("RESULT FAIL LT48\n"); return 1; }
    changed += r > 0; tried++;
    set_all(0);
    printf("illegal bytes C0..FF: %d of %d tries changed a real pin\n", changed, tried);
    printf("RESULT %s\n", changed ? "DIFFERENT" : "PASS");
    return changed ? 1 : 0;
}

/* pullup DAC EN BYTE: LABTOOL_OP_0F DAC (pull-up level, hex 0..F), then
   LABTOOL_OP_11 EN (pull-up enable, 0 or F), then one FPGA byte (hex)
   through LABTOOL_OP_73; the pins stay as set when the program ends (use
   --no-reset on later runs to keep them). For a scope on a socket pin. */
static int cmd_pullup(int argc, char **argv)
{
    BYTE dac, en, b, r;
    if (argc < 3) { printf("pullup DAC EN BYTE\n"); return 1; }
    dac = (BYTE)strtoul(argv[0], NULL, 16);
    en = (BYTE)strtoul(argv[1], NULL, 16);
    b = (BYTE)strtoul(argv[2], NULL, 16);
    if (dac > 0x0F || (en != 0 && en != 0x0F)) { printf("pullup: DAC 0..F, EN 0 or F\n"); return 1; }
    if (fixed(0x1E, 0x0F, dac, 0, 0, NULL) != 1) { printf("RESULT FAIL LABTOOL_OP_0F\n"); return 1; }
    if (fixed(0x1E, 0x11, en, 0, 0, NULL) != 1) { printf("RESULT FAIL LABTOOL_OP_11\n"); return 1; }
    if (!bus_sequence(&b, 1, &r)) { printf("RESULT FAIL LABTOOL_OP_73\n"); return 1; }
    printf("PULLUP DAC %X EN %X SENT %02X REPLY %02X\n", dac, en, b, r);
    printf("RESULT PASS\n");
    return 0;
}

#define LED_ORANGE      0x01        /* LABTOOL_OP_40 */
#define LED_GREEN       0x04

/* toggle A B C ROUNDS [REPEAT]: LABTOOL_OP_74 REPEAT times in a row, for a
   scope; the LEDs orange while it runs (hold the probe), green after. */
static int cmd_toggle(int argc, char **argv)
{
    BYTE params[5], last = 0;
    unsigned long rounds = strtoul(argv[3], NULL, 10);
    unsigned long repeat = argc >= 5 ? strtoul(argv[4], NULL, 10) : 1, k;
    LARGE_INTEGER f, t0, t1;
    if (rounds < 1 || rounds > TOGGLE_MAX) { printf("toggle: rounds 1..%d\n", TOGGLE_MAX); return 1; }
    if (repeat < 1 || repeat > 10000) { printf("toggle: repeat 1..10000\n"); return 1; }
    params[0] = (BYTE)strtoul(argv[0], NULL, 16);
    params[1] = (BYTE)strtoul(argv[1], NULL, 16);
    params[2] = (BYTE)strtoul(argv[2], NULL, 16);
    params[3] = (BYTE)rounds;
    params[4] = (BYTE)(rounds >> 8);
    if (fixed(0x1E, 0x0F, 0x0F, 0, 0, NULL) != 1) { printf("LABTOOL_OP_0F failed\n"); return 1; }
    if (!iram_write(TOGGLE_PARAMS, params, 5)) { printf("RESULT FAIL parameters\n"); return 1; }
    fixed(0x1E, 0x40, LED_ORANGE, 0, 0, NULL);
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (k = 0; k < repeat; k++)
        if (!iram_write(LAST_HANDLER, &last, 1) || fixed(0x1D, OP_TOGGLE, 0, 0, 0, NULL) != 1
            || !iram_read(LAST_HANDLER, &last, 1) || last != OP_TOGGLE) {
            fixed(0x1E, 0x40, LED_GREEN, 0, 0, NULL);
            printf("RESULT FAIL LABTOOL_OP_74, call %lu (55h = %02X)\n", k + 1, last);
            return 1;
        } else last = 0;
    QueryPerformanceCounter(&t1);
    fixed(0x1E, 0x40, LED_GREEN, 0, 0, NULL);
    if (!lt48_answers()) { printf("RESULT FAIL the LT48 does not answer after LABTOOL_OP_74\n"); return 1; }
    printf("RESULT PASS %lu x %lu rounds of %02X %02X %02X, %.2f ms per call\n",
           repeat, rounds, params[0], params[1], params[2],
           (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart / (double)repeat);
    return 0;
}

int main(int argc, char **argv)
{
    int reset = 1, r = 1, i, first = 2;
    if (argc < 2) {
        printf("usage: test_fpga_bus compare [--no-reset] | seq [--addr NN] HEX... | addrscan | illegal | pullup DAC EN BYTE | toggle A B C ROUNDS [REPEAT]\n");
        return 2;
    }
    for (i = 2; i < argc; i++)
        if (!strcmp(argv[i], "--no-reset")) { reset = 0; if (i == first) first++; }
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!open_lt48(reset)) return 1;
    if (!lt48_answers()) { printf("RESULT FAIL the LT48 does not answer\n"); close_lt48(); return 1; }
    if (!load_handlers()) { printf("RESULT FAIL loading the handlers\n"); close_lt48(); return 1; }
    if (!strcmp(argv[1], "compare")) r = cmd_compare();
    else if (!strcmp(argv[1], "seq")) r = cmd_seq(argc - first, argv + first);
    else if (!strcmp(argv[1], "addrscan")) r = cmd_addrscan();
    else if (!strcmp(argv[1], "illegal")) r = cmd_illegal();
    else if (!strcmp(argv[1], "pullup")) r = cmd_pullup(argc - first, argv + first);
    else if (!strcmp(argv[1], "toggle") && argc - first >= 4) r = cmd_toggle(argc - first, argv + first);
    else printf("unknown command or missing arguments\n");
    disarm_handlers();
    fixed(0x1D, 0x00, 0, 0, 0, NULL);
    close_lt48();
    return r;
}
