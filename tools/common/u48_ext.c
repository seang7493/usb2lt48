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
    if (size < 0 || size > 1000000 || (text = malloc((size_t)size + 1)) == NULL) {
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

/* ---- The stock firmware against the EEPROM -------------------------------------- */

#define EEPROM_SIZE      0x4000         /* the largest boot EEPROM the image may use */
#define C2_HEADER_LEN    8              /* C2, VID, PID, DID, configuration byte */
#define C2_LAST_RECORD   0x8000         /* length bit 15: the final record (CPUCS) */

/* Bytes the USB2LPT2 firmware of 2011-09-22 rewrites itself while running
   (found in its source; addresses from that build):
     11CBh..11CCh  PatchW: LCALL target, set before every long EP0 transfer
     11EAh..11EBh  PatchR: the same for reads (also the HID report descriptor)
     1839h 1867h 186Fh 19ADh 19FCh  LED bit addresses (setb/cpl/clr Led),
     1875h 19E0h                    and of Led2: changed at start-up on
                                    revision-2 boards, and by the extension
                                    while it has the pins (v0.20) */
static const WORD stock_volatile[] = {
    0x11CB, 0x11CC, 0x11EA, 0x11EB,
    0x1839, 0x1867, 0x186F, 0x19AD, 0x19FC, 0x1875, 0x19E0
};

/* The hooks the extension (or a loader) patches: 002Fh..0030h (opcode
   hook), 0036h (main-loop hook; 0037h..0038h are not in the image). */
static int is_hook(unsigned a)
{
    return (a >= U48_EXT_HOOK_ADDR && a < U48_EXT_HOOK_ADDR + U48_EXT_HOOK_LEN)
        || a == U48_EXT_MAIN_HOOK_ADDR;
}

static int is_volatile(unsigned a)
{
    unsigned i;
    for (i = 0; i < sizeof stock_volatile / sizeof stock_volatile[0]; i++)
        if (stock_volatile[i] == a) return 1;
    return 0;
}

/* Reads EEPROM bytes [from, from + len) into a buffer kept across calls:
   the image is read in 1 KB chunks, each only once. */
static int eeprom_bytes(HANDLE h, BYTE *eeprom, BYTE *have, unsigned from, unsigned len)
{
    unsigned a;
    if (from + len > EEPROM_SIZE) return 0;
    for (a = from & ~(XRAM_CHUNK - 1); a < from + len; a += XRAM_CHUNK)
        if (!have[a / XRAM_CHUNK]) {
            if (!usb2lpt_eeprom_read(h, (WORD)a, eeprom + a, XRAM_CHUNK)) return 0;
            have[a / XRAM_CHUNK] = 1;
        }
    return 1;
}

int u48_stock_read_eeprom(HANDLE h, U48StockImage *s, char *why, int why_size)
{
    static BYTE eeprom[EEPROM_SIZE];
    BYTE have[EEPROM_SIZE / XRAM_CHUNK];
    unsigned at = C2_HEADER_LEN, records = 0;

    memset(s, 0, sizeof *s);
    memset(have, 0, sizeof have);
    if (!eeprom_bytes(h, eeprom, have, 0, C2_HEADER_LEN)) {
        say(why, why_size, "Reading the boot EEPROM failed (Win32 error %lu)", (unsigned long)GetLastError());
        return 0;
    }
    if (eeprom[0] != 0xC2) {
        say(why, why_size, "The boot EEPROM holds no firmware image (first byte %02Xh, not C2h)", eeprom[0]);
        return 0;
    }
    for (;;) {
        unsigned len, addr, i;
        if (!eeprom_bytes(h, eeprom, have, at, 4)) break;
        len = (eeprom[at] << 8) | eeprom[at + 1];
        addr = (eeprom[at + 2] << 8) | eeprom[at + 3];
        if (len & C2_LAST_RECORD) {             /* releases the CPU from reset: not RAM */
            if (!records) break;
            return 1;
        }
        if (len == 0 || len > 1023 || addr + len > U48_EXT_RAM_SIZE
            || !eeprom_bytes(h, eeprom, have, at + 4, len))
            break;
        for (i = 0; i < len; i++) {
            s->image[addr + i] = eeprom[at + 4 + i];
            s->present[addr + i] = 1;
        }
        s->bytes += len;
        records++;
        at += 4 + len;
    }
    say(why, why_size, "The firmware image in the boot EEPROM could not be read or is malformed "
        "(at EEPROM address %04Xh, after %u record(s))", at, records);
    return 0;
}

int u48_stock_compare(HANDLE h, const U48StockImage *s, int known_build,
                      unsigned *differences, char *why, int why_size)
{
    static BYTE ram[U48_EXT_RAM_SIZE];
    unsigned a, i, first = 0;

    *differences = 0;
    for (a = 0; a < U48_EXT_RAM_SIZE; a += XRAM_CHUNK) {
        for (i = a; i < a + XRAM_CHUNK && !s->present[i]; i++)
            ;
        if (i == a + XRAM_CHUNK) continue;
        if (!usb2lpt_xram_read(h, (WORD)a, ram + a, XRAM_CHUNK)) {
            say(why, why_size, "Reading the adapter's RAM failed (Win32 error %lu)", (unsigned long)GetLastError());
            return -1;
        }
    }
    for (a = 0; a < U48_EXT_RAM_SIZE; a++) {
        if (!s->present[a] || is_hook(a) || (known_build && is_volatile(a))) continue;
        if (ram[a] != s->image[a]) {
            if (!*differences) first = a;
            ++*differences;
        }
    }
    if (*differences) {
        say(why, why_size, "%u byte(s) of the stock firmware in RAM differ from the boot EEPROM, "
            "the first at %04Xh (RAM %02X, EEPROM %02X)", *differences, first, ram[first], s->image[first]);
        return 0;
    }
    return 1;
}

int u48_ext_load(HANDLE h, const U48Extension *e, char *why, int why_size)
{
    unsigned version = 0;
    /* A loaded extension may be powering the Driver Board: make it leave
       USB2LT48_MODE first (from 0.3 on, "leave" with RECOVERY_RESYNC is
       accepted whatever the opcode "a" bit). */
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
