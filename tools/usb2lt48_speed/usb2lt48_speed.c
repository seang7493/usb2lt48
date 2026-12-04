/*
 * usb2lt48_speed.c - makes the adapter connect at USB full speed (12 Mbit/s)
 * or high speed, to test full speed without an old USB 1.1 hub.
 *
 *   build\usb2lt48_speed.exe              which speed it runs at now
 *   build\usb2lt48_speed.exe full|high    connect again at that speed
 *
 * Loads firmware/usb_speed/usb_speed.a51 (build\usb_speed.hex) into the
 * FX2's RAM and lets the stock firmware's main loop call it once. Nothing is
 * stored in the adapter: unplugging it brings high speed back, also if it
 * does not come back by itself. The extension has to be loaded again (the
 * shim does that when it connects).
 */
#include "usb2lpt_dev.h"
#include "u48_ext.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HEX_PATH        "build\\usb_speed.hex"
#define MAX_CODE        256
#define SPEED_WANTED    (U48_EXT_CODE_START + 3)    /* speed_wanted in usb_speed.a51 */
#define BACK_TIMEOUT_MS 20000

/* The stock firmware's "clr HighSpeed / setb Led2State", with the bit
   address usb_speed.a51 relies on */
static const BYTE speed_flag_code[] = { 0xC2, 0x18, 0xD2, 0x1D };

/* Reads the data records of build\usb_speed.hex. Returns the number of code
   bytes from U48_EXT_CODE_START on, 0 on failure. */
static int read_code(BYTE *code)
{
    char line[600];
    int end = 0;
    FILE *f = fopen(HEX_PATH, "r");
    if (!f) {
        fprintf(stderr, "Cannot open %s (tools\\build_firmware.cmd makes it)\n", HEX_PATH);
        return 0;
    }
    while (fgets(line, sizeof line, f)) {
        unsigned count, addr, type, value, i;
        if (sscanf(line, ":%2x%4x%2x", &count, &addr, &type) != 3 || type != 0) continue;
        for (i = 0; i < count; i++) {
            int at = (int)(addr + i) - U48_EXT_CODE_START;
            if (sscanf(line + 9 + 2 * i, "%2x", &value) != 1 || at < 0 || at >= MAX_CODE) {
                fprintf(stderr, "%s: not what this tool expects\n", HEX_PATH);
                fclose(f);
                return 0;
            }
            code[at] = (BYTE)value;
            if (at + 1 > end) end = at + 1;
        }
    }
    fclose(f);
    return end;
}

/* Is the speed flag where usb_speed.a51 expects it? Looks through the stock
   firmware's code in RAM. */
static int speed_flag_found(HANDLE h)
{
    static BYTE ram[0x1000];
    unsigned a;
    if (!usb2lpt_xram_read(h, 0x1000, ram, sizeof ram)) return 0;
    for (a = 0; a + sizeof speed_flag_code <= sizeof ram; a++)
        if (memcmp(ram + a, speed_flag_code, sizeof speed_flag_code) == 0) return 1;
    return 0;
}

static void print_speed(int packet)
{
    printf("The adapter runs at %s speed (%d-byte packets).\n", packet == 512 ? "high" : "full", packet);
}

/* Waits for the adapter to come back and returns its packet size, 0 if it
   does not. */
static int wait_for_adapter(const WCHAR *instance)
{
    DWORD start = GetTickCount();
    int gone = 0;
    while (GetTickCount() - start < BACK_TIMEOUT_MS) {
        Usb2lptAdapter list[8];
        int n = usb2lpt_find_adapters(list, 8), i, here = -1;
        for (i = 0; i < n && i < 8; i++)
            if (usb2lpt_same_adapter(list[i].instance, instance)) here = i;
        if (here < 0) gone = 1;
        else if (gone) {
            HANDLE h = usb2lpt_open(&list[here]);
            if (h != INVALID_HANDLE_VALUE) {
                int packet = usb2lpt_packet_size(h);
                CloseHandle(h);
                if (packet) return packet;
            }
        }
        Sleep(100);
    }
    return 0;
}

int main(int argc, char **argv)
{
    static const BYTE hook[3] = { 0x02, HIBYTE(U48_EXT_CODE_START), LOBYTE(U48_EXT_CODE_START) };  /* LJMP */
    Usb2lptAdapter list[8];
    BYTE code[MAX_CODE];
    unsigned version;
    int full = argc == 2 && strcmp(argv[1], "full") == 0;
    int high = argc == 2 && strcmp(argv[1], "high") == 0;
    int found, chosen, size, packet;
    HANDLE h;

    if (argc > 2 || (argc == 2 && !full && !high)) {
        fprintf(stderr, "usage: %s [full|high]\n", argv[0]);
        return 2;
    }
    usb2lpt_accept_hwids_from_environment();
    found = usb2lpt_find_adapters(list, 8);
    chosen = usb2lpt_choose_adapter(list, found, -1);
    if (chosen < 0) return 1;
    h = usb2lpt_open(&list[chosen]);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "Opening the adapter failed: Win32 error %lu\n", (unsigned long)GetLastError());
        return 1;
    }
    packet = usb2lpt_packet_size(h);
    if (!packet) {
        usb2lpt_report_error(h, "Reading the USB speed");
        CloseHandle(h);
        return 1;
    }
    print_speed(packet);
    if (argc == 1 || packet == (full ? 64 : 512)) {
        CloseHandle(h);
        return 0;
    }

    /* Never forced: the routine uses variables of exactly this firmware */
    if (usb2lpt_check_firmware(h) != 1 || !speed_flag_found(h)) {
        fprintf(stderr, "The adapter's firmware is not the one this tool knows. Nothing was changed.\n");
        CloseHandle(h);
        return 1;
    }
    size = read_code(code);
    if (!size) { CloseHandle(h); return 1; }
    code[SPEED_WANTED - U48_EXT_CODE_START] = (BYTE)full;

    if (u48_ext_loaded(h, &version) && !u48_ext_leave_mode(h, NULL)) {
        fprintf(stderr, "The loaded extension did not leave USB2LT48_MODE. Nothing was changed.\n");
        CloseHandle(h);
        return 1;
    }
    if (!u48_ext_unhook(h) || !usb2lpt_xram_write(h, U48_EXT_CODE_START, code, (DWORD)size)) {
        usb2lpt_report_error(h, "Loading the routine");
        CloseHandle(h);
        return 1;
    }
    printf("Connecting again at %s speed...\n", full ? "full" : "high");
    if (!usb2lpt_xram_write(h, U48_EXT_MAIN_HOOK_ADDR, hook, sizeof hook)) {
        usb2lpt_report_error(h, "Starting the routine");
        CloseHandle(h);
        return 1;
    }
    CloseHandle(h);

    packet = wait_for_adapter(list[chosen].instance);
    if (!packet) {
        fprintf(stderr, "The adapter did not come back. Unplug it and plug it in again.\n");
        return 1;
    }
    print_speed(packet);
    if (packet != (full ? 64 : 512)) {
        fprintf(stderr, "That is not the speed asked for.\n");
        return 1;
    }
    return 0;
}
