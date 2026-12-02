/*
 * u48_capture.c - the capture file in pcapng (see u48_capture.h for the
 * record format). Plain pcapng blocks written with stdio: a Section Header
 * Block, two Interface Description Blocks, then one Enhanced Packet Block
 * per record, flushed at once so a crash loses nothing.
 */
#include "u48_capture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINKTYPE_USER0      147
#define LINKTYPE_USBPCAP    249
#define BLOCK_SHB           0x0A0D0D0Au
#define BLOCK_IDB           0x00000001u
#define BLOCK_EPB           0x00000006u
#define BYTE_ORDER_MAGIC    0x1A2B3C4Du
#define OPT_END             0
#define OPT_COMMENT         1
#define OPT_SHB_OS          3
#define OPT_SHB_USERAPPL    4
#define OPT_IF_NAME         2
#define OPT_IF_DESCRIPTION  3
#define RECORD_VERSION      1
#define USBPCAP_HEADER      27
#define URB_FUNCTION_BULK   0x0009
#define USBPCAP_BULK        3
#define EP_OUT              0x02
#define EP_IN               0x86
#define MAX_RECORD          (2 * 65536 + 4096)

static FILE *file;
static int tried;
static CRITICAL_SECTION cap_lock;
static int lock_ready;
static DWORD next_call;
static unsigned __int64 base_us;        /* Unix time of qpc_base, microseconds */
static LARGE_INTEGER qpc_base, qpc_freq;
static unsigned __int64 irp_id;

static unsigned char *rec;              /* the record being built */
static DWORD rec_len;

/* ---- Low-level output ----------------------------------------------------------- */
static void put_bytes(unsigned char *b, DWORD *at, const void *p, DWORD n)
{
    memcpy(b + *at, p, n);
    *at += n;
}

static void put32(unsigned char *b, DWORD *at, DWORD v)
{
    b[*at] = (unsigned char)v;
    b[*at + 1] = (unsigned char)(v >> 8);
    b[*at + 2] = (unsigned char)(v >> 16);
    b[*at + 3] = (unsigned char)(v >> 24);
    *at += 4;
}

static void put16(unsigned char *b, DWORD *at, unsigned v)
{
    b[*at] = (unsigned char)v;
    b[*at + 1] = (unsigned char)(v >> 8);
    *at += 2;
}

static void pad4(unsigned char *b, DWORD *at)
{
    while (*at & 3) b[(*at)++] = 0;
}

/* An option: code, length, value padded to 4 bytes */
static void put_option(unsigned char *b, DWORD *at, unsigned code, const void *p, DWORD n)
{
    put16(b, at, code);
    put16(b, at, (unsigned)n);
    put_bytes(b, at, p, n);
    pad4(b, at);
}

static void put_option_text(unsigned char *b, DWORD *at, unsigned code, const char *text)
{
    put_option(b, at, code, text, (DWORD)strlen(text));
}

/* Writes a block: type, total length, body (already padded), total length */
static void write_block(DWORD type, const unsigned char *body, DWORD len)
{
    unsigned char head[8], tail[4];
    DWORD at = 0, total = len + 12;
    put32(head, &at, type);
    put32(head, &at, total);
    at = 0;
    put32(tail, &at, total);
    fwrite(head, 1, 8, file);
    fwrite(body, 1, len, file);
    fwrite(tail, 1, 4, file);
}

static unsigned __int64 now_us(void)
{
    LARGE_INTEGER q;
    unsigned __int64 d;
    QueryPerformanceCounter(&q);
    d = (unsigned __int64)(q.QuadPart - qpc_base.QuadPart);
    return base_us + d / (unsigned __int64)qpc_freq.QuadPart * 1000000u
         + d % (unsigned __int64)qpc_freq.QuadPart * 1000000u / (unsigned __int64)qpc_freq.QuadPart;
}

/* An Enhanced Packet Block on an interface */
static void write_packet(DWORD iface, const void *data, DWORD len)
{
    static unsigned char body[MAX_RECORD + 64];
    unsigned __int64 t = now_us();
    DWORD at = 0;
    put32(body, &at, iface);
    put32(body, &at, (DWORD)(t >> 32));
    put32(body, &at, (DWORD)t);
    put32(body, &at, len);
    put32(body, &at, len);
    put_bytes(body, &at, data, len);
    pad4(body, &at);
    write_block(BLOCK_EPB, body, at);
    fflush(file);
}

static void write_interface(unsigned linktype, const char *name, const char *description)
{
    unsigned char body[256];
    DWORD at = 0;
    put16(body, &at, linktype);
    put16(body, &at, 0);
    put32(body, &at, 0);                /* snap length: none */
    put_option_text(body, &at, OPT_IF_NAME, name);
    put_option_text(body, &at, OPT_IF_DESCRIPTION, description);
    put_option(body, &at, OPT_END, NULL, 0);
    write_block(BLOCK_IDB, body, at);
}

/* ---- Opening and closing --------------------------------------------------------- */
int u48_capture_init(const char *mode)
{
    char path[MAX_PATH], exe[MAX_PATH], text[MAX_PATH + 100];
    unsigned char body[1024];
    DWORD at = 0;
    FILETIME ft;
    OSVERSIONINFOA os;
    if (tried) return file != NULL;
    tried = 1;
    if (!GetEnvironmentVariableA("USB2LT48_CAPTURE", path, sizeof path) || !path[0]) return 0;
    file = fopen(path, "ab");           /* each process adds a section */
    if (!file) return 0;
    InitializeCriticalSection(&cap_lock);
    lock_ready = 1;
    rec = malloc(MAX_RECORD);
    if (!rec) {
        fclose(file);
        file = NULL;
        return 0;
    }
    QueryPerformanceFrequency(&qpc_freq);
    QueryPerformanceCounter(&qpc_base);
    GetSystemTimeAsFileTime(&ft);
    base_us = ((((unsigned __int64)ft.dwHighDateTime << 32) | ft.dwLowDateTime)
               - 116444736000000000u) / 10u;    /* 100 ns since 1601 -> us since 1970 */

    put32(body, &at, BYTE_ORDER_MAGIC);
    put16(body, &at, 1);                /* pcapng 1.0 */
    put16(body, &at, 0);
    put32(body, &at, 0xFFFFFFFFu);      /* section length not known */
    put32(body, &at, 0xFFFFFFFFu);
    {
        /* RtlGetVersion tells the truth; GetVersionEx says 6.2 on Windows
           8.1 and later to programs without a manifest naming them */
        typedef LONG (WINAPI *RtlGetVersionFn)(OSVERSIONINFOW *);
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        RtlGetVersionFn rtl_get_version = ntdll ? (RtlGetVersionFn)GetProcAddress(ntdll, "RtlGetVersion") : NULL;
        OSVERSIONINFOW wos;
        int got = 0;
        memset(&wos, 0, sizeof wos);
        wos.dwOSVersionInfoSize = sizeof wos;
        if (rtl_get_version && rtl_get_version(&wos) == 0) {
            os.dwMajorVersion = wos.dwMajorVersion;
            os.dwMinorVersion = wos.dwMinorVersion;
            os.dwBuildNumber = wos.dwBuildNumber;
            if (!WideCharToMultiByte(CP_ACP, 0, wos.szCSDVersion, -1, os.szCSDVersion,
                                     sizeof os.szCSDVersion, NULL, NULL))
                os.szCSDVersion[0] = 0;
            got = 1;
        } else {
            memset(&os, 0, sizeof os);
            os.dwOSVersionInfoSize = sizeof os;
#pragma warning(suppress: 4996)         /* GetVersionEx: deprecated, but on XP */
            got = GetVersionExA(&os);
        }
        if (got) {
            _snprintf(text, sizeof text, "Windows %lu.%lu build %lu %s", (unsigned long)os.dwMajorVersion,
                      (unsigned long)os.dwMinorVersion, (unsigned long)os.dwBuildNumber, os.szCSDVersion);
            text[sizeof text - 1] = 0;
            put_option_text(body, &at, OPT_SHB_OS, text);
        }
    }
    if (!GetModuleFileNameA(NULL, exe, sizeof exe)) strcpy(exe, "?");
    _snprintf(text, sizeof text, "USB2LT48 shim (%s) in %s", mode, exe);
    text[sizeof text - 1] = 0;
    put_option_text(body, &at, OPT_SHB_USERAPPL, text);
    put_option(body, &at, OPT_END, NULL, 0);
    write_block(BLOCK_SHB, body, at);
    write_interface(LINKTYPE_USER0, "usb2lt48-driver-if",
                    "USB2LT48 shim: the driver interface (calls of the application)");
    write_interface(LINKTYPE_USBPCAP, "usb2lt48-usb", "USB2LT48 shim: packets to and from the USB2LPT adapter");
    fflush(file);
    return 1;
}

int u48_capture_on(void)
{
    return file != NULL;
}

void u48_capture_close(void)
{
    if (!file) return;
    EnterCriticalSection(&cap_lock);
    fclose(file);
    file = NULL;
    LeaveCriticalSection(&cap_lock);
}

DWORD u48_capture_call(void)
{
    DWORD call;
    if (!file) return 0;
    EnterCriticalSection(&cap_lock);
    call = ++next_call;
    LeaveCriticalSection(&cap_lock);
    return call;
}

/* ---- Safe reads of the application's memory --------------------------------------- */
/* Readable protections; PAGE_GUARD and PAGE_NOACCESS are refused first.
   Touching a guard page would raise its one-time exception and take the
   guard away (another thread's stack could then no longer grow), so pages
   are checked with VirtualQuery before they are read, never just tried. */
#define READABLE (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | \
                  PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)
#define NULL_AREA 0x10000           /* the lowest 64 KB: never mapped; a NULL-ish pointer */

DWORD u48_safe_copy(void *dst, const void *p, DWORD n)
{
    const unsigned char *src = p;
    DWORD done = 0;
    if ((ULONG_PTR)p < NULL_AREA) return 0;     /* NULL points to nothing */
    while (done < n) {
        MEMORY_BASIC_INFORMATION mbi;
        const unsigned char *at = src + done;
        ULONG_PTR left_in_region;
        DWORD chunk;
        if (at < src) break;                    /* wrapped round the address space */
        if (VirtualQuery(at, &mbi, sizeof mbi) != sizeof mbi) break;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))
            || !(mbi.Protect & READABLE))
            break;
        left_in_region = (ULONG_PTR)mbi.BaseAddress + mbi.RegionSize - (ULONG_PTR)at;
        chunk = n - done;
        if (left_in_region < chunk) chunk = (DWORD)left_in_region;
        /* the region can change under us (another thread): still guarded */
        __try {
            memcpy((unsigned char *)dst + done, at, chunk);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            break;
        }
        done += chunk;
    }
    return done;
}

/* ---- Driver interface records -------------------------------------------------------- */
void u48_cap_start(int kind, DWORD call)
{
    if (!file) return;
    EnterCriticalSection(&cap_lock);
    rec_len = 0;
    rec[rec_len++] = (unsigned char)kind;
    rec[rec_len++] = RECORD_VERSION;
    put16(rec, &rec_len, 0);
    put32(rec, &rec_len, call);
    put32(rec, &rec_len, GetCurrentThreadId());
}

void u48_cap_u32(DWORD v)
{
    if (!file || rec_len + 4 > MAX_RECORD) return;
    put32(rec, &rec_len, v);
}

void u48_cap_bytes(const void *p, DWORD n)
{
    if (!file) return;
    if (n > MAX_RECORD - rec_len) n = MAX_RECORD - rec_len;
    put_bytes(rec, &rec_len, p, n);
}

void u48_cap_sized(const void *p, DWORD n)
{
    DWORD at;
    if (!file || rec_len + 4 > MAX_RECORD) return;
    if (n > MAX_RECORD - rec_len - 4) n = MAX_RECORD - rec_len - 4;
    at = rec_len;
    rec_len += 4;
    n = u48_safe_copy(rec + rec_len, p, n);
    rec_len += n;
    put32(rec, &at, n);
}

void u48_cap_text(const char *text)
{
    u48_cap_bytes(text, (DWORD)strlen(text));
}

void u48_cap_send(void)
{
    if (!file) return;
    write_packet(U48_CAP_IF_DRIVER, rec, rec_len);
    LeaveCriticalSection(&cap_lock);
}

void u48_capture_note(const char *text)
{
    if (!file) return;
    u48_cap_start(U48_CAP_NOTE, 0);
    u48_cap_text(text);
    u48_cap_send();
}

/* ---- USB packets ---------------------------------------------------------------------- */
void u48_capture_usb(int in, const void *data, DWORD len, DWORD status)
{
    static unsigned char b[USBPCAP_HEADER + 1024];
    DWORD at = 0;
    if (!file) return;
    if (len > 1024) len = 1024;
    EnterCriticalSection(&cap_lock);
    put16(b, &at, USBPCAP_HEADER);
    irp_id++;
    put32(b, &at, (DWORD)irp_id);
    put32(b, &at, (DWORD)(irp_id >> 32));
    /* USBD status: success, or "canceled" for a failed transfer */
    put32(b, &at, status ? 0xC0010000u : 0);
    put16(b, &at, URB_FUNCTION_BULK);
    b[at++] = (unsigned char)(in ? 1 : 0);  /* info bit 0: completion (from the device) */
    put16(b, &at, 1);                       /* bus */
    put16(b, &at, 1);                       /* device */
    b[at++] = in ? EP_IN : EP_OUT;
    b[at++] = USBPCAP_BULK;
    put32(b, &at, len);
    if (data) put_bytes(b, &at, data, len);
    write_packet(U48_CAP_IF_USB, b, at);
    LeaveCriticalSection(&cap_lock);
}
