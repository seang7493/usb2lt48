/*
 * lt48_debug.c - LT48 hardware debugging tool
 *
 * Sets the LT48's DACs, supply routing (relays and virtual relays), shift
 * registers and memory directly, for troubleshooting the hardware and for
 * calibrating the programming voltage supplies. Talks to the LT48 through
 * the shim DLL (usb2lt48.dll, normal-DLL mode), using only the commands of
 * the LabTool-48 parallel interface spec, section 8.
 *
 * Usage:
 *   lt48_debug [--reset] "COMMAND ARGS" ["COMMAND ARGS" ...]
 *       runs the commands in order, then exits (stops at the first error)
 *   lt48_debug [--reset]
 *       an interactive prompt; "help" lists the commands, "quit" ends it
 *
 * Nothing is undone on exit: what one run sets stays for the next one. The
 * LT48 is not reset when the tool connects (U48_SetOptions with
 * U48_OPTION_NO_LT48_RESET), unless --reset is given.
 *
 * Break before make: before a supply is connected to a pin, every other
 * supply that can reach that pin is disconnected from it, and the tool
 * waits BREAK_BEFORE_MAKE_MS (owner's rule; parallel spec, section 8:
 * only ever one VCC, VHH or GND on a pin). "shift", "poke" and "raw" write
 * the hardware directly and bypass this.
 *
 * Keep the ZIF socket empty unless you know what the settings do to the
 * device in it.
 *
 * WARNING (printed on every start): this tool is experimental and for
 * professional use only. Improper use could cause hardware damage to the
 * LT48.
 *
 * Build (from the repository root; usb2lt48.dll must be next to the exe):
 *   tools\msvc.cmd x86 cl /nologo /W4 /O2 /D_CRT_SECURE_NO_WARNINGS
 *       /Fo:build\ /Fe:build\lt48_debug.exe tools\lt48_debug\lt48_debug.c
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- The old driver's interface (driver interface spec, sections 3, 4) ---- */
#define WINDRVR_IOCTL(n) ((DWORD)CTL_CODE(0x8000 + 5432, 0x0901 + (n), METHOD_NEITHER, FILE_ANY_ACCESS))
#define IOCTL_1A_KP_OPEN    WINDRVR_IOCTL(0x1A)
#define IOCTL_1B_KP_CLOSE   WINDRVR_IOCTL(0x1B)
#define IOCTL_1C_KP_CALL    WINDRVR_IOCTL(0x1C)
#define IOCTL_02_INOUT_PORT WINDRVR_IOCTL(0x02)
#define WP_BYTE             0x0D

typedef struct { DWORD cmdTrans, dwPort, dwBytes, fAutoinc, dwOptions, Data; } WD_TRANSFER;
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

/* Transfer types used (driver interface spec, 4.2 and 4.3) */
#define TT_OPCODE           0x1D    /* opcode, nothing returned */
#define TT_PARAM_RETURN     0x26    /* no opcode, 1 parameter, byte returned */
#define TT_SEND_BYTES       0x2C    /* send RequestSize bytes (default mode) */
#define TT_RECEIVE_BYTES    0x2E    /* receive RequestSize bytes (default mode) */
#define TT_SUCCESS          1

#define PORT_BASE           0x378   /* any base: the shim only needs it to */
#define PORT_CONTROL        (PORT_BASE + 2)     /* recognise the nReset bit */
#define CONTROL_NRESET      0x02    /* bit 1 = 1 drives nReset low */
#define CONTROL_IDLE        0x0C
#define APP_TIMEOUT         20000   /* the application's default */

/* Options of usb2lt48.dll (shim/u48_driver_if.h) */
#define U48_OPTION_NO_LT48_RESET 0x00000001u

/* ---- LT48 commands (parallel interface spec, section 8) ------------------- */
#define OP_PULLUP_DAC       0x0F
#define OP_VHH_DAC          0x10
#define OP_PULLUP_ENABLE    0x11
#define OP_ROUTE_VCCP       0x1C
#define OP_ROUTE_GND_RELAY  0x1D
#define OP_ROUTE_VGND       0x1E
#define OP_ROUTE_VHH1A      0x20
#define OP_ROUTE_VHH1B      0x21
#define OP_ROUTE_VHH2       0x22
#define OP_XMEM_WRITE_ARRAY 0x39
#define OP_XMEM_READ_ARRAY  0x3A
#define OP_EEPROM_READ      0x3E
#define OP_LEDS             0x40
#define OP_XMEM_WRITE       0x42
#define OP_XMEM_READ        0x43
#define OP_SHIFT_VHH1A      0x44
#define OP_SHIFT_VHH1B      0x45
#define OP_SENSE_PINS       0x47
#define OP_PANIC            0x49
#define OP_VERSION          0x51
#define OP_IRAM_READ        0x52
#define OP_IRAM_WRITE       0x53
#define OP_CURRENT_LIMIT    0x56

#define CONFIRM_1           0xAA
#define CONFIRM_2           0x55
#define PADDING             0xD0    /* as the vendor's application (spec 5.1) */

#define LED_ORANGE          0x01
#define LED_RED             0x02
#define LED_GREEN           0x04

#define PINS                48
#define ROUTE_ON            1       /* Pin_State of P1: 1 = connect (measured) */
#define ROUTE_OFF           0
#define BREAK_BEFORE_MAKE_MS 50     /* after disconnecting, before connecting */
#define SENSE_BYTES         12
#define EEPROM_TOP          0x40
#define EEPROM_BOTTOM       0x80
#define EEPROM_WORDS        0x40    /* Ea 0..3F */
#define MAX_READ            256

/* LABTOOL_OP_1D counts a disconnect in the bottom board's EEPROM at whatever
   word address is in the LT48's internal RAM 0Ch (docs/notes/
   lt48-firmware-errata.md, erratum 1) */
#define IRAM_COUNTER_ADDRESS 0x0C
#define UNUSED_COUNTER      0x38    /* words 38h, 39h: no relay's counter */

/* ---- The DLL ---------------------------------------------------------------- */
typedef HANDLE (WINAPI *CreateFileA_t)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef BOOL (WINAPI *DeviceIoControl_t)(HANDLE, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
typedef BOOL (WINAPI *CloseHandle_t)(HANDLE);
typedef DWORD (WINAPI *SetOptions_t)(DWORD);

static CreateFileA_t u48_CreateFileA;
static DeviceIoControl_t u48_DeviceIoControl;
static CloseHandle_t u48_CloseHandle;
static SetOptions_t u48_SetOptions;
static HANDLE drv = INVALID_HANDLE_VALUE;
static WD_KERNEL_PLUGIN kp;
static LTPortSpec_t port = { PORT_BASE, APP_TIMEOUT };

/* -----------------------------------------------------------------------------
 * kp_call - one kernel plug-in call (a transfer type) through the DLL
 * In:  tt, the transfer type; t, its LtTransfer_t
 * Out: the transfer's dwResult (1 = success; other values: a timeout code)
 * -------------------------------------------------------------------------- */
static DWORD kp_call(DWORD tt, LtTransfer_t *t)
{
    WD_KERNEL_PLUGIN_CALL call;
    DWORD n;
    memset(&call, 0, sizeof call);
    call.hKernelPlugIn = kp.hKernelPlugIn;
    call.dwMessage = tt;
    call.pData = t;
    u48_DeviceIoControl(drv, IOCTL_1C_KP_CALL, &call, sizeof call, NULL, 0, &n, NULL);
    return call.dwResult;
}

/* -----------------------------------------------------------------------------
 * command - sends one LT48 command and reads what it returns
 * In:  op, the opcode (sent in command mode); in[n_in], the bytes after it
 *      (default mode); n_out, the number of bytes the command returns
 * Out: out[n_out]; 1 on success, else 0 with a message printed
 * The first returned byte comes back on the strobe after the last byte
 * sent, so it is read by strobing the padding byte D0h (TT 26); the
 * others follow with D0h still on the data lines (TT 2E).
 * -------------------------------------------------------------------------- */
static int command(BYTE op, const BYTE *in, int n_in, BYTE *out, int n_out)
{
    LtTransfer_t t;
    DWORD r;

    memset(&t, 0, sizeof t);
    t.OpcodeByte = op;
    if ((r = kp_call(TT_OPCODE, &t)) != TT_SUCCESS) goto failed;
    if (n_in > 0) {
        memset(&t, 0, sizeof t);
        t.BufferPtr = (BYTE *)in;
        t.RequestSize = (WORD)n_in;
        if ((r = kp_call(TT_SEND_BYTES, &t)) != TT_SUCCESS) goto failed;
    }
    if (n_out > 0) {
        memset(&t, 0, sizeof t);
        t.ParamByte_1 = PADDING;
        if ((r = kp_call(TT_PARAM_RETURN, &t)) != TT_SUCCESS) goto failed;
        out[0] = (BYTE)t.ReturnData_ResumeData;
    }
    if (n_out > 1) {
        memset(&t, 0, sizeof t);
        t.BufferPtr = out + 1;
        t.RequestSize = (WORD)(n_out - 1);
        if ((r = kp_call(TT_RECEIVE_BYTES, &t)) != TT_SUCCESS) goto failed;
    }
    return 1;
failed:
    printf("  command %02Xh failed: transfer result %lu (the LT48 did not clear Busy in time,\n"
           "  or the adapter is not ready). The LT48 may now be out of step: \"reset\" brings it back.\n",
           (unsigned)op, (unsigned long)r);
    return 0;
}

/* ---- Parsing ---------------------------------------------------------------- */

/* -----------------------------------------------------------------------------
 * parse_number - an integer, decimal or 0x hex
 * In:  text; min, max
 * Out: *value; 1 if text is a whole number in range, else 0
 * -------------------------------------------------------------------------- */
static int parse_number(const char *text, long min, long max, long *value)
{
    char *end;
    long v;
    if (!text || !*text) return 0;
    v = strtol(text, &end, 0);
    if (*end || v < min || v > max) return 0;
    *value = v;
    return 1;
}

/* -----------------------------------------------------------------------------
 * parse_dac_value - a DAC code: a raw number (0..max), or volts with a V
 *                   suffix ("5V", "12.35v"), rounded to the nearest step
 * In:  text; step, volts per code; max, the largest code
 * Out: *code; 1 if valid, else 0 (message printed)
 * -------------------------------------------------------------------------- */
static int parse_dac_value(const char *text, double step, long max, long *code)
{
    size_t len = text ? strlen(text) : 0;
    if (len > 1 && (text[len - 1] == 'V' || text[len - 1] == 'v')) {
        char buf[32], *end;
        double volts;
        if (len >= sizeof buf) return 0;
        memcpy(buf, text, len - 1);
        buf[len - 1] = 0;
        volts = strtod(buf, &end);
        if (*end || volts < 0) { printf("  not a voltage: %s\n", text); return 0; }
        *code = (long)floor(volts / step + 0.5);
        if (*code > max) {
            printf("  %s is above the DAC's range (%.2f V)\n", text, max * step);
            return 0;
        }
        return 1;
    }
    if (parse_number(text, 0, max, code)) return 1;
    printf("  not a DAC value: %s (a code 0..%ld, or volts like 5.00V)\n", text ? text : "(missing)", max);
    return 0;
}

static int parse_pin(const char *text, int *pin)
{
    long v;
    if (!parse_number(text, 1, PINS, &v)) {
        printf("  not a socket pin: %s (1..%d)\n", text ? text : "(missing)", PINS);
        return 0;
    }
    *pin = (int)v;
    return 1;
}

/* ---- Supplies and their routing --------------------------------------------- */
typedef struct {
    const char *name;
    BYTE opcode;
    const char *what;
    const int *pins;            /* the pins it reaches, 0-terminated; NULL = see parity */
    int parity;                 /* with pins NULL: 0 = every pin, 1 = odd, 2 = even */
} Supply;

static const int VCCP_RELAY_PINS[] = { 25, 34, 36, 38, 40, 44, 46, 0 };
static const int GND_RELAY_PINS[] = { 15, 24, 34, 0 };

static const Supply supplies[] = {
    { "vccp",  OP_ROUTE_VCCP,      "VCCP (relay VCC)", VCCP_RELAY_PINS, 0 },
    { "gnd",   OP_ROUTE_GND_RELAY, "GND relay",        GND_RELAY_PINS,  0 },
    { "vgnd",  OP_ROUTE_VGND,      "virtual GND",      NULL,            0 },
    { "vhh1a", OP_ROUTE_VHH1A,     "VHH1A",            NULL,            2 },
    { "vhh1b", OP_ROUTE_VHH1B,     "VHH1B",            NULL,            1 },
    { "vhh2",  OP_ROUTE_VHH2,      "VHH2",             NULL,            0 },
};
#define SUPPLIES ((int)(sizeof supplies / sizeof supplies[0]))

static const Supply *find_supply(const char *name)
{
    int i;
    for (i = 0; name && i < SUPPLIES; i++)
        if (_stricmp(name, supplies[i].name) == 0) return &supplies[i];
    return NULL;
}

static int reaches(const Supply *s, int pin)
{
    const int *p;
    if (s->pins) {
        for (p = s->pins; *p; p++)
            if (*p == pin) return 1;
        return 0;
    }
    return s->parity == 0 || (s->parity == 1) == (pin % 2 == 1);
}

static void print_reach(const Supply *s)
{
    const int *p;
    printf("  %s reaches pins", s->what);
    if (s->pins)
        for (p = s->pins; *p; p++) printf(" %d", *p);
    else
        printf(" %s", s->parity == 0 ? "1..48" : s->parity == 1 ? "1, 3, 5 .. 47" : "2, 4, 6 .. 48");
    printf("\n");
}

/* -----------------------------------------------------------------------------
 * route - connects a supply to a pin or disconnects it
 * In:  s; pin (checked: s reaches it); state, ROUTE_ON or ROUTE_OFF
 * Out: 1 on success
 * P1 is (Pin_Number - 1) << 1 + Pin_State (spec section 8). Before a GND relay
 * is disconnected, the address of the false count is set to an unused word;
 * each relay connect changes it again, so this is done every time.
 * -------------------------------------------------------------------------- */
static int route(const Supply *s, int pin, int state)
{
    static const BYTE divert[] = { CONFIRM_1, CONFIRM_2, IRAM_COUNTER_ADDRESS, 0 /* one byte */, UNUSED_COUNTER };
    BYTE p1 = (BYTE)(((pin - 1) << 1) | state);
    if (s->opcode == OP_ROUTE_GND_RELAY && state == ROUTE_OFF
        && !command(OP_IRAM_WRITE, divert, sizeof divert, NULL, 0)) return 0;
    return command(s->opcode, &p1, 1, NULL, 0);
}

/* -----------------------------------------------------------------------------
 * connect_supply - break before make: every other supply that reaches the
 *                  pin is disconnected from it, then a pause, then this one
 *                  is connected
 * In:  s, pin (checked: s reaches it)
 * Out: 1 on success
 * -------------------------------------------------------------------------- */
static int connect_supply(const Supply *s, int pin)
{
    int i;
    printf("  pin %d: disconnecting the other supplies first:", pin);
    for (i = 0; i < SUPPLIES; i++) {
        if (&supplies[i] == s || !reaches(&supplies[i], pin)) continue;
        printf(" %s", supplies[i].name);
        if (!route(&supplies[i], pin, ROUTE_OFF)) return 0;
    }
    printf("\n");
    Sleep(BREAK_BEFORE_MAKE_MS);
    if (!route(s, pin, ROUTE_ON)) return 0;
    printf("  pin %d: %s connected\n", pin, s->what);
    return 1;
}

/* ---- Output ----------------------------------------------------------------- */
static void print_bytes(unsigned address, const BYTE *b, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        if (i % 16 == 0) printf("%s  %04X:", i ? "\n" : "", address + i);
        printf(" %02X", b[i]);
    }
    printf("\n");
}

/* ---- The commands ----------------------------------------------------------- */
typedef struct {
    const char *name;
    int (*run)(int argc, char **argv);   /* argv[0] is the command name */
    const char *usage;
} Command;

static int cmd_help(int argc, char **argv);

static int cmd_version(int argc, char **argv)
{
    BYTE confirm[2] = { CONFIRM_1, CONFIRM_2 }, len = 0, text[MAX_READ + 1];
    LtTransfer_t t;
    (void)argc; (void)argv;
    /* OP_51 AA 55, then No (the length, with the terminating 0), then No bytes */
    if (!command(OP_VERSION, confirm, 2, &len, 1)) return 0;
    memset(text, 0, sizeof text);
    if (len > 0) {
        memset(&t, 0, sizeof t);
        t.BufferPtr = text;
        t.RequestSize = len;
        if (kp_call(TT_RECEIVE_BYTES, &t) != TT_SUCCESS) {
            printf("  reading the version string failed\n");
            return 0;
        }
    }
    printf("  \"%s\" (%u bytes)\n", (char *)text, (unsigned)len);
    return 1;
}

static int cmd_leds(int argc, char **argv)
{
    BYTE mask = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (!_stricmp(argv[i], "orange")) mask |= LED_ORANGE;
        else if (!_stricmp(argv[i], "red")) mask |= LED_RED;
        else if (!_stricmp(argv[i], "green")) mask |= LED_GREEN;
        else if (!_stricmp(argv[i], "off")) mask = 0;
        else { printf("  unknown LED: %s\n", argv[i]); return 0; }
    }
    if (!command(OP_LEDS, &mask, 1, NULL, 0)) return 0;
    printf("  LEDs %02Xh\n", mask);
    return 1;
}

/* Vn: 0..3 -> VCCP, VHH1A, VHH1B, VHH2 (spec section 8) */
static const struct { const char *name; BYTE vn; double step; } dacs[] = {
    { "vccp",  0, 0.05 },
    { "vhh1a", 1, 0.10 },
    { "vhh1b", 2, 0.10 },
    { "vhh2",  3, 0.10 },
};

static int cmd_dac(int argc, char **argv)
{
    int i;
    long code;
    BYTE p[2];
    if (argc != 3) return -1;
    for (i = 0; i < 4 && _stricmp(argv[1], dacs[i].name); i++)
        ;
    if (i == 4) { printf("  unknown DAC: %s (vccp, vhh1a, vhh1b, vhh2)\n", argv[1]); return 0; }
    if (!parse_dac_value(argv[2], dacs[i].step, 255, &code)) return 0;
    p[0] = dacs[i].vn;
    p[1] = (BYTE)code;
    if (!command(OP_VHH_DAC, p, 2, NULL, 0)) return 0;
    printf("  %s DAC = %ld (%.2f V nominal)\n", dacs[i].name, code, code * dacs[i].step);
    return 1;
}

static int cmd_pullup(int argc, char **argv)
{
    long code;
    BYTE v;
    if (argc != 2) return -1;
    if (!parse_dac_value(argv[1], 1.0 / 3.0, 15, &code)) return 0;
    v = (BYTE)code;
    if (!command(OP_PULLUP_DAC, &v, 1, NULL, 0)) return 0;
    printf("  pull-up DAC = %ld (%.2f V nominal)\n", code, code / 3.0);
    return 1;
}

static int cmd_pullen(int argc, char **argv)
{
    long code;
    BYTE v;
    if (argc != 2 || !parse_number(argv[1], 0, 15, &code) || (code != 0 && code != 15)) {
        printf("  pullen takes 0 or 15 (spec: only 0 or F)\n");
        return 0;
    }
    v = (BYTE)code;
    if (!command(OP_PULLUP_ENABLE, &v, 1, NULL, 0)) return 0;
    printf("  pull-up enable = %ld\n", code);
    return 1;
}

/* The flag: only bit 0 is used; it sets or clears bit 24 of the VHH1B shift
   register. What that does is not known (parallel spec, section 8). */
static int cmd_ilimit(int argc, char **argv)
{
    long code, flag;
    BYTE p[2];
    if (argc != 3 || !parse_number(argv[1], 0, 15, &code) || !parse_number(argv[2], 0, 1, &flag))
        return -1;
    p[0] = (BYTE)code;
    p[1] = (BYTE)flag;
    if (!command(OP_CURRENT_LIMIT, p, 2, NULL, 0)) return 0;
    printf("  over-current DAC = %ld, flag %ld\n", code, flag);
    return 1;
}

static int cmd_connect(int argc, char **argv)
{
    const Supply *s;
    int pin;
    if (argc != 3) return -1;
    if ((s = find_supply(argv[1])) == NULL) { printf("  unknown supply: %s\n", argv[1]); return 0; }
    if (!parse_pin(argv[2], &pin)) return 0;
    if (!reaches(s, pin)) {
        printf("  %s cannot be routed to pin %d.\n", s->what, pin);
        print_reach(s);
        return 0;
    }
    return connect_supply(s, pin);
}

static int cmd_disconnect(int argc, char **argv)
{
    int pin, i, all;
    const Supply *s = NULL;
    if (argc != 3) return -1;
    all = !_stricmp(argv[1], "all");
    if (!all && (s = find_supply(argv[1])) == NULL) { printf("  unknown supply: %s\n", argv[1]); return 0; }
    if (!parse_pin(argv[2], &pin)) return 0;
    if (s && !reaches(s, pin)) { printf("  %s cannot be routed to pin %d\n", s->what, pin); return 0; }
    for (i = 0; i < SUPPLIES; i++) {
        if ((s && &supplies[i] != s) || !reaches(&supplies[i], pin)) continue;
        if (!route(&supplies[i], pin, ROUTE_OFF)) return 0;
        printf("  pin %d: %s disconnected\n", pin, supplies[i].what);
    }
    return 1;
}

static int cmd_shift(int argc, char **argv)
{
    BYTE b[4], op;
    long v;
    int i;
    if (argc != 6) return -1;
    if (!_stricmp(argv[1], "vhh1a")) op = OP_SHIFT_VHH1A;
    else if (!_stricmp(argv[1], "vhh1b")) op = OP_SHIFT_VHH1B;
    else { printf("  unknown shift register: %s (vhh1a, vhh1b)\n", argv[1]); return 0; }
    for (i = 0; i < 4; i++) {
        if (!parse_number(argv[2 + i], 0, 255, &v)) { printf("  not a byte: %s\n", argv[2 + i]); return 0; }
        b[i] = (BYTE)v;
    }
    printf("  (direct write: no break before make)\n");
    if (!command(op, b, 4, NULL, 0)) return 0;
    printf("  %s shift register = %02X %02X %02X %02X\n", argv[1], b[0], b[1], b[2], b[3]);
    return 1;
}

static int cmd_peek(int argc, char **argv)
{
    long address, count = 1;
    BYTE p[6], out[MAX_READ];
    if (argc < 2 || argc > 3 || !parse_number(argv[1], 0, 0xFFFF, &address)
        || (argc == 3 && !parse_number(argv[2], 1, MAX_READ, &count)))
        return -1;
    if (count == 1) {           /* OP_43 Xl,Xh, then the byte */
        p[0] = (BYTE)address;
        p[1] = (BYTE)(address >> 8);
        if (!command(OP_XMEM_READ, p, 2, out, 1)) return 0;
    } else {                    /* OP_3A AA,55,Xl,Xm,Nl,Nm, then the bytes */
        p[0] = CONFIRM_1; p[1] = CONFIRM_2;
        p[2] = (BYTE)address; p[3] = (BYTE)(address >> 8);
        p[4] = (BYTE)(count - 1); p[5] = (BYTE)((count - 1) >> 8);
        if (!command(OP_XMEM_READ_ARRAY, p, 6, out, (int)count)) return 0;
    }
    print_bytes((unsigned)address, out, (int)count);
    return 1;
}

static int cmd_poke(int argc, char **argv)
{
    long address, v;
    BYTE p[6 + MAX_READ];
    int n = argc - 2, i;
    if (argc < 3 || n > MAX_READ || !parse_number(argv[1], 0, 0xFFFF, &address)) return -1;
    for (i = 0; i < n; i++) {
        if (!parse_number(argv[2 + i], 0, 255, &v)) { printf("  not a byte: %s\n", argv[2 + i]); return 0; }
        p[6 + i] = (BYTE)v;
    }
    printf("  (direct write: no break before make)\n");
    if (n == 1) {               /* OP_42 Xl,Xh,Di */
        BYTE q[3];
        q[0] = (BYTE)address; q[1] = (BYTE)(address >> 8); q[2] = p[6];
        if (!command(OP_XMEM_WRITE, q, 3, NULL, 0)) return 0;
    } else {                    /* OP_39 AA,55,Xl,Xm,Nl,Nm,Di... */
        p[0] = CONFIRM_1; p[1] = CONFIRM_2;
        p[2] = (BYTE)address; p[3] = (BYTE)(address >> 8);
        p[4] = (BYTE)(n - 1); p[5] = (BYTE)((n - 1) >> 8);
        if (!command(OP_XMEM_WRITE_ARRAY, p, 6 + n, NULL, 0)) return 0;
    }
    printf("  %d byte(s) written at %04lXh\n", n, address);
    return 1;
}

static int cmd_iram(int argc, char **argv)
{
    long address, count = 1;
    BYTE p[4], out[MAX_READ];
    if (argc < 2 || argc > 3 || !parse_number(argv[1], 0, 0xFF, &address)
        || (argc == 3 && !parse_number(argv[2], 1, 256 - address, &count)))
        return -1;
    p[0] = CONFIRM_1; p[1] = CONFIRM_2; p[2] = (BYTE)address; p[3] = (BYTE)(count - 1);
    if (!command(OP_IRAM_READ, p, 4, out, (int)count)) return 0;
    print_bytes((unsigned)address, out, (int)count);
    return 1;
}

static int cmd_eeprom(int argc, char **argv)
{
    long address, count = 1;        /* in 16-bit words, as the command's Nn */
    BYTE p[3], out[2 * EEPROM_WORDS];
    int i;
    if (argc < 3 || argc > 4) return -1;
    if (!_stricmp(argv[1], "top")) p[0] = EEPROM_TOP;
    else if (!_stricmp(argv[1], "bottom")) p[0] = EEPROM_BOTTOM;
    else { printf("  which EEPROM: top or bottom\n"); return 0; }
    if (!parse_number(argv[2], 0, EEPROM_WORDS - 1, &address)
        || (argc == 4 && !parse_number(argv[3], 1, EEPROM_WORDS, &count)))
        return -1;
    p[1] = (BYTE)address; p[2] = (BYTE)(count - 1);
    if (!command(OP_EEPROM_READ, p, 3, out, 2 * (int)count)) return 0;
    for (i = 0; i < count; i++)     /* the bytes in the order they come */
        printf("%s%02X %02X", i % 8 ? "  " : i ? "\n  " : "  ", out[2 * i], out[2 * i + 1]);
    printf("\n");
    return 1;
}

static int cmd_sense(int argc, char **argv)
{
    BYTE p[2] = { CONFIRM_1, CONFIRM_2 }, out[SENSE_BYTES];
    (void)argc; (void)argv;
    if (!command(OP_SENSE_PINS, p, 2, out, SENSE_BYTES)) return 0;
    print_bytes(0, out, SENSE_BYTES);
    return 1;
}

static int cmd_safe(int argc, char **argv)
{
    BYTE p[2] = { CONFIRM_1, CONFIRM_2 };
    (void)argc; (void)argv;
    if (!command(OP_PANIC, p, 2, NULL, 0)) return 0;
    printf("  back to the safe state (LABTOOL_OP_49)\n");
    return 1;
}

static int cmd_raw(int argc, char **argv)
{
    long v, count = 0;
    BYTE op, in[MAX_READ], out[MAX_READ];
    int i, n = 0;
    if (argc < 2 || !parse_number(argv[1], 0, 0x7F, &v)) return -1;
    op = (BYTE)v;
    for (i = 2; i < argc; i++) {
        if (!_stricmp(argv[i], "read")) {
            if (i + 2 != argc || !parse_number(argv[i + 1], 1, MAX_READ, &count)) return -1;
            break;
        }
        if (n == MAX_READ || !parse_number(argv[i], 0, 255, &v)) { printf("  not a byte: %s\n", argv[i]); return 0; }
        in[n++] = (BYTE)v;
    }
    printf("  (direct command: no break before make)\n");
    if (!command(op, in, n, out, (int)count)) return 0;
    if (count) print_bytes(0, out, (int)count);
    printf("  command %02Xh sent with %d byte(s)\n", (unsigned)op, n);
    return 1;
}

/* Hard reset through the shim: nReset asserted through the control
   register (its falling edge resets the LT48; shim spec 5.7), released. */
static int cmd_reset(int argc, char **argv)
{
    WD_TRANSFER io;
    DWORD n;
    (void)argc; (void)argv;
    memset(&io, 0, sizeof io);
    io.cmdTrans = WP_BYTE;
    io.dwPort = PORT_CONTROL;
    io.dwBytes = 1;
    io.Data = CONTROL_IDLE | CONTROL_NRESET;
    u48_DeviceIoControl(drv, IOCTL_02_INOUT_PORT, &io, sizeof io, NULL, 0, &n, NULL);
    io.Data = CONTROL_IDLE;
    u48_DeviceIoControl(drv, IOCTL_02_INOUT_PORT, &io, sizeof io, NULL, 0, &n, NULL);
    printf("  LT48 reset (if it did not restart, the shim says so in a message box)\n");
    return 1;
}

static int cmd_delay(int argc, char **argv)
{
    long ms;
    if (argc != 2 || !parse_number(argv[1], 0, 600000, &ms)) return -1;
    Sleep((DWORD)ms);
    return 1;
}

static int cmd_pause(int argc, char **argv)
{
    char line[16];
    (void)argc; (void)argv;
    printf("  press Enter to go on ");
    fflush(stdout);
    return fgets(line, sizeof line, stdin) != NULL;
}

static const Command commands[] = {
    { "help",       cmd_help,       "help                          this list" },
    { "version",    cmd_version,    "version                       the LT48 firmware version string" },
    { "leds",       cmd_leds,       "leds [orange] [red] [green] | off" },
    { "dac",        cmd_dac,        "dac vccp|vhh1a|vhh1b|vhh2 V   V: code 0..255, or volts (5.00V);\n"
                                    "                              VCCP 50 mV, VHH 100 mV per code" },
    { "pullup",     cmd_pullup,     "pullup V                      pull-up DAC: 0..15, or volts (333 mV per code)" },
    { "pullen",     cmd_pullen,     "pullen 0|15                   pull-up on/off (the level: pullup)" },
    { "ilimit",     cmd_ilimit,     "ilimit CODE 0|1               over-current DAC 0..15 and the flag in VHH1B (OP_56)" },
    { "connect",    cmd_connect,    "connect SUPPLY PIN            vccp gnd vgnd vhh1a vhh1b vhh2 to a socket pin;\n"
                                    "                              the other supplies on that pin go first" },
    { "disconnect", cmd_disconnect, "disconnect SUPPLY|all PIN" },
    { "shift",      cmd_shift,      "shift vhh1a|vhh1b B B B B     write a VHH shift register directly;\n"
                                    "                              the first byte switches relays: keep it 0" },
    { "peek",       cmd_peek,       "peek ADDR [N]                 read external memory (XMem)" },
    { "poke",       cmd_poke,       "poke ADDR B [B ...]           write external memory (DAC, relay registers)" },
    { "iram",       cmd_iram,       "iram ADDR [N]                 read internal RAM (28h..2Fh: shift registers)" },
    { "eeprom",     cmd_eeprom,     "eeprom top|bottom ADDR [N]    read a board EEPROM (N 16-bit words)" },
    { "sense",      cmd_sense,      "sense                         gentle sense of the socket pins (12 bytes)" },
    { "safe",       cmd_safe,       "safe                          back to the safe state (OP_49)" },
    { "raw",        cmd_raw,        "raw OP [B ...] [read N]       any command: opcode, bytes, bytes returned" },
    { "reset",      cmd_reset,      "reset                         hard-reset the LT48 (nReset)" },
    { "delay",      cmd_delay,      "delay MS" },
    { "pause",      cmd_pause,      "pause                         wait for Enter (to take a reading)" },
    { NULL, NULL, NULL }
};

static int cmd_help(int argc, char **argv)
{
    const Command *c;
    (void)argc; (void)argv;
    printf("Numbers: decimal or 0x hex. Socket pins 1..48. Nothing is undone on exit.\n");
    for (c = commands; c->name; c++) printf("  %s\n", c->usage);
    printf("  quit                          (interactive) end\n");
    return 1;
}

/* -----------------------------------------------------------------------------
 * run_line - splits a command line into words and runs the command
 * In:  line (modified)
 * Out: 1 on success, 0 on an error (message printed)
 * -------------------------------------------------------------------------- */
static int run_line(char *line)
{
    char *argv[64], *p = line;
    int argc = 0, r;
    const Command *c;

    while (argc < 64) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p || *p == '#') break;
        argv[argc++] = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) *p++ = 0;
    }
    if (argc == 0) return 1;
    for (c = commands; c->name && _stricmp(c->name, argv[0]); c++)
        ;
    if (!c->name) {
        printf("  unknown command: %s (\"help\" lists them)\n", argv[0]);
        return 0;
    }
    r = c->run(argc, argv);
    if (r < 0) {
        printf("  usage: %s\n", c->usage);
        return 0;
    }
    return r;
}

/* ---- Connecting ------------------------------------------------------------- */
static int open_lt48(int reset)
{
    HMODULE dll = LoadLibraryA("usb2lt48.dll");
    DWORD n;
    if (!dll) {
        printf("usb2lt48.dll not found (it must be next to lt48_debug.exe)\n");
        return 0;
    }
    u48_CreateFileA = (CreateFileA_t)GetProcAddress(dll, "U48_CreateFileA");
    u48_DeviceIoControl = (DeviceIoControl_t)GetProcAddress(dll, "U48_DeviceIoControl");
    u48_CloseHandle = (CloseHandle_t)GetProcAddress(dll, "U48_CloseHandle");
    u48_SetOptions = (SetOptions_t)GetProcAddress(dll, "U48_SetOptions");
    if (!u48_CreateFileA || !u48_DeviceIoControl || !u48_CloseHandle || !u48_SetOptions) {
        printf("usb2lt48.dll is too old (it needs U48_SetOptions)\n");
        return 0;
    }
    if (!reset) u48_SetOptions(U48_OPTION_NO_LT48_RESET);
    drv = u48_CreateFileA("\\\\.\\WINDRVR", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, 0, NULL);
    if (drv == INVALID_HANDLE_VALUE) {
        printf("opening the shim failed\n");
        return 0;
    }
    memset(&kp, 0, sizeof kp);
    kp.pcDriverName = "LTKP1";
    kp.pOpenData = &port;
    u48_DeviceIoControl(drv, IOCTL_1A_KP_OPEN, &kp, sizeof kp, NULL, 0, &n, NULL);
    if (!kp.hKernelPlugIn) {
        printf("no LT48: the shim could not open the adapter\n");
        u48_CloseHandle(drv);
        return 0;
    }
    return 1;
}

static void close_lt48(void)
{
    DWORD n;
    u48_DeviceIoControl(drv, IOCTL_1B_KP_CLOSE, &kp, sizeof kp, NULL, 0, &n, NULL);
    u48_CloseHandle(drv);
}

/* Printed on every start and with --help (owner's wording). */
static const char WARNING_TEXT[] =
    "WARNING: this tool is experimental and for professional use only.\n"
    "Improper use could cause hardware damage to the LT48.\n";

int main(int argc, char **argv)
{
    int first = 1, reset = 0, ok = 1, i;
    char line[1024];

    printf("%s\n", WARNING_TEXT);
    if (argc > 1 && !strcmp(argv[1], "--reset")) { reset = 1; first = 2; }
    if (argc > first && (!strcmp(argv[first], "--help") || !strcmp(argv[first], "-h"))) {
        printf("usage: lt48_debug [--reset] [\"COMMAND ARGS\" ...]\n"
               "  with commands: run them and exit; without: an interactive prompt\n"
               "  --reset: hard-reset the LT48 when connecting\n");
        cmd_help(0, NULL);
        return 0;
    }
    if (!open_lt48(reset)) return 1;

    if (argc > first) {
        for (i = first; i < argc && ok; i++) {
            strncpy(line, argv[i], sizeof line - 1);
            line[sizeof line - 1] = 0;
            printf("> %s\n", argv[i]);
            ok = run_line(line);
        }
    } else {
        printf("LT48 debugging tool: \"help\" lists the commands, \"quit\" ends.\n");
        for (;;) {
            printf("lt48> ");
            fflush(stdout);
            if (!fgets(line, sizeof line, stdin)) break;
            line[strcspn(line, "\r\n")] = 0;
            if (!_stricmp(line, "quit") || !_stricmp(line, "exit")) break;
            run_line(line);
        }
    }
    close_lt48();
    return ok ? 0 : 1;
}
