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
enum { PLAIN, WORDS, COUNT, ARRAY, BYTE1, CALL };
#define FNV_START       0xCBF29CE484222325ull
#define FNV_PRIME       0x100000001B3ull
static const struct { u8 op, strobes, then, confirm; } harmless[] = {
    { 0x00, 1, PLAIN, 0 },      /* NOP */
    { 0x39, 7, ARRAY, 1 },      /* XMem Write Array: AA, 55, Xl, Xm, Nl, Nm */
    { 0x3A, 7, ARRAY, 1 },      /* XMem Read Array, the same */
    { 0x3B, 5, CALL, 1 },       /* Call Address: AA, 55, Xl, Xm */
    { 0x3E, 4, WORDS, 0 },      /* EEPROM Read: Es, Ea, Nn */
    { 0x40, 2, PLAIN, 0 },      /* Set LEDs */
    { 0x42, 3, BYTE1, 0 },      /* XMem Write Single Byte: Xl, Xm */
    { 0x43, 3, BYTE1, 0 },      /* XMem Read Single Byte, the same */
    { 0x49, 3, PLAIN, 1 },      /* Panic, return to the safe state: AA, 55 */
    { 0x4C, 3, PLAIN, 0 },      /* Echo Single Byte: Di, Do */
    { 0x4E, 2, PLAIN, 0 },      /* Delay, us */
    { 0x4F, 3, PLAIN, 0 },      /* Delay, 0.1 ms */
    { 0x50, 3, PLAIN, 1 },      /* Soft reset: AA, 55 */
    { 0x51, 4, COUNT, 1 },      /* Firmware Version String: AA, 55, No, ... */
};

void u48_guard_reset(U48Guard *g)
{
    unsigned long long allowed = g->allowed;
    memset(g, 0, sizeof *g);
    g->allowed = allowed;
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
            if (harmless[i].then == CALL && !g->ready) break;
            g->refused = 0;
            g->op = byte;
            g->taken = 1;
            g->left = harmless[i].strobes - 1u;
            return 1;
        }
        g->blocked = byte;
        return 0;
    }
    for (i = 0; harmless[i].op != g->op; i++) ;
    /* a wrong confirmation byte ends the command early: the next would be
       an opcode */
    if (harmless[i].confirm && g->taken <= 2 && byte != (g->taken == 1 ? 0xAA : 0x55)) return 0;
    if (g->op == 0x39 && g->taken >= harmless[i].strobes) {    /* its data */
        g->fingerprint = (g->fingerprint ^ byte) * FNV_PRIME;
        if (g->left == 1) {
            g->writes_done++;
            g->entry = g->address;
            g->ready = g->allowed != 0 && g->fingerprint == g->allowed;
        }
    }
    g->last[g->taken & 3] = byte;
    g->taken++;
    g->left--;
    if (g->taken == harmless[i].strobes) {
        if (harmless[i].then == WORDS) g->left = 2 * (byte + 1u);
        if (harmless[i].then == COUNT) g->want_count = 1;
        if (harmless[i].then == CALL) {
            g->left = 1;
            if ((g->last[3] | (u32)g->last[0] << 8) != g->entry) {
                g->blocked = g->op;
                return 0;
            }
        }
        if (harmless[i].then == ARRAY || harmless[i].then == BYTE1) {
            int array = harmless[i].then == ARRAY;  /* address at 3, 4 or 1, 2 */
            g->address = array ? g->last[3] | (u32)g->last[0] << 8 : g->last[1] | (u32)g->last[2] << 8;
            g->length = array ? (g->last[1] | (u32)g->last[2] << 8) + 1u : 1u;
            g->memory_ops++;
            if (g->op == 0x39 || g->op == 0x42) g->ready = 0;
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
    /* second generation up to 3Dh: not the resume types, nor the test
       vectors (a failed test stops them midway) */
    if (!g->lost && u48_is_hardware_tt(tt) && tt >= TT_GEN2_FIRST && tt <= 0x3D && tt != 0x2D && tt != 0x34
        && follow(next, tt, x))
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
