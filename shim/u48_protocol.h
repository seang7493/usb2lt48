/*
 * u48_protocol.h - constants of the USB2LT48 protocol (shim spec, section 4).
 */
#ifndef U48_PROTOCOL_H
#define U48_PROTOCOL_H

typedef unsigned char  u8;
typedef unsigned short u16;
#ifdef _WIN32
typedef unsigned long  u32;
#else
typedef unsigned int   u32;         /* 32 bits, as on Windows: the core relies on it */
#endif

/* ReturnCode values (section 4.6) */
#define RC_SUCCESS          0x00
#define RC_ASSERT_FAILED    0x01
#define RC_BAD_OPCODE       0x02
#define RC_BAD_PARAMETER    0x03
#define RC_BAD_PACKING      0x04
#define RC_BUSY_TIMEOUT     0x05
#define RC_BAD_MODE         0x06
#define RC_NO_DRIVER_BOARD  0x07
#define RC_LT48_UNPOWERED   0x08
#define RC_EXTENSION_CORRUPT 0x09
#define RC_LT48_RESET_FAILED 0x0A
#define RC_SEQUENCE_ERROR   0x0B

/* Configuration opcodes 0011afff (section 4.5) */
#define OP_CONFIG           0x30
#define OPT_HIGH_WORD       0       /* HighOrderWordForNext */
#define OPT_CHANGE_MODE     1       /* ChangeOperatingMode */
#define OPT_BUSY_TIMEOUT    2       /* BusyDurationTimeout */
#define OPT_IGNORE_BITS     3       /* AssertionCheckIgnoreBits */
#define OPT_CHECK_PERIOD    4       /* AssertionCheckPeriod */
#define OPT_CHECK_COUNTER   5       /* AssertionCheckCounter */
#define OPT_LOOPBACK_BUSY   6       /* LoopbackBusyDuration */
#define ABORT_BIT           0x08    /* the opcode "a" bit of every USB2LT48 opcode */

/* ChangeOperatingMode flags (section 4.4.1) */
#define MODE_USB2LT48       0x0001
#define MODE_DRIVER_POWER   0x0002
#define MODE_LOOPBACK       0x0004
#define MODE_RECOVERY_RESYNC 0x0008
#define MODE_CHECK_EXTENSION 0x0010
#define MODE_LT48_RESET     0x0020  /* with MODE_USB2LT48 | MODE_DRIVER_POWER */

/* Data transfer opcodes: cc nn a rrr */
#define CC_NOT_COMMAND      0x40    /* all bytes with nCommand high */
#define CC_ONE_COMMAND      0x80    /* the first byte is a command byte */
#define CC_ALL_COMMAND      0xC0
#define NN_NONE             0x00
#define NN_LOW              0x10    /* least significant nibble */
#define NN_HIGH             0x20
#define NN_BOTH             0x30
#define RS_FINAL_SKIP       0
#define RS_FINAL_WAIT       1
#define RS_FINAL_TEST       2
#define RS_FINAL_READ       3
#define RS_OVERLAPPED_SKIP  4
#define RS_OVERLAPPED_WAIT  5
#define RS_ARRAY_TEST       6
#define RS_ARRAY_READ       7

#define MAX_IN_BYTES        254     /* per data transfer reply */
#define MAX_STROBES         255     /* StrobeCount is one byte */
#define MAX_OUT_BYTES       254     /* PacketLength is one byte and counts StrobeCount */

/* Largest number of InBytes of a schedule with s strobes (section 4.7.2) */
int u48_max_in_bytes(int schedule, int strobes);

#endif
