/*
 * u48_selftest.h - the extension's protocol self-test: packets and the
 * replies they must get. Data only, plain C, so the Windows loader
 * (tools/usb2lt48_load) and the Linux test (tools/linux/usb2lt48_selftest.c)
 * use the same table.
 *
 * Every packet produces a reply, so a missing reply means a fault. Expected
 * replies are for extension version 0.27. The pin mode is only entered with
 * the Driver Board unpowered: nothing reaches the LT48.
 * The timed tests check the simulated Busy and BUSY_TIMEOUT against the PC's
 * clock; their upper limits allow for the USB round trip.
 * The extension's variables survive reloading it, so the first packet
 * brings it to a known state whatever it was doing: ChangeOperatingMode
 * "leave" with RECOVERY_RESYNC is accepted with any opcode "a" bit and
 * SequenceNumber. In USB2LT48_MODE the numbers count up from the request
 * that enters it, and start again at 0 after every error. The tests end
 * outside the mode.
 */
#ifndef U48_SELFTEST_H
#define U48_SELFTEST_H

#include <string.h>

#define U48_SELFTEST_MAX_PACKET 512

typedef struct {
    const char *what;
    unsigned char out[16];
    unsigned outlen;
    unsigned char expect[16];
    unsigned expectlen;
    int last_byte_any;              /* 1: the last reply byte is a port value, any is fine */
    int full_packet;                /* 1: ignore out/expect, use u48_selftest_full_packet() */
    unsigned min_ms, max_ms;        /* if max_ms: the reply must take this long */
} U48SelfTestCase;

/* Fields left out at the end of a row are 0 on purpose. */
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
static const U48SelfTestCase u48_selftest_cases[] = {
    { "ChangeOperatingMode leave + RECOVERY_RESYNC", { 0x31, 0x00, 0x08, 0x00 }, 4, { 0x00, 0x00 }, 2, 0 },
    { "CHECK_EXTENSION: the code's CRC matches",  { 0x31, 0x50, 0x10, 0x00 }, 4, { 0x00, 0x50 }, 2, 0, 0, 0, 100 },
    { "HighOrderWordForNext",                    { 0x30, 0x01, 0x00, 0x00 }, 4, { 0x00, 0x01 }, 2, 0 },
    { "special function skipped, then config",   { 0x21, 0x55, 0x30, 0x02, 0x00, 0x00 }, 6, { 0x00, 0x02 }, 2, 0 },
    { "undefined config opcode -> BAD_OPCODE",   { 0x37, 0x03, 0x00, 0x00 }, 4, { 0x02, 0x03 }, 2, 0 },
    { "config outside the mode -> BAD_MODE, rest discarded",
                                                 { 0x32, 0x04, 0x00, 0x00, 0x30, 0x05, 0x00, 0x00 }, 8, { 0x06, 0x04 }, 2, 0 },
    { "data transfer outside the mode -> BAD_MODE", { 0x40, 0x06, 0x01, 0x00 }, 4, { 0x06, 0x06, 0x01, 0x00 }, 4, 0 },
    { "ChangeOperatingMode leave (not in mode)", { 0x31, 0x07, 0x00, 0x00 }, 4, { 0x00, 0x07 }, 2, 0 },
    { "stock read mixed in",                     { 0x30, 0x08, 0x00, 0x00, 0x11 }, 5, { 0x00, 0x08, 0x00 }, 3, 1 },
    { "enter on the pins, Driver Board unpowered", { 0x31, 0x09, 0x01, 0x00 }, 4, { 0x00, 0x09 }, 2, 0 },
    { "data transfer -> NO_DRIVER_BOARD, a := 1", { 0x40, 0x0A, 0x01, 0x00 }, 4, { 0x07, 0x0A, 0x01, 0x00 }, 4, 0 },
    { "leave the pins (a = 1)",                  { 0x39, 0x00, 0x00, 0x00 }, 4, { 0x00, 0x00 }, 2, 0 },
    /* In USB2LT48_MODE (loopback) from here on; expected a = 0 */
    { "enter USB2LT48_MODE with LOOPBACK",       { 0x31, 0x0A, 0x05, 0x00 }, 4, { 0x00, 0x0A }, 2, 0 },
    { "set the four configuration values",       { 0x32, 0x0B, 0x20, 0x4E, 0x33, 0x0C, 0xFE, 0xFF,
                                                   0x34, 0x0D, 0x02, 0x00, 0x35, 0x0E, 0x01, 0x00 }, 16,
                                                 { 0x00, 0x0B, 0x00, 0x0C, 0x00, 0x0D, 0x00, 0x0E }, 8, 0 },
    { "AssertionCheckPeriod 0 -> BAD_PARAMETER, a := 1",
                                                 { 0x34, 0x0F, 0x00, 0x00, 0x30, 0x10, 0x00, 0x00 }, 8, { 0x03, 0x0F }, 2, 0 },
    { "stale a = 0 discarded, a = 1 runs",       { 0x32, 0x11, 0x00, 0x00, 0x3A, 0x00, 0x00, 0x00 }, 8, { 0x00, 0x00 }, 2, 0 },
    /* Data transfers in loopback. Opcodes (cc = 01): 48h FinalSkip, no nibbles,
       a = 1; 7Fh ArrayRead and 7Ch OverlappedSkip, a = 1; 72h FinalTest, a = 0. */
    { "FinalSkip, no strobes, no OutBytes",      { 0x48, 0x01, 0x01, 0x00 }, 4, { 0x00, 0x01, 0x01, 0x00 }, 4, 0 },
    { "ArrayRead, 3 strobes: reads back 01 02 03",
                                                 { 0x7F, 0x02, 0x04, 0x03, 0x01, 0x02, 0x03 }, 7,
                                                 { 0x00, 0x02, 0x04, 0x03, 0x01, 0x02, 0x03 }, 7, 0 },
    { "OverlappedSkip, no strobes: last sent byte",
                                                 { 0x7C, 0x03, 0x01, 0x00 }, 4, { 0x00, 0x03, 0x02, 0x00, 0x03 }, 5, 0 },
    { "two ArrayReads filling a reply packet", { 0 }, 0, { 0 }, 0, 0, 1 },
    { "ArrayRead, 255 strobes -> BAD_PACKING, a := 0",
                                                 { 0x7F, 0x06, 0x02, 0xFF, 0x00 }, 5, { 0x04, 0x06, 0x01, 0x00 }, 4, 0 },
    { "FinalTest passes (bit 0 = 1)",            { 0x72, 0x00, 0x02, 0x01, 0x01 }, 5, { 0x00, 0x00, 0x01, 0x01 }, 4, 0 },
    /* 76h ArrayTest, a = 0; period 2, counter 1 (set above): strobes 1 and
       3 tested, the reply byte is the last one tested (version 0.26) */
    { "ArrayTest, 4 strobes: the last test's byte", { 0x76, 0x01, 0x05, 0x04, 0x21, 0x30, 0x43, 0x50 }, 8,
                                                 { 0x00, 0x01, 0x02, 0x04, 0x43 }, 5, 0 },
    { "FinalTest fails: errant byte, a := 1",    { 0x72, 0x02, 0x02, 0x01, 0xFE }, 5,
                                                 { 0x01, 0x02, 0x02, 0x01, 0xFE }, 5, 0 },
    /* Simulated Busy (LoopbackBusyDuration 3Eh, a = 1). 49h FinalWait a = 1,
       41h FinalWait a = 0. BusyDurationTimeout 20000 (x 4 us = 80 ms) first:
       the test above left it at 0. */
    { "Busy 60 ms, FinalWait 5 strobes: 300 ms", { 0x3A, 0x00, 0x20, 0x4E, 0x3E, 0x01, 0x60, 0xEA,
                                                   0x49, 0x02, 0x02, 0x05, 0x00 }, 13,
                                                 { 0x00, 0x00, 0x00, 0x01, 0x00, 0x02, 0x01, 0x05 }, 8, 0, 0, 300, 340 },
    { "Busy never clears: BUSY_TIMEOUT at 100 ms, a := 0",
                                                 { 0x3A, 0x03, 0xA8, 0x61, 0x3E, 0x04, 0xFF, 0xFF,
                                                   0x7F, 0x05, 0x04, 0x03, 0x01, 0x02, 0x03 }, 15,
                                                 { 0x00, 0x03, 0x00, 0x04, 0x05, 0x05, 0x01, 0x01 }, 8, 0, 0, 100, 140 },
    { "still busy: times out before any strobe, a := 1",
                                                 { 0x41, 0x00, 0x01, 0x00 }, 4, { 0x05, 0x00, 0x01, 0x00 }, 4, 0, 0, 100, 140 },
    { "Busy cleared, resume with the 2 strobes left",
                                                 { 0x3E, 0x00, 0x00, 0x00, 0x7F, 0x01, 0x03, 0x02, 0x02, 0x03 }, 10,
                                                 { 0x00, 0x00, 0x00, 0x01, 0x03, 0x02, 0x02, 0x03 }, 8, 0, 0, 0, 40 },
    /* A lost packet (version 0.27): numbers left out, nothing executed */
    { "config, number 02 missing -> SEQUENCE_ERROR, a := 0",
                                                 { 0x3A, 0x03, 0x00, 0x00, 0x3A, 0x04, 0x00, 0x00 }, 8, { 0x0B, 0x03 }, 2, 0 },
    { "data, number 00 missing -> SEQUENCE_ERROR, a := 1",
                                                 { 0x77, 0x01, 0x02, 0x01, 0x55 }, 5, { 0x0B, 0x01, 0x01, 0x00 }, 4, 0 },
    { "RECOVERY_RESYNC with a = 1 re-enters",    { 0x39, 0x14, 0x0D, 0x00 }, 4, { 0x00, 0x14 }, 2, 0 },
    { "leave USB2LT48_MODE (a = 1)",             { 0x39, 0x15, 0x00, 0x00 }, 4, { 0x00, 0x15 }, 2, 0 },
    { "config after leaving -> BAD_MODE",        { 0x32, 0x16, 0x00, 0x00 }, 4, { 0x06, 0x16 }, 2, 0 },
};
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#define U48_SELFTEST_COUNT (sizeof u48_selftest_cases / sizeof u48_selftest_cases[0])

/* ---------------------------------------------------------------------------
 * u48_selftest_full_packet - two ArrayRead operations (a = 1) whose replies
 * fill exactly one packet: at high speed 4 + 254 InBytes, then 4 + 250; at
 * full speed 4 + 28 twice.
 * In: packet = the bulk packet size (512 or 64).
 * Out: the request in out[*outlen], the expected reply in expect[*expectlen]
 * (both buffers U48_SELFTEST_MAX_PACKET bytes).
 * ------------------------------------------------------------------------ */
static void u48_selftest_full_packet(int packet, unsigned char *out, unsigned *outlen,
                                     unsigned char *expect, unsigned *expectlen)
{
    static const unsigned char request[] = { 0x7F, 0x04, 0x02, 0, 0xA5, 0x7F, 0x05, 0x02, 0, 0x5A };
    int first = packet == 512 ? 254 : (packet - 8) / 2, second = packet - 8 - first, i;
    unsigned n = 0;

    memcpy(out, request, sizeof request);
    out[3] = (unsigned char)first;
    out[8] = (unsigned char)second;
    *outlen = sizeof request;
    expect[n++] = 0x00; expect[n++] = 0x04; expect[n++] = (unsigned char)(first + 1); expect[n++] = (unsigned char)first;
    for (i = 0; i < first; i++) expect[n++] = 0xA5;
    expect[n++] = 0x00; expect[n++] = 0x05; expect[n++] = (unsigned char)(second + 1); expect[n++] = (unsigned char)second;
    for (i = 0; i < second; i++) expect[n++] = 0x5A;
    *expectlen = n;
}

#endif
