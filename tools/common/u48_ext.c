/*
 * u48_ext.c - reading and loading the USB2LT48 firmware extension (see
 * u48_ext.h).
 */
#include "u48_ext.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XRAM_CHUNK 1024                 /* bytes per XRAM request */

static const BYTE stock_hook[U48_EXT_HOOK_LEN] = { 0xD3, 0x22 };   /* SETB C / RET */
static const BYTE stock_main_hook[1] = { 0x22 };                    /* RET */

static void say(char *why, int why_size, const char *format, ...)
{
    va_list ap;
    if (!why || why_size <= 0) return;
    va_start(ap, format);
    _vsnprintf(why, (size_t)why_size, format, ap);
    va_end(ap);
    why[why_size - 1] = 0;
}

static int allowed_address(unsigned a)
{
    return (a >= U48_EXT_VERSION_ADDR && a < U48_EXT_VERSION_ADDR + U48_EXT_VERSION_LEN)
        || (a >= U48_EXT_HOOK_ADDR && a < U48_EXT_HOOK_ADDR + U48_EXT_HOOK_LEN)
        || (a >= U48_EXT_HOOK_LJMP_ADDR && a < U48_EXT_HOOK_LJMP_ADDR + U48_EXT_HOOK_LJMP_LEN)
        || (a >= U48_EXT_MAIN_HOOK_ADDR && a < U48_EXT_MAIN_HOOK_ADDR + U48_EXT_MAIN_HOOK_LEN)
        || (a >= U48_EXT_CODE_START && a <= U48_EXT_CODE_END);
}

static int hex_value(const char *s, int digits, unsigned *v)
{
    unsigned r = 0;
    int i;
    for (i = 0; i < digits; i++) {
        char c = s[i];
        r <<= 4;
        if (c >= '0' && c <= '9') r |= (unsigned)(c - '0');
        else if (c >= 'A' && c <= 'F') r |= (unsigned)(c - 'A' + 10);
        else if (c >= 'a' && c <= 'f') r |= (unsigned)(c - 'a' + 10);
        else return 0;
    }
    *v = r;
    return 1;
}

/* Only data records (00) and the end record (01) are expected; every byte
   must fall in an area the extension may use. */
int u48_ext_parse(U48Extension *e, const char *text, const char *name, char *why, int why_size)
{
    const char *p = text;
    int line_no = 0, ended = 0;
    unsigned a;

    memset(e, 0, sizeof *e);
    while (*p && !ended) {
        unsigned count, addr, type, value, sum, i;
        const char *line = p;
        size_t len;
        while (*p && *p != '\n') p++;
        len = (size_t)(p - line);
        if (*p) p++;
        line_no++;
        while (len && (*line == ' ' || *line == '\t')) line++, len--;
        while (len && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) len--;
        if (!len) continue;
        if (line[0] != ':' || len < 11
            || !hex_value(line + 1, 2, &count) || !hex_value(line + 3, 4, &addr)
            || !hex_value(line + 7, 2, &type)) {
            say(why, why_size, "%s line %d: not an Intel HEX record", name, line_no);
            return 0;
        }
        if (len < 11 + 2 * (size_t)count) {
            say(why, why_size, "%s line %d: record too short", name, line_no);
            return 0;
        }
        sum = count + (addr >> 8) + (addr & 0xFF) + type;
        for (i = 0; i <= count; i++) {          /* data bytes, then the checksum */
            if (!hex_value(line + 9 + 2 * i, 2, &value)) {
                say(why, why_size, "%s line %d: not a hex digit", name, line_no);
                return 0;
            }
            sum += value;
            if (i < count && type == 0) {
                a = addr + i;
                if (a >= U48_EXT_RAM_SIZE || !allowed_address(a)) {
                    say(why, why_size, "%s line %d: byte at %04Xh is outside the areas the extension may use "
                        "(%04Xh-%04Xh version, %04Xh-%04Xh, %04Xh-%04Xh and %04Xh-%04Xh hooks, %04Xh-%04Xh code)",
                        name, line_no, a, U48_EXT_VERSION_ADDR, U48_EXT_VERSION_ADDR + U48_EXT_VERSION_LEN - 1,
                        U48_EXT_HOOK_LJMP_ADDR, U48_EXT_HOOK_LJMP_ADDR + U48_EXT_HOOK_LJMP_LEN - 1,
                        U48_EXT_HOOK_ADDR, U48_EXT_HOOK_ADDR + U48_EXT_HOOK_LEN - 1,
                        U48_EXT_MAIN_HOOK_ADDR, U48_EXT_MAIN_HOOK_ADDR + U48_EXT_MAIN_HOOK_LEN - 1,
                        U48_EXT_CODE_START, U48_EXT_CODE_END);
                    return 0;
                }
                e->image[a] = (BYTE)value;
                e->present[a] = 1;
            }
        }
        if ((sum & 0xFF) != 0) {
            say(why, why_size, "%s line %d: checksum error", name, line_no);
            return 0;
        }
        if (type == 1) ended = 1;
        else if (type != 0) {
            say(why, why_size, "%s line %d: unexpected record type %02X", name, line_no, type);
            return 0;
        }
    }

    /* The version block, the opcode hook and its LJMP must be there. */
    for (a = U48_EXT_VERSION_ADDR; a < U48_EXT_VERSION_ADDR + U48_EXT_VERSION_LEN; a++)
        if (!e->present[a]) {
            say(why, why_size, "%s: the version block (%04Xh-%04Xh) is missing", name,
                U48_EXT_VERSION_ADDR, U48_EXT_VERSION_ADDR + U48_EXT_VERSION_LEN - 1);
            return 0;
        }
    for (a = U48_EXT_HOOK_ADDR; a < U48_EXT_HOOK_ADDR + U48_EXT_HOOK_LEN; a++)
        if (!e->present[a]) {
            say(why, why_size, "%s: the opcode hook (%04Xh-%04Xh) is missing", name,
                U48_EXT_HOOK_ADDR, U48_EXT_HOOK_ADDR + U48_EXT_HOOK_LEN - 1);
            return 0;
        }
    for (a = U48_EXT_HOOK_LJMP_ADDR; a < U48_EXT_HOOK_LJMP_ADDR + U48_EXT_HOOK_LJMP_LEN; a++)
        if (!e->present[a]) {
            say(why, why_size, "%s: the opcode hook's LJMP (%04Xh-%04Xh) is missing (an extension "
                "older than 0.15?)", name,
                U48_EXT_HOOK_LJMP_ADDR, U48_EXT_HOOK_LJMP_ADDR + U48_EXT_HOOK_LJMP_LEN - 1);
            return 0;
        }
    if ((BYTE)(e->image[U48_EXT_VERSION_ADDR] ^ 0xA5) != e->image[U48_EXT_VERSION_ADDR + 2]) {
        say(why, why_size, "%s: the version check byte is wrong", name);
        return 0;
    }
    e->version = e->image[U48_EXT_VERSION_ADDR] | (e->image[U48_EXT_VERSION_ADDR + 1] << 8);
    for (a = U48_EXT_CODE_END; a > U48_EXT_CODE_START && !e->present[a]; a--)
        ;
    e->crc_addr = (WORD)(a - 1);
    return 1;
}

int u48_ext_read_file(U48Extension *e, const char *path, char *why, int why_size)
{
    FILE *f = fopen(path, "rb");
    char *text;
    long size;
    int ok;
    if (!f) {
        say(why, why_size, "Cannot open %s", path);
        return 0;
    }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || size > 1000000 || !(text = malloc((size_t)size + 1))) {
        fclose(f);
        say(why, why_size, "%s: cannot read it", path);
        return 0;
    }
    size = (long)fread(text, 1, (size_t)size, f);
    fclose(f);
    text[size] = 0;
    ok = u48_ext_parse(e, text, path, why, why_size);
    free(text);
    return ok;
}

int u48_ext_loaded(HANDLE h, unsigned *version)
{
    BYTE v[U48_EXT_VERSION_LEN], hook[U48_EXT_HOOK_LEN];
    if (!usb2lpt_xram_read(h, U48_EXT_VERSION_ADDR, v, sizeof v)
        || !usb2lpt_xram_read(h, U48_EXT_HOOK_ADDR, hook, sizeof hook))
        return 0;
    *version = v[0] | (v[1] << 8);
    return (BYTE)(v[0] ^ 0xA5) == v[2] && memcmp(hook, stock_hook, U48_EXT_HOOK_LEN) != 0;
}

int u48_ext_matches(HANDLE h, const U48Extension *e)
{
    BYTE v[U48_EXT_VERSION_LEN], crc[2];
    unsigned version;
    if (!u48_ext_loaded(h, &version)
        || !usb2lpt_xram_read(h, U48_EXT_VERSION_ADDR, v, sizeof v)
        || !usb2lpt_xram_read(h, e->crc_addr, crc, sizeof crc))
        return 0;
    return memcmp(v, e->image + U48_EXT_VERSION_ADDR, sizeof v) == 0
        && memcmp(crc, e->image + e->crc_addr, sizeof crc) == 0;
}

/* A program that ended with packets in flight can leave replies queued in
   the FX2, and a reply that comes too late joins them: so the queue is
   drained before each try. (Retrying without draining only moves the stale
   replies on to whatever is sent next.) */
int u48_ext_leave_mode(HANDLE h, int *thrown)
{
    static const BYTE leave[] = { 0x31, 0xF0, 0x08, 0x00 };
    int attempt;
    if (thrown) *thrown = 0;
    for (attempt = 0; attempt < 3; attempt++) {
        BYTE reply[USB2LPT_MAX_PACKET];
        DWORD got = 0;
        int n = usb2lpt_drain(h);
        if (thrown) *thrown += n;
        if (usb2lpt_transact(h, leave, sizeof leave, reply, &got, 1000) == 1
            && got == 2 && reply[0] == 0x00 && reply[1] == 0xF0)
            return 1;
    }
    return 0;
}

int u48_ext_unhook(HANDLE h)
{
    return usb2lpt_xram_write(h, U48_EXT_HOOK_ADDR, stock_hook, U48_EXT_HOOK_LEN)
        && usb2lpt_xram_write(h, U48_EXT_MAIN_HOOK_ADDR, stock_main_hook, sizeof stock_main_hook);
}

/* Writes every present byte in [from, to] in runs of consecutive bytes. */
static int write_area(HANDLE h, const U48Extension *e, unsigned from, unsigned to)
{
    unsigned a = from;
    while (a <= to) {
        unsigned start;
        while (a <= to && !e->present[a]) a++;
        if (a > to) break;
        start = a;
        while (a <= to && e->present[a] && a - start < XRAM_CHUNK) a++;
        if (!usb2lpt_xram_write(h, (WORD)start, e->image + start, a - start)) return 0;
    }
    return 1;
}

static int verify(HANDLE h, const U48Extension *e, char *why, int why_size)
{
    static BYTE readback[U48_EXT_RAM_SIZE];
    unsigned a, i, errors = 0, first = 0;
    for (a = 0; a < U48_EXT_RAM_SIZE; a += XRAM_CHUNK) {
        for (i = a; i < a + XRAM_CHUNK && !e->present[i]; i++)
            ;
        if (i == a + XRAM_CHUNK) continue;              /* nothing of ours in this chunk */
        if (!usb2lpt_xram_read(h, (WORD)a, readback + a, XRAM_CHUNK)) {
            say(why, why_size, "Reading the adapter's RAM back failed (Win32 error %lu)",
                (unsigned long)GetLastError());
            return 0;
        }
    }
    for (a = 0; a < U48_EXT_RAM_SIZE; a++)
        if (e->present[a] && readback[a] != e->image[a]) {
            if (!errors) first = a;
            errors++;
        }
    if (errors) {
        say(why, why_size, "Verify failed: %u byte(s) differ, the first at %04Xh (wrote %02X, read back %02X)",
            errors, first, e->image[first], readback[first]);
        return 0;
    }
    return 1;
}

int u48_ext_load(HANDLE h, const U48Extension *e, char *why, int why_size)
{
    unsigned version = 0;
    /* A loaded extension may be powering the Driver Board: make it leave
       USB2LT48_MODE first (from 0.3 on, "leave" with RECOVERY_RESYNC is
       accepted whatever the a bit). */
    if (u48_ext_loaded(h, &version) && version >= 0x0003 && !u48_ext_leave_mode(h, NULL)) {
        say(why, why_size, "The loaded extension (version %u.%u) did not leave USB2LT48_MODE. "
            "Unplug the adapter (this also switches the Driver Board off) and try again.",
            version >> 8, version & 0xFF);
        return 0;
    }
    /* Unhook, so the firmware never runs code being overwritten. */
    if (!u48_ext_unhook(h)) {
        say(why, why_size, "Restoring the stock hooks failed (Win32 error %lu)", (unsigned long)GetLastError());
        return 0;
    }
    if (!write_area(h, e, U48_EXT_CODE_START, U48_EXT_CODE_END)
        || !write_area(h, e, U48_EXT_VERSION_ADDR, U48_EXT_VERSION_ADDR + U48_EXT_VERSION_LEN - 1)
        || !write_area(h, e, U48_EXT_HOOK_LJMP_ADDR, U48_EXT_HOOK_LJMP_ADDR + U48_EXT_HOOK_LJMP_LEN - 1)
        || !write_area(h, e, U48_EXT_MAIN_HOOK_ADDR, U48_EXT_MAIN_HOOK_ADDR + U48_EXT_MAIN_HOOK_LEN - 1)
        || !write_area(h, e, U48_EXT_HOOK_ADDR, U48_EXT_HOOK_ADDR + U48_EXT_HOOK_LEN - 1)) {   /* last */
        say(why, why_size, "Writing the adapter's RAM failed (Win32 error %lu)", (unsigned long)GetLastError());
        return 0;
    }
    if (!verify(h, e, why, why_size)) return 0;
    if (!u48_ext_loaded(h, &version)) {
        say(why, why_size, "The extension does not show as loaded after writing it");
        return 0;
    }
    return 1;
}
