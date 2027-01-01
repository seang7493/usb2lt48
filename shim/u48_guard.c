/*
 * u48_guard.c - see u48_guard.h.
 */
#include "u48_guard.h"

#include <string.h>

/* The harmless commands: how many strobes each takes, opcode included.
   WORDS: then Nn + 1 words (two bytes each) read, Nn being the last of
   those strobes.
   COUNT: then the LT48 returns a count, and as many bytes are read.
   ARRAY: XMem address and count - 1, low bytes first, then as many bytes.
   BYTE1: XMem address, low byte first, then one byte.
   The last two only within the plain data RAM: below it are the buffers of
   the soft opcodes and interrupts (parallel spec, section 9.4), above it
   the peripherals.
   CALL: Call Address, only of the allowed program, just written there; it
   returns one byte. */
#define DATA_RAM        0x4800u
#define DATA_RAM_END    0xC000u
enum { PLAIN, WORDS, COUNT, ARRAY, BYTE1, CALL, SUPPLY, GROUND };
#define FNV_START       0xCBF29CE484222325ull
#define FNV_PRIME       0x100000001B3ull
#define FPGA_IMAGE      0x0ADA      /* bytes, always (parallel spec, section 10) */
static const struct { u8 op; unsigned short strobes; u8 then, confirm; } harmless[] = {
    { 0x00, 1, PLAIN, 0 },      /* NOP */
    { 0x0F, 2, PLAIN, 0 },      /* Pull-up DAC, at most about 5.25 V */
    { 0x11, 2, PLAIN, 0 },      /* Pull-up Enable */
    { 0x10, 3, SUPPLY, 0 },     /* VHHx DAC Immediate: Vn, Vv */
    { 0x12, 7, SUPPLY, 0 },     /* VHHx DAC Ramp: Vn, initial, final, step, Tu, Tx */
    { 0x13, 4, SUPPLY, 0 },     /* VHHx DAC Ramp fast settling: Vn, initial, final */
    { 0x1C, 2, SUPPLY, 0 },     /* Route VCCP "Relay VCC": P1 */
    { 0x1D, 2, GROUND, 0 },     /* Route GND "Relay GND": P1 */
    { 0x1E, 2, GROUND, 0 },     /* Route GND "Virtual GND" */
    { 0x38, 3 + FPGA_IMAGE, PLAIN, 1 }, /* XC3030 Configure: AA, 55, the image */
    { 0x39, 7, ARRAY, 1 },      /* XMem Write Array: AA, 55, Xl, Xm, Nl, Nm */
    { 0x3A, 7, ARRAY, 1 },      /* XMem Read Array, the same */
    { 0x3B, 5, CALL, 1 },       /* Call Address: AA, 55, Xl, Xm */
    { 0x3E, 4, WORDS, 0 },      /* EEPROM Read: Es, Ea, Nn */
    { 0x40, 2, PLAIN, 0 },      /* Set LEDs */
    { 0x42, 3, BYTE1, 0 },      /* XMem Write Single Byte: Xl, Xm */
    { 0x43, 3, BYTE1, 0 },      /* XMem Read Single Byte, the same */
    { 0x47, 3 + 12, PLAIN, 1 }, /* Gentle Sense Socket Pins: AA, 55, 12 bytes */
    { 0x49, 3, PLAIN, 1 },      /* Panic, return to the safe state: AA, 55 */
    { 0x4C, 3, PLAIN, 0 },      /* Echo Single Byte: Di, Do */
    { 0x4E, 2, PLAIN, 0 },      /* Delay, us */
    { 0x4F, 3, PLAIN, 0 },      /* Delay, 0.1 ms */
    { 0x50, 3, PLAIN, 1 },      /* Soft reset: AA, 55 */
    { 0x51, 4, COUNT, 1 },      /* Firmware Version String: AA, 55, No, ... */
    { 0x56, 3, SUPPLY, 0 },     /* Set Current Limit DAC and a flag: Vc, Di */
    { 0x54, 1, PLAIN, 0 },      /* To the safe state if over-current has occurred */
};

void u48_guard_reset(U48Guard *g)
{
    unsigned long long allowed[U48_GUARD_PROGRAMS];
    int pin = g->supply_pin;
    memcpy(allowed, g->allowed, sizeof allowed);
    memset(g, 0, sizeof *g);
    memcpy(g->allowed, allowed, sizeof allowed);
    g->supply_pin = pin;
}

/* Whether byte may be the next parameter of a supply or ground command. The
   supply: only VCCP (Vn 0), at most VCCP_MAX, only to supply_pin. No ground
   to that pin. Disconnecting is always allowed, but only socket pins: the
   LT48 does not check P1, and 1Eh with one past pin 48 changes a bit
   somewhere in its internal RAM (parallel spec, section 8). */
#define VCCP_MAX        110         /* 5.5 V in steps of 50 mV */
#define P1_MAX          0x5F        /* pin 48, connect */
#define CONNECT(pin)    ((((pin) - 1) << 1) | 1)
static int parameter_ok(const U48Guard *g, u8 byte)
{
    switch (g->op) {
    case 0x10: case 0x12: case 0x13:
        if (g->taken == 1) return byte == 0;
        if (g->op == 0x12 && g->taken == 4)     /* the step: it must meet the final value */
            return byte != 0 && (g->last[3] - g->last[2]) % byte == 0;
        return (g->op == 0x12 && g->taken > 4) || byte <= VCCP_MAX;
    case 0x1C:
        if (byte > P1_MAX) return 0;
        return !(byte & 1) || byte == CONNECT(g->supply_pin);
    case 0x1D: case 0x1E:
        if (byte > P1_MAX) return 0;
        return !g->supply_pin || byte != CONNECT(g->supply_pin);
    }
    return 1;
}

int u48_guard_rest(const U48Guard *g, u8 *bytes)
{
    int n = 0, k;
    if (g->left == 0 || g->left > 8) return 0;
    switch (g->op) {
    case 0x10: case 0x12: case 0x13: case 0x1C: case 0x1D: case 0x1E:
        for (k = (int)g->taken; n < (int)g->left; k++)
            bytes[n++] = (u8)(g->op == 0x12 && k == 4 ? 1 : 0);
        return n;
    }
    return 0;
}

/* Whether the LT48's command reference (parallel spec, section 8) has the
   opcode */
static int is_opcode(u8 op)
{
    static const u8 ranges[][2] = {
        { 0x00, 0x00 }, { 0x0F, 0x14 }, { 0x18, 0x1A }, { 0x1C, 0x1E }, { 0x20, 0x22 }, { 0x28, 0x2A },
        { 0x30, 0x32 }, { 0x38, 0x45 }, { 0x47, 0x4A }, { 0x4C, 0x59 }, { 0x5C, 0x5D }, { 0x60, 0x63 },
        { 0x70, 0x77 },
    };
    size_t i;
    for (i = 0; i < sizeof ranges / sizeof ranges[0]; i++)
        if (op >= ranges[i][0] && op <= ranges[i][1]) return 1;
    return 0;
}

static int any_ready(const U48Guard *g)
{
    int k;
    for (k = 0; k < U48_GUARD_PROGRAMS; k++) if (g->ready[k].length) return 1;
    return 0;
}

/* One strobe. Returns 0 if it may not be made. */
static int strobe(U48Guard *g, u8 byte, int command)
{
    size_t i;
    if (g->want_count) return 0;        /* how many bytes follow is not known yet */
    if (g->left == 0) {
        if (!command) return !g->refused;       /* an FPGA byte */
        byte &= 0x7F;                   /* the interpreter ignores the top bit */
        for (i = 0; i < sizeof harmless / sizeof harmless[0]; i++) {
            if (harmless[i].op != byte) continue;
            if (harmless[i].then == CALL && !any_ready(g)) break;
            if (harmless[i].then == SUPPLY && !g->supply_pin) break;
            g->refused = 0;
            if (byte) g->running = 0;       /* 00h may be the program's as well */
            g->op = byte;
            g->taken = 1;
            g->left = harmless[i].strobes - 1u;
            return 1;
        }
        if (g->running && !is_opcode(byte)) return 1;   /* for the program, not a command */
        g->blocked = byte;
        return 0;
    }
    for (i = 0; harmless[i].op != g->op; i++) ;
    /* a wrong confirmation byte ends the command early: the next would be
       an opcode */
    if (harmless[i].confirm && g->taken <= 2 && byte != (g->taken == 1 ? 0xAA : 0x55)) return 0;
    if (!parameter_ok(g, byte)) {
        g->blocked = g->op;
        return 0;
    }
    if (g->op == 0x1C && byte == CONNECT(g->supply_pin)) g->powered = 1;
    if (g->op == 0x39 && g->taken >= harmless[i].strobes) {    /* its data */
        g->fingerprint = (g->fingerprint ^ byte) * FNV_PRIME;
        if (g->left == 1) {
            int k;
            g->writes_done++;
            g->entry = g->address;
            for (k = 0; k < U48_GUARD_PROGRAMS; k++) {
                if (!g->allowed[k] || g->fingerprint != g->allowed[k]) continue;
                g->ready[k].address = g->address;
                g->ready[k].length = g->length;
            }
        }
    }
    g->last[g->taken & 3] = byte;
    g->taken++;
    g->left--;
    if (g->op == 0x38 && g->left == 0) g->images++;
    if ((g->op == 0x49 || g->op == 0x50) && g->left == 0) g->powered = 0;
    if (g->taken == harmless[i].strobes) {
        if (harmless[i].then == WORDS) g->left = 2 * (byte + 1u);
        if (harmless[i].then == COUNT) g->want_count = 1;
        if (harmless[i].then == CALL) {
            u32 entry = g->last[3] | (u32)g->last[0] << 8;
            int k;
            for (k = 0; k < U48_GUARD_PROGRAMS; k++)
                if (g->ready[k].length && g->ready[k].address == entry) break;
            if (k == U48_GUARD_PROGRAMS) {
                g->blocked = g->op;
                return 0;
            }
            g->running = 1;
            return 1;
        }
        if (harmless[i].then == ARRAY || harmless[i].then == BYTE1) {
            int array = harmless[i].then == ARRAY;  /* address at 3, 4 or 1, 2 */
            g->address = array ? g->last[3] | (u32)g->last[0] << 8 : g->last[1] | (u32)g->last[2] << 8;
            g->length = array ? (g->last[1] | (u32)g->last[2] << 8) + 1u : 1u;
            g->memory_ops++;
            if (g->op == 0x39 || g->op == 0x42) {   /* what it overwrites is no longer the program */
                int k;
                for (k = 0; k < U48_GUARD_PROGRAMS; k++)
                    if (g->address < g->ready[k].address + g->ready[k].length
                        && g->ready[k].address < g->address + g->length) g->ready[k].length = 0;
            }
            if (g->op == 0x39) g->fingerprint = FNV_START;
            g->left = g->length;
            if (g->address < DATA_RAM || g->address + g->length > DATA_RAM_END) {
                g->blocked = g->op;
                return 0;
            }
        }
    }
    return 1;
}

/* Runs the transfer's strobes through *g */
static int follow(U48Guard *g, int tt, const U48Transfer *x)
{
    U48Job job;
    U48Transfer copy = *x;
    U48Op op;
    int first = 1;
    u48_job_start(&job, tt, &copy, 0);
    while (u48_job_next(&job, &op, 512, 512) > 0) {
        int i;
        if (op.kind != U48_OP_DATA) continue;
        for (i = 0; i < op.strobes; i++) {
            int cc = op.opcode & 0xC0;
            int command = cc == CC_ALL_COMMAND || (cc == CC_ONE_COMMAND && first);
            first = 0;
            if (!strobe(g, op.out ? op.out[i] : op.out_const, command)) return 0;
        }
    }
    return 1;
}

int u48_guard_check(U48Guard *g, U48Guard *next, int tt, const U48Transfer *x)
{
    *next = *g;
    next->blocked = -1;
    if (!g->lost && g->running && (tt == 0x2E || tt == 0x37)) return 1;     /* the program's answer */
    /* second generation up to 3Dh: not the resume types. Test vectors only
       as FPGA bytes, with no command in them or around them: a failed test
       stops them midway */
    if (!g->lost && u48_is_hardware_tt(tt) && tt >= TT_GEN2_FIRST && tt <= 0x3D && follow(next, tt, x)
        && ((tt != 0x2D && tt != 0x34)
            || (g->left == 0 && next->left == 0 && next->op == g->op && next->taken == g->taken)))
        return 1;
    g->blocked = next->blocked;
    g->address = next->address;
    g->length = next->length;
    if (g->blocked >= 0) g->refused = 1;
    return 0;
}

void u48_guard_done(U48Guard *g, const U48Guard *next, int tt, u32 result, const U48Transfer *x)
{
    if (result != 1) {          /* how many strobes it made is not followed */
        g->lost = 1;
        g->powered |= next->powered;
        return;
    }
    *g = *next;
    if (g->want_count) {
        switch (tt) {           /* those that read the byte after their last strobe */
        case 0x21: case 0x22: case 0x23: case 0x24: case 0x26: case 0x29: case 0x3B: case 0x3C:
            g->left = x->return_data & 0xFF;
            g->want_count = 0;
            break;
        case 0x2E: case 0x37:       /* into the buffer */
            if (x->buffer_advance < 1) break;
            g->left = x->buffer[x->buffer_advance - 1];
            g->want_count = 0;
            break;
        }
    }
}
