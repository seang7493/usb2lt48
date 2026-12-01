/*
 * test_timing.c - pin timing test with the LT48's own test handlers
 * (firmware/lt48_test/lt48_timing.a51), for the timing sweep
 * (tools/timing_sweep.py) and for rechecking the shipped delays with a
 * different cable.
 *
 * The handlers check every strobe on the LT48 side:
 *   LABTOOL_OP_71  receive check: each byte compared with a pattern; a
 *                  missed strobe shows as a short count, a damaged byte as
 *                  a mismatch. Sent with TT 2C: the FX2's wait loop, so this
 *                  tests the strobe width (STROBE_LOW_CYCLES).
 *   LABTOOL_OP_72  send check: each strobe answered with the next pattern
 *                  byte, read with TT 2E: the read loop, so this tests
 *                  T_back and T_mux (BACK_DATA_CYCLES, BACK_MUX_CYCLES).
 *
 * Safety: a firmware variant under test may lose or damage strobes. If that
 * happened in the middle of an ordinary command, the bytes after it would be
 * taken as opcodes, and some opcodes route supply rails to socket pins. So
 * the phases are separate runs, and the sweep loads the default (proven)
 * firmware for every phase except "burst":
 *   prepare   load the handlers into LT48 RAM 4100h..42FFh, read them back
 *   clear     zero the results (internal RAM 70h..7Eh, LABTOOL_OP_53)
 *   burst     (the variant) only the opcode byte 71h or 72h in command mode,
 *             coming from the idle data FFh, so its bits only fall (the fast
 *             edge); then data mode only. Bytes in data mode that the
 *             handler does not take go to the FPGA, which is harmless with
 *             the ZIF socket empty. Waits for the handler's timeout before
 *             it ends.
 *   results   read the results (LABTOOL_OP_52) and decide pass or fail
 *   check     all of it in one run, on the firmware that is loaded: for
 *             the shipped delays, e.g. with another cable
 *   contact   first contact over an untried cable or firmware: NOPs and
 *             echoes of 00 and D0 only, harmless if a strobe is lost
 *   controls  (proven firmware) faults made on purpose - a damaged byte,
 *             missing strobes - must be reported exactly
 *
 * Usage:
 *   test_timing prepare
 *   test_timing clear
 *   test_timing burst   receive|send COUNT FIRST XOR ADD
 *   test_timing results receive|send COUNT FIRST XOR ADD [--sent-errors N]
 *   test_timing check   [--count N] [--rounds R]
 *   test_timing controls
 *   test_timing contact [ROUNDS]
 *   test_timing led HEX       (LABTOOL_OP_40: 01 orange, 02 red, 04 green)
 * FIRST, XOR, ADD in hex. The next pattern byte is (byte XOR Xor) + Add.
 * Output: one line "RESULT PASS|FAIL key=value ..." per decision; exit
 * code 0 for pass.
 *
 * Needs: the extension loaded, the Driver Board, a powered LT48 with the ZIF
 * socket EMPTY, usb2lt48.dll next to this program, build\lt48_timing.hex.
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

#define PADDING         0xD0        /* parallel interface spec 5.1 */
#define HANDLER_HEX     "build\\lt48_timing.hex"
#define CODE_START      0x4100      /* LABTOOL_OP_71's buffer */
#define CODE_END        0x4300      /* ... to the end of LABTOOL_OP_72's */
#define U48_OPTION_NO_LT48_RESET 0x00000001u    /* shim/u48_driver_if.h */
#define OP_RECEIVE      0x71
#define OP_SEND         0x72
#define RESULTS_ADDR    0x70
#define RESULT_BYTES    15
#define ST_DONE         1
#define HANDLER_TIMEOUT_MS 400      /* the handlers give up after ~262 ms */
#define MAX_COUNT       65000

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

static int open_lt48(void)
{
    HMODULE dll = LoadLibraryA("usb2lt48.dll");
    LTPortSpec_t port = { 0x378, 20000 };
    DWORD n;
    static LTPortSpec_t port_static;
    if (!dll) { printf("usb2lt48.dll not found\n"); return 0; }
    u48_CreateFileA = (CreateFileA_t)GetProcAddress(dll, "U48_CreateFileA");
    u48_DeviceIoControl = (DeviceIoControl_t)GetProcAddress(dll, "U48_DeviceIoControl");
    u48_CloseHandle = (CloseHandle_t)GetProcAddress(dll, "U48_CloseHandle");
    if (!u48_CreateFileA || !u48_DeviceIoControl || !u48_CloseHandle) { printf("exports missing\n"); return 0; }
    /* The phases (prepare, clear, burst, results) are separate runs that
       build on each other: the handlers and results live in LT48 RAM, so
       the shim must not reset the LT48 when this process opens it. */
    {
        typedef DWORD (WINAPI *SetOptions_t)(DWORD);
        SetOptions_t set_options = (SetOptions_t)GetProcAddress(dll, "U48_SetOptions");
        if (!set_options) { printf("usb2lt48.dll is too old (it needs U48_SetOptions)\n"); return 0; }
        set_options(U48_OPTION_NO_LT48_RESET);
    }
    drv = u48_CreateFileA("\\\\.\\WINDRVR", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    port_static = port;
    memset(&kp, 0, sizeof kp);
    kp.pcDriverName = "LTKP1";
    kp.pOpenData = &port_static;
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

/* ---- Commands with the proven firmware ------------------------------------ */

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

/* LABTOOL_OP_39 XMem Write Array: 39 AA 55 Xl Xm Nl Nm Di...
   Measured on firmware 2.20: Nm:Nl is the number of bytes minus one (a
   count of 1 takes two bytes), like Nn of the other opcodes. */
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

/* LABTOOL_OP_3A XMem Read Array: 3A AA 55 Xl Xm Nl Nm Do...
   Nm:Nl is the number of bytes minus one, as for LABTOOL_OP_39. */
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

/* The handlers' code from the Intel HEX file, CODE_START..CODE_END; gaps
   are RET (22h). Returns the length up to the last byte written. */
static int load_handler_hex(BYTE *image)
{
    FILE *f = fopen(HANDLER_HEX, "r");
    char line[600];
    int end = 0;
    memset(image, 0x22, CODE_END - CODE_START);
    if (!f) { printf("%s not found: run tools\\build_firmware.cmd\n", HANDLER_HEX); return 0; }
    while (fgets(line, sizeof line, f)) {
        unsigned count, addr, type, i, b;
        if (line[0] != ':' || sscanf(line + 1, "%2x%4x%2x", &count, &addr, &type) != 3) continue;
        if (type != 0) continue;
        for (i = 0; i < count; i++) {
            unsigned a = addr + i;
            if (sscanf(line + 9 + 2 * i, "%2x", &b) != 1 || a < CODE_START || a >= CODE_END) {
                printf("%s: byte at %04X outside the soft-opcode buffers\n", HANDLER_HEX, a);
                fclose(f);
                return 0;
            }
            image[a - CODE_START] = (BYTE)b;
            if ((int)(a - CODE_START + 1) > end) end = (int)(a - CODE_START + 1);
        }
    }
    fclose(f);
    return end;
}

static int cmd_prepare(void)
{
    BYTE image[CODE_END - CODE_START], back[CODE_END - CODE_START];
    int n = load_handler_hex(image), i;
    if (!n) return 1;
    if (!lt48_answers()) { printf("RESULT FAIL the LT48 does not answer\n"); return 1; }
    if (!xmem_write(CODE_START, image, (WORD)n)) { printf("RESULT FAIL writing the handlers\n"); return 1; }
    memset(back, 0, sizeof back);
    if (!xmem_read(CODE_START, back, (WORD)n)) { printf("RESULT FAIL reading the handlers back\n"); return 1; }
    for (i = 0; i < n; i++)
        if (back[i] != image[i]) {
            int k;
            printf("RESULT FAIL handler code differs at %04X: %02X, wrote %02X\n",
                   CODE_START + i, back[i], image[i]);
            printf("  wrote:");
            for (k = 0; k < 12; k++) printf(" %02X", image[k]);
            printf("\n  read: ");
            for (k = 0; k < 12; k++) printf(" %02X", back[k]);
            printf("\n");
            /* never leave half-written code behind a soft opcode: RET at
               both entries (LABTOOL_OP_42, one byte each) */
            fixed(0x20, 0x42, CODE_START & 0xFF, CODE_START >> 8, 0x22, NULL);
            fixed(0x20, 0x42, (CODE_START + 0x100) & 0xFF, (CODE_START + 0x100) >> 8, 0x22, NULL);
            return 1;
        }
    printf("RESULT PASS handlers loaded at %04X..%04X and read back\n", CODE_START, CODE_START + n - 1);
    return 0;
}

static int cmd_clear(void)
{
    BYTE zeros[RESULT_BYTES];
    memset(zeros, 0, sizeof zeros);
    if (!lt48_answers() || !iram_write(RESULTS_ADDR, zeros, RESULT_BYTES)) {
        printf("RESULT FAIL clearing the results\n");
        return 1;
    }
    printf("RESULT PASS results cleared\n");
    return 0;
}

/* ---- The burst: the only part that runs on a variant --------------------- */

typedef struct { int send; unsigned count; BYTE first, xor_, add; } Pattern;

static void make_pattern(const Pattern *p, BYTE *out)
{
    BYTE b = p->first;
    unsigned i;
    for (i = 0; i < p->count; i++) {
        out[i] = b;
        b = (BYTE)((b ^ p->xor_) + p->add);
    }
}

/* Returns the number of replies that differ from the pattern (send), or 0;
   -1 if a transfer failed. */
static long burst(const Pattern *p, unsigned long *first_bad, BYTE *got, BYTE *wanted)
{
    BYTE *buf = (BYTE *)malloc(p->count + 5), *want = (BYTE *)malloc(p->count);
    BYTE params[5];
    long bad = 0;
    DWORD r;
    unsigned i;
    params[0] = (BYTE)p->count; params[1] = (BYTE)(p->count >> 8);
    params[2] = p->first; params[3] = p->xor_; params[4] = p->add;
    make_pattern(p, want);
    *first_bad = (unsigned long)-1;
    /* the opcode, in command mode, from the idle data FFh */
    r = fixed(0x1D, (BYTE)(p->send ? OP_SEND : OP_RECEIVE), 0, 0, 0, NULL);
    if (r != 1) { printf("opcode: result %lu\n", r); bad = -1; goto done; }
    if (!p->send) {
        memcpy(buf, params, 5);
        memcpy(buf + 5, want, p->count);
        r = buffer_tt(0x2C, buf, (WORD)(p->count + 5));
        if (r != 1) { printf("TT 2C: result %lu\n", r); bad = -1; }
        goto done;
    }
    memcpy(buf, params, 5);
    r = buffer_tt(0x2C, buf, 5);
    if (r != 1) { printf("TT 2C (parameters): result %lu\n", r); bad = -1; goto done; }
    memset(buf, 0, p->count);
    r = buffer_tt(0x2E, buf, (WORD)p->count);
    if (r != 1) { printf("TT 2E: result %lu\n", r); bad = -1; goto done; }
    for (i = 0; i < p->count; i++)
        if (buf[i] != want[i]) {
            if (!bad++) { *first_bad = i; *got = buf[i]; *wanted = want[i]; }
        }
done:
    /* let a handler that misses strobes time out before anything else happens */
    Sleep(HANDLER_TIMEOUT_MS);
    free(buf);
    free(want);
    return bad;
}

/* ---- Results ----------------------------------------------------------------- */

static int read_and_judge(const Pattern *p, long sent_errors, unsigned long sent_first, BYTE sent_got,
                          BYTE sent_wanted)
{
    BYTE r[RESULT_BYTES];
    unsigned handled, mismatches, first_index, count;
    int pass;
    memset(r, 0xEE, sizeof r);
    if (!lt48_answers() || !iram_read(RESULTS_ADDR, r, RESULT_BYTES)) {
        printf("RESULT FAIL reading the results (LT48 out of step?)\n");
        return 1;
    }
    handled = r[0] | r[1] << 8;
    mismatches = r[2] | r[3] << 8;
    first_index = r[4] | r[5] << 8;
    count = r[10] | r[11] << 8;
    pass = r[9] == (p->send ? OP_SEND : OP_RECEIVE) && r[8] == ST_DONE && handled == p->count
        && count == p->count && r[12] == p->first && r[13] == p->xor_ && r[14] == p->add
        && mismatches == 0 && sent_errors == 0;
    printf("RESULT %s %s count=%u first=%02X xor=%02X add=%02X handler=%02X status=%u handled=%u",
           pass ? "PASS" : "FAIL", p->send ? "send" : "receive", p->count, p->first, p->xor_, p->add,
           r[9], r[8], handled);
    if (!p->send)
        printf(" mismatches=%u", mismatches);
    else
        printf(" read_errors=%ld", sent_errors);
    if (mismatches)
        printf(" first_bad=%u got=%02X wanted=%02X", first_index, r[6], r[7]);
    if (sent_errors > 0)
        printf(" first_bad=%lu got=%02X wanted=%02X", sent_first, sent_got, sent_wanted);
    if (r[9] == 0) printf(" (the handler did not run: opcode missed?)");
    printf("\n");
    return pass ? 0 : 1;
}

static int parse_pattern(int argc, char **argv, int i, Pattern *p)
{
    if (i + 4 >= argc) return 0;
    if (!strcmp(argv[i], "send")) p->send = 1;
    else if (!strcmp(argv[i], "receive")) p->send = 0;
    else return 0;
    p->count = (unsigned)strtoul(argv[i + 1], NULL, 0);
    p->first = (BYTE)strtoul(argv[i + 2], NULL, 16);
    p->xor_ = (BYTE)strtoul(argv[i + 3], NULL, 16);
    p->add = (BYTE)strtoul(argv[i + 4], NULL, 16);
    return p->count >= 1 && p->count <= MAX_COUNT;
}

/* The patterns: every data bit rising together (the slow edge), alternating
   bits, a count; for the replies, nibbles that differ and both change on
   every byte, so a stale nibble always shows. */
static const Pattern check_patterns[] = {
    { 0, 0, 0x00, 0xFF, 0x00 },     /* 00 FF 00 FF ... */
    { 0, 0, 0x55, 0xFF, 0x00 },     /* 55 AA 55 AA ... */
    { 0, 0, 0x00, 0x00, 0x01 },     /* 00 01 02 03 ... */
    { 1, 0, 0x0F, 0xFF, 0x00 },     /* 0F F0 0F F0 ... */
    { 1, 0, 0x5A, 0xFF, 0x00 },     /* 5A A5 5A A5 ... */
    { 1, 0, 0x3C, 0xFF, 0x00 },     /* 3C C3 3C C3 ... */
};

static int cmd_check(unsigned count, int rounds)
{
    int round, k, failures = 0;
    if (cmd_prepare()) return 1;
    for (round = 0; round < rounds; round++)
        for (k = 0; k < (int)(sizeof check_patterns / sizeof check_patterns[0]); k++) {
            Pattern p = check_patterns[k];
            unsigned long first_bad;
            BYTE got = 0, wanted = 0;
            long sent_errors;
            p.count = count;
            if (cmd_clear()) return 1;
            sent_errors = burst(&p, &first_bad, &got, &wanted);
            failures += read_and_judge(&p, sent_errors, first_bad, got, wanted);
        }
    printf("RESULT %s %d of %d runs failed\n", failures ? "FAIL" : "PASS", failures,
           rounds * (int)(sizeof check_patterns / sizeof check_patterns[0]));
    return failures ? 1 : 0;
}

/* First contact over an untried cable or firmware: only bytes that are
   harmless whatever the LT48 makes of them: NOP (00, command mode), and
   Echo Single Byte (4C, command mode) of 52 or D0 with D0 padding (data
   mode). If a strobe is lost or doubled, a command-mode byte is 00 (NOP)
   or 4C (an echo), and a data-mode byte reaches either the command
   interpreter as 52 or D0 (52 and 50 without AA 55: nothing happens) or
   the FPGA as pin 20 with its driver disabled (52) or the non-existent pin
   52 (D0). Never 00 in data mode: as FPGA data it drives socket pin 0. */
static int cmd_contact(int rounds)
{
    int i, bad = 0, first_bad = -1;
    for (i = 0; i < rounds; i++) {
        BYTE v = (BYTE)(i & 1 ? 0xD0 : 0x52), b = 0x5A;
        DWORD r1 = fixed(0x1D, 0x00, 0, 0, 0, NULL);
        DWORD r2 = fixed(0x23, 0x4C, v, PADDING, 0, &b);
        if (r1 != 1 || r2 != 1 || b != v) {
            if (first_bad < 0) {
                first_bad = i;
                printf("round %d: NOP %lu, echo of %02X -> %02X (result %lu)\n", i, r1, v, b, r2);
            }
            bad++;
        }
    }
    printf("RESULT %s contact: %d of %d NOP + echo rounds wrong\n", bad ? "FAIL" : "PASS", bad, rounds);
    return bad ? 1 : 0;
}

/* Controls on the proven firmware: faults made on purpose, which the
   handlers must report exactly, so a PASS of the sweep means something. */
static int control(const char *name, int ok)
{
    printf("RESULT %s control: %s\n", ok ? "PASS" : "FAIL", name);
    return ok ? 0 : 1;
}

static int read_results(BYTE *r)
{
    memset(r, 0xEE, RESULT_BYTES);
    return lt48_answers() && iram_read(RESULTS_ADDR, r, RESULT_BYTES);
}

static int cmd_controls(void)
{
    enum { N = 500 };
    BYTE buf[N + 5], r[RESULT_BYTES];
    Pattern p = { 0, N, 0x00, 0xFF, 0x00 };
    int failures = 0;
    if (cmd_prepare()) return 1;

    /* 1. a damaged byte at index 7: one mismatch, reported there */
    if (cmd_clear()) return 1;
    buf[0] = N & 0xFF; buf[1] = N >> 8; buf[2] = 0x00; buf[3] = 0xFF; buf[4] = 0x00;
    make_pattern(&p, buf + 5);
    buf[5 + 7] ^= 0x10;
    fixed(0x1D, OP_RECEIVE, 0, 0, 0, NULL);
    buffer_tt(0x2C, buf, N + 5);
    Sleep(HANDLER_TIMEOUT_MS);
    failures += control("a damaged byte is reported at its index",
                        read_results(r) && r[8] == ST_DONE && (r[0] | r[1] << 8) == N
                        && (r[2] | r[3] << 8) == 1 && (r[4] | r[5] << 8) == 7
                        && r[6] == (BYTE)(0xFF ^ 0x10) && r[7] == 0xFF);

    /* 2. three strobes fewer than announced: the receive check times out */
    if (cmd_clear()) return 1;
    buf[0] = (N + 3) & 0xFF; buf[1] = (N + 3) >> 8;
    make_pattern(&p, buf + 5);
    fixed(0x1D, OP_RECEIVE, 0, 0, 0, NULL);
    buffer_tt(0x2C, buf, N + 5);
    Sleep(HANDLER_TIMEOUT_MS);
    failures += control("missing strobes end the receive check in its timeout",
                        read_results(r) && r[8] == 3 && (r[0] | r[1] << 8) == N && (r[2] | r[3] << 8) == 0);

    /* 3. the same for the send check */
    if (cmd_clear()) return 1;
    buf[0] = (N + 2) & 0xFF; buf[1] = (N + 2) >> 8; buf[2] = 0x0F; buf[3] = 0xFF; buf[4] = 0x00;
    fixed(0x1D, OP_SEND, 0, 0, 0, NULL);
    buffer_tt(0x2C, buf, 5);
    buffer_tt(0x2E, buf + 5, N);
    Sleep(HANDLER_TIMEOUT_MS);
    failures += control("missing strobes end the send check in its timeout",
                        read_results(r) && r[8] == 3 && (r[0] | r[1] << 8) == N);

    failures += control("the LT48 is in step afterwards", lt48_answers());
    printf("RESULT %s controls\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}

static void usage(void)
{
    printf("usage: test_timing prepare | clear\n"
           "       test_timing burst   receive|send COUNT FIRST XOR ADD\n"
           "       test_timing results receive|send COUNT FIRST XOR ADD [--sent ERRORS FIRSTBAD GOT WANTED]\n"
           "       test_timing check   [--count N] [--rounds R]\n"
           "       test_timing controls\n"
           "       test_timing contact [ROUNDS]\n"
           "       test_timing led HEX   (01 orange, 02 red, 04 green)\n");
}

int main(int argc, char **argv)
{
    Pattern p;
    int rc;
    if (argc < 2) { usage(); return 2; }
    memset(&p, 0, sizeof p);
    if (!strcmp(argv[1], "burst") || !strcmp(argv[1], "results")) {
        if (!parse_pattern(argc, argv, 2, &p)) { usage(); return 2; }
    }
    if (!open_lt48()) return 1;
    if (!strcmp(argv[1], "prepare")) {
        rc = cmd_prepare();
    } else if (!strcmp(argv[1], "clear")) {
        rc = cmd_clear();
    } else if (!strcmp(argv[1], "burst")) {
        unsigned long first_bad;
        BYTE got = 0, wanted = 0;
        long errors = burst(&p, &first_bad, &got, &wanted);
        /* the results phase judges; this only reports what the PC read */
        printf("SENT %ld %lu %02X %02X\n", errors, errors > 0 ? first_bad : 0UL, got, wanted);
        rc = errors < 0 ? 1 : 0;
    } else if (!strcmp(argv[1], "results")) {
        long errors = 0;
        unsigned long first_bad = 0;
        unsigned g = 0, w = 0;
        if (argc >= 12 && !strcmp(argv[7], "--sent")) {
            errors = atol(argv[8]);
            first_bad = strtoul(argv[9], NULL, 0);
            g = (unsigned)strtoul(argv[10], NULL, 16);
            w = (unsigned)strtoul(argv[11], NULL, 16);
        }
        rc = read_and_judge(&p, errors, first_bad, (BYTE)g, (BYTE)w);
    } else if (!strcmp(argv[1], "led") && argc > 2) {
        /* LABTOOL_OP_40 Set LEDs: 01h orange, 02h red, 04h green */
        DWORD r = fixed(0x1E, 0x40, (BYTE)strtoul(argv[2], NULL, 16), 0, 0, NULL);
        printf("RESULT %s LEDs %s\n", r == 1 ? "PASS" : "FAIL", argv[2]);
        rc = r == 1 ? 0 : 1;
    } else if (!strcmp(argv[1], "contact")) {
        rc = cmd_contact(argc > 2 ? atoi(argv[2]) : 500);
    } else if (!strcmp(argv[1], "controls")) {
        rc = cmd_controls();
    } else if (!strcmp(argv[1], "check")) {
        unsigned count = 20000;
        int rounds = 1, i;
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--count") && i + 1 < argc) count = (unsigned)strtoul(argv[++i], NULL, 0);
            else if (!strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = atoi(argv[++i]);
        }
        if (count < 1 || count > MAX_COUNT) { usage(); close_lt48(); return 2; }
        rc = cmd_check(count, rounds);
    } else {
        usage();
        rc = 2;
    }
    close_lt48();
    return rc;
}
