/*
 * u48_ext.h - the USB2LT48 firmware extension: reading its image from
 * Intel HEX text and loading it into a USB2LPT 1.7 (FX2) adapter.
 *
 * Shared by usb2lt48_load and the shim DLL, and on Linux by
 * tools/linux/usb2lt48_load.c. Memory layout as in
 * firmware/usb2lpt_stock.inc; the load order and the "loaded" test follow
 * section 2 of the shim spec ("Extension version"). Errors are returned as
 * text in a caller's buffer; nothing is printed.
 */
#ifndef U48_EXT_H
#define U48_EXT_H

#ifdef _WIN32
#include "usb2lpt_dev.h"
#else
#include "usb2lpt_dev_linux.h"          /* tools/linux: the same calls through libusb */
#endif

#define U48_EXT_RAM_SIZE    0x4000      /* the FX2's 16 KB of program/data RAM */
#define U48_EXT_VERSION_ADDR 0x0008     /* WORD version (little-endian), check byte */
#define U48_EXT_VERSION_LEN 3
#define U48_EXT_HOOK_ADDR   0x002F      /* opcode hook: 2-byte stub, AJMP to the LJMP below */
#define U48_EXT_HOOK_LEN    2
#define U48_EXT_HOOK_LJMP_ADDR 0x0026   /* LJMP on_opcode (unused tail of a vector slot) */
#define U48_EXT_HOOK_LJMP_LEN 3
#define U48_EXT_MAIN_HOOK_ADDR 0x0036   /* main-loop hook: RET, 0037h..0038h unused: LJMP */
#define U48_EXT_MAIN_HOOK_LEN 3
#define U48_EXT_CODE_START  0x2800      /* code area above the stock firmware (ends 1DE4h) */
#define U48_EXT_CODE_END    0x3FFF

typedef struct {
    BYTE image[U48_EXT_RAM_SIZE];
    BYTE present[U48_EXT_RAM_SIZE];     /* 1 where the HEX text gives a byte */
    unsigned version;                   /* from the version block */
    WORD crc_addr;                      /* the stored CRC: the last two bytes of the code */
} U48Extension;

/* Reads Intel HEX text (a whole file in memory, NUL-terminated). name is
   used in messages. Returns 1, or 0 with the reason in why. */
int u48_ext_parse(U48Extension *e, const char *text, const char *name, char *why, int why_size);

/* The same from a file. */
int u48_ext_read_file(U48Extension *e, const char *path, char *why, int why_size);

/* Returns 1 if an extension is hooked in (version check byte right and the
   opcode hook patched), with *version set; 0 if not or if reading failed. */
int u48_ext_loaded(HANDLE h, unsigned *version);

/* Returns 1 if the extension in the adapter is this one: hooked in, same
   version block and same stored CRC. (Whether it is intact is for
   CHECK_EXTENSION to say.) */
int u48_ext_matches(HANDLE h, const U48Extension *e);

/* Sends ChangeOperatingMode "leave" with RECOVERY_RESYNC (draining stale
   replies first, up to three tries). Returns 1 on SUCCESS. *thrown (may be
   NULL) gets the number of stale replies thrown away. */
int u48_ext_leave_mode(HANDLE h, int *thrown);

/* Puts the stock hooks back: the firmware no longer calls the extension. */
int u48_ext_unhook(HANDLE h);

/* Loads e: a loaded extension (0.3 or later) first leaves USB2LT48_MODE and
   is unhooked; then the code, the version block, the opcode hook's LJMP,
   the main-loop hook and last the opcode hook are written, and everything
   is read back. Returns 1,
   or 0 with the reason in why. */
int u48_ext_load(HANDLE h, const U48Extension *e, char *why, int why_size);

/* ---- The stock firmware in RAM against its copy in the boot EEPROM ------------
   The FX2 boots the stock firmware from the EEPROM (Cypress "C2" image:
   an 8-byte header, then records of length, address and data). RAM that
   no longer matches the EEPROM means a damaged stock firmware (e.g. after
   a brown-out that did not reset the FX2); only unplugging the adapter
   restores it. Bytes the stock firmware or the extension change while
   running are skipped (u48_ext.c). */

typedef struct {
    BYTE image[U48_EXT_RAM_SIZE];
    BYTE present[U48_EXT_RAM_SIZE];     /* 1 where the EEPROM image gives a byte */
    unsigned bytes;                     /* bytes given for 0000h..3FFFh */
} U48StockImage;

/* Reads the boot image from the EEPROM. Returns 1, or 0 with the reason in
   why. */
int u48_stock_read_eeprom(HANDLE h, U48StockImage *s, char *why, int why_size);

/* Compares the adapter's RAM with s. known_build: the fingerprint matched
   (USB2LPT2 of 2011-09-22), so the bytes that build changes while running
   are known and skipped; otherwise only the hooks are skipped and a
   difference may be harmless. Returns 1 if equal; 0 if not, with the count
   in *differences and a description in why; -1 if reading the RAM failed. */
int u48_stock_compare(HANDLE h, const U48StockImage *s, int known_build,
                      unsigned *differences, char *why, int why_size);

#endif
