/*
 * test_adapters.c - which adapter the shim connects to (u48_usb.c), with
 * simulated adapters: no hardware. The adapter code's own source is
 * included, and everything it calls in usb2lpt_dev.c, u48_ext.c and
 * u48_capture.c is replaced below. The remembered adapter is really written
 * to the registry, under this test's own program path, and removed again.
 *
 *   build\test_adapters.exe
 */
#include "../u48_usb.c"

void (*u48_log)(const char *format, ...);

/* ---- The simulated PC ---------------------------------------------------------- */
#define PORTS 3
static struct { const WCHAR *id; int plugged, other_program, ours, opens; } port[PORTS] = {
    { L"USB\\TEST\\A", 0, 0, 0, 0 }, { L"USB\\TEST\\B", 0, 0, 0, 0 }, { L"USB\\TEST\\C", 0, 0, 0, 0 } };
static int questions, answer_yes_at;        /* Yes to question number N, 0 = never */
static int packet = 512;                    /* 64 = full speed */

int usb2lpt_same_adapter(const WCHAR *a, const WCHAR *b) { return _wcsicmp(a, b) == 0; }

static int port_of(const WCHAR *id)
{
    int i;
    for (i = 0; i < PORTS && !usb2lpt_same_adapter(port[i].id, id); i++)
        ;
    return i;
}

int usb2lpt_find_adapters(Usb2lptAdapter *list, int max)
{
    int i, n = 0;
    for (i = 0; i < PORTS && n < max; i++) {
        if (!port[i].plugged) continue;
        memset(&list[n], 0, sizeof list[n]);
        wcscpy(list[n].instance, port[i].id);
        list[n++].supported = 1;
    }
    return n;
}

int usb2lpt_in_use(const Usb2lptAdapter *a) { return port[port_of(a->instance)].other_program; }
void usb2lpt_release(const WCHAR *id) { port[port_of(id)].ours = 0; }
int usb2lpt_claim(const Usb2lptAdapter *a)
{
    int i = port_of(a->instance);
    if (port[i].other_program) return 0;
    port[i].ours = 1;
    return 1;
}

/* An event: every DeviceIoControl on it fails, which connecting survives */
HANDLE usb2lpt_open(const Usb2lptAdapter *a)
{
    port[port_of(a->instance)].opens++;
    return CreateEventW(NULL, TRUE, FALSE, NULL);
}

BOOL usb2lpt_xram_read(HANDLE h, WORD addr, BYTE *buf, DWORD len)
{
    (void)h; (void)addr;
    memset(buf, 0, len);
    return TRUE;
}

BOOL usb2lpt_xram_write(HANDLE h, WORD addr, const BYTE *buf, DWORD len)
{
    (void)h; (void)addr; (void)buf; (void)len;
    return FALSE;
}

int usb2lpt_packet_size(HANDLE h) { (void)h; return packet; }
void usb2lpt_accept_hwids_from_environment(void) { }
int usb2lpt_check_firmware(HANDLE h) { (void)h; return 1; }
int u48_ext_parse(U48Extension *e, const char *t, const char *n, char *w, int s)
{ (void)t; (void)n; (void)w; (void)s; e->version = 0x001B; return 1; }
int u48_ext_read_file(U48Extension *e, const char *p, char *w, int s) { return u48_ext_parse(e, p, p, w, s); }
int u48_ext_matches(HANDLE h, const U48Extension *e) { (void)h; (void)e; return 1; }
int u48_ext_unhook(HANDLE h) { (void)h; return 1; }
int u48_ext_load(HANDLE h, const U48Extension *e, char *w, int s) { (void)h; (void)e; (void)w; (void)s; return 1; }
int u48_stock_read_eeprom(HANDLE h, U48StockImage *i, char *w, int s)
{ (void)h; (void)i; if (s) w[0] = 0; return 0; }
int u48_stock_compare(HANDLE h, const U48StockImage *i, int k, unsigned *d, char *w, int s)
{ (void)h; (void)i; (void)k; (void)d; (void)w; (void)s; return 1; }
void u48_capture_usb(int in, const void *p, DWORD n, DWORD status) { (void)in; (void)p; (void)n; (void)status; }

static int ask_user(const char *text) { (void)text; return ++questions == answer_yes_at; }

/* ---- Checks ------------------------------------------------------------------------ */
static int checks, failures;
static char why[400];

static void check(int ok, const char *what)
{
    checks++;
    if (!ok) { failures++; printf("FAILED: %s (bound %ls, why \"%s\")\n", what, bound, why); }
}

/* A new process: nothing bound; the plugged and used adapters as letters */
static void process(const char *plugged, const char *used_by_others, const WCHAR *saved)
{
    int i;
    bound[0] = 0;
    settled = save_choice = other_count = rejected_count = questions = answer_yes_at = 0;
    why[0] = 0;
    for (i = 0; i < PORTS; i++) {
        port[i].plugged = strchr(plugged, 'A' + i) != NULL;
        port[i].other_program = strchr(used_by_others, 'A' + i) != NULL;
        port[i].ours = port[i].opens = 0;
    }
    if (saved) write_saved(saved);
}

static void plug(const char *plugged)
{
    int i;
    for (i = 0; i < PORTS; i++) port[i].plugged = strchr(plugged, 'A' + i) != NULL;
}

static U48Usb *open_usb(void) { return u48_usb_open(NULL, NULL, NULL, ask_user, why, sizeof why); }
static int on(char letter) { return usb2lpt_same_adapter(bound, port[letter - 'A'].id); }

static int saved_is(const WCHAR *id)
{
    Instance s;
    read_saved(s);
    return usb2lpt_same_adapter(s, id);
}

#define A L"USB\\TEST\\A"
#define B L"USB\\TEST\\B"
#define C L"USB\\TEST\\C"

int main(void)
{
    U48Usb *u;
    WCHAR program[MAX_PATH];
    HKEY key;

    process("AB", "", L"");
    u = open_usb();
    check(u && on('A') && saved_is(L""), "nothing saved: the first one, not saved before a Driver Board is found");
    u48_usb_keep(u);
    check(saved_is(A), "saved once a Driver Board is found");
    check(!u48_usb_has_next(u), "settled: never another adapter");
    u48_usb_close(u);
    port[0].plugged = 0;
    check(!open_usb() && strstr(why, "start it again"), "unplugged between sessions: not the one beside it");

    process("AB", "", B);
    u = open_usb();
    check(u && on('B'), "the saved one");
    u48_usb_close(u);

    process("AB", "A", A);
    u = open_usb();
    check(u && on('B') && !port[0].opens, "saved one in use: the next free one");
    u48_usb_keep(u);
    check(saved_is(A), "saved one in use: the saved choice stays");
    u48_usb_close(u);

    process("AB", "AB", A);
    check(!open_usb() && strstr(why, "in use") && !port[0].opens && !port[1].opens, "all in use: refused, none opened");
    process("A", "A", L"");
    check(!open_usb() && strstr(why, "in use"), "the only one in use: refused");

    process("B", "", A);
    u = open_usb();
    check(u && on('B') && !questions, "saved one missing, one other: taken without asking");
    u48_usb_keep(u);
    check(saved_is(B), "and saved");
    u48_usb_close(u);

    process("BC", "", A);
    answer_yes_at = 2;
    u = open_usb();
    check(u && on('C') && questions == 2, "saved one missing, several others: asked, second one chosen");
    u48_usb_keep(u);
    check(saved_is(C), "the answer is saved");
    u48_usb_close(u);

    process("BC", "", A);
    check(!open_usb() && !why[0] && questions == 2 && !port[1].ours && !port[2].ours, "No to all: none, no message");

    process("BC", "B", A);
    u = open_usb();
    check(u && on('C') && !questions, "saved one missing, one free of two: taken");
    u48_usb_keep(u);
    check(saved_is(A), "but not saved");
    u48_usb_close(u);

    /* Reconnecting */
    process("AB", "", A);
    u = open_usb();
    u48_usb_keep(u);
    plug("B");
    disconnect(u);
    check(!u48_usb_adapter_present() && connect(u, why, sizeof why) == -1 && on('A') && port[0].ours,
          "unplugged: the one beside it is not taken, and the claim is kept");
    plug("AB");
    check(u48_usb_adapter_present() && connect(u, why, sizeof why) == 1 && on('A'), "back on the same one");
    plug("B");
    disconnect(u);
    plug("BC");
    check(connect(u, why, sizeof why) == 1 && on('C') && saved_is(C) && !port[0].ours && port[2].ours,
          "moved to another port: taken, and the saved choice follows");
    u48_usb_close(u);

    /* Adapters without a Driver Board */
    process("ABC", "", L"");
    u = open_usb();
    check(on('A') && u48_usb_has_next(u) && u48_usb_next(u) == 1 && on('B') && !port[0].ours, "no board on A: B");
    u48_usb_keep(u);
    check(saved_is(B) && !u48_usb_has_next(u), "board on B: saved");
    u48_usb_close(u);

    process("AB", "", L"");
    u = open_usb();
    check(u48_usb_next(u) == 1 && on('B') && u48_usb_has_next(u) && u48_usb_next(u) == 0 && on('A') && !port[1].ours,
          "no board on any: back on the first");
    u48_usb_close(u);

    process("A", "", L"");
    u = open_usb();
    check(!u48_usb_has_next(u), "one adapter without a board: stays on it");
    check(u->transport.max_packet == 512, "high speed: 512-byte packets and reads");
    u48_usb_close(u);

    process("A", "", L"");
    packet = 64;
    u = open_usb();
    check(u && u->transport.max_packet == 64, "full speed: 64-byte packets and reads");
    u48_usb_close(u);

    /* Leave no trace */
    GetModuleFileNameW(NULL, program, MAX_PATH);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SAVED_KEY, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, program);
        RegCloseKey(key);
    }
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
