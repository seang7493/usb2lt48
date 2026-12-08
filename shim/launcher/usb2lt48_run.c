/*
 * usb2lt48_run - start LT48WDR.exe with the USB2LT48 shim (shim spec 5.2,
 * shim mode).
 *
 * Usage:
 *   usb2lt48_run [--extension HEXFILE] [--force-firmware] [--log FILE] [--capture FILE]
 *                [--server HOST[:PORT] | --server local] [--passthrough]
 *                [PROGRAM [ARGUMENTS...]]
 *     --extension HEXFILE  load this firmware extension into the adapter
 *              instead of the one built into usb2lt48.dll (sets the
 *              environment variable USB2LT48_EXTENSION for the program)
 *     --force-firmware  load the extension even if the adapter's stock
 *              firmware is not the one USB2LT48 is built for, at your own
 *              risk (sets USB2LT48_FORCE_FIRMWARE=1 for the program)
 *     --log FILE  log every call, transfer type and result, and what the
 *              shim does with the adapter, appended to FILE (USB2LT48_LOG)
 *     --capture FILE  write a capture (pcapng) of everything the program
 *              asks the driver and what comes back (USB2LT48_CAPTURE)
 *     --server HOST[:PORT]  reach the adapter through an LT48 server (lt48d)
 *              at HOST, port 14848 unless given; --server local: this PC's
 *              USB. Default: local, or the LT48 server at 127.0.0.1:14848 under
 *              Wine (USB2LT48_SERVER)
 *     --passthrough  take nothing over: the program uses the real
 *              WinDriver driver (a PC with the original driver and a
 *              parallel port), and its calls are recorded (with --capture
 *              or USB2LT48_LOG), to compare with the shim's
 *              (USB2LT48_PASSTHROUGH=1; =NAME for another device name)
 *     PROGRAM  default: the first of LT48WDR.exe and DatamanWDR.exe found
 *              in this launcher's own folder (then started with that
 *              folder as its working directory), else LT48WDR.exe in the
 *              current directory
 *
 * Built twice: as a console program (usb2lt48_run.exe, for development)
 * and as a windowed one without a console (/SUBSYSTEM:WINDOWS
 * /ENTRY:mainCRTStartup, U48_LAUNCHER_WINDOWED; tools\build_setup.cmd),
 * which usb2lt48_setup installs beside the application under the
 * application's name. Errors are shown in a message box in both. The
 * windowed one shows a small "Starting NAME ..." window from its own start
 * until the program's first window appears (or the program ends, or after
 * 60 s), so a slow start is not a blank screen: under Wine, for example.
 * The console one does not: it often starts console test programs, which
 * never show a window of their own.
 *
 * Steps: start the program suspended; load usb2lt48.dll (from this
 * launcher's own directory) into it with a remote LoadLibraryA; call the
 * DLL's U48_InstallHooks in it, which patches only the program's import
 * table; then let the program run. Nothing on disk is changed.
 *
 * Must be built as 32-bit, like LT48WDR.exe. Windows XP and later.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "usb2lt48_run_res.h"

/* ---- The "Starting ..." window (windowed launcher only) ------------------- */
#ifdef U48_LAUNCHER_WINDOWED
#define STARTING_MAX_MS     60000   /* gone by then whatever happens */
#define STARTING_POLL_MS    100

static HWND starting_window;

static INT_PTR CALLBACK starting_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    (void)window; (void)wparam; (void)lparam;
    return message == WM_INITDIALOG;    /* nothing to do; no close button */
}

/* Handles the window's pending messages (painting) */
static void starting_pump(void)
{
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

/* Shows "Starting NAME ...". NAME: this launcher's own file name (the
   setup names it after the application), or the program's if the launcher
   is still called usb2lt48_*; without ".exe". */
static void starting_show(const char *program)
{
    char own[MAX_PATH], name[MAX_PATH], text[MAX_PATH + 40];
    const char *base, *slash;
    char *dot;
    GetModuleFileNameA(NULL, own, sizeof own);
    slash = strrchr(own, '\\');
    base = slash ? slash + 1 : own;
    if (_strnicmp(base, "usb2lt48", 8) == 0) {
        slash = strrchr(program, '\\');
        base = slash ? slash + 1 : program;
    }
    strncpy(name, base, sizeof name - 1);
    name[sizeof name - 1] = 0;
    dot = strrchr(name, '.');
    if (dot && _stricmp(dot, ".exe") == 0) *dot = 0;

    starting_window = CreateDialogParamA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(IDD_STARTING),
                                         NULL, starting_proc, 0);
    if (!starting_window) return;       /* only a nicety */
    _snprintf(text, sizeof text, "Starting %s ...", name);
    text[sizeof text - 1] = 0;
    SetDlgItemTextA(starting_window, IDC_STARTING_TEXT, text);
    ShowWindow(starting_window, SW_SHOW);
    UpdateWindow(starting_window);
    starting_pump();
}

static void starting_close(void)
{
    if (!starting_window) return;
    DestroyWindow(starting_window);
    starting_window = NULL;
    starting_pump();
}

/* EnumWindows callback: stops at a visible top-level window of the process
   *(DWORD *)param, and sets that to 0 */
static BOOL CALLBACK find_visible_window(HWND window, LPARAM param)
{
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner != *(DWORD *)param || !IsWindowVisible(window)) return TRUE;
    *(DWORD *)param = 0;
    return FALSE;
}

/* Keeps the window until the program shows a window of its own (the
   shim's questions count), ends, or STARTING_MAX_MS have passed. */
static void starting_wait(HANDLE process, DWORD process_id)
{
    DWORD start = GetTickCount();
    if (!starting_window) return;
    AllowSetForegroundWindow(process_id);   /* its window may come to the front */
    while (GetTickCount() - start < STARTING_MAX_MS) {
        DWORD look_for = process_id;
        if (MsgWaitForMultipleObjects(1, &process, FALSE, STARTING_POLL_MS, QS_ALLINPUT) == WAIT_OBJECT_0)
            break;
        starting_pump();
        EnumWindows(find_visible_window, (LPARAM)&look_for);
        if (look_for == 0) break;
    }
    starting_close();
}
#else
static void starting_show(const char *program) { (void)program; }
static void starting_pump(void) { }
static void starting_close(void) { }
static void starting_wait(HANDLE process, DWORD process_id) { (void)process; (void)process_id; }
#endif

static void fail(const char *what)
{
    char text[400];
    DWORD error = GetLastError();
    starting_close();
    _snprintf(text, sizeof text, "%s (Win32 error %lu)", what, (unsigned long)error);
    text[sizeof text - 1] = 0;
    fprintf(stderr, "usb2lt48_run: %s\n", text);
    MessageBoxA(NULL, text, "USB2LT48", MB_OK | MB_ICONERROR);
}

/* Runs fn(arg) in the target and returns its exit code, or (DWORD)-1. */
static DWORD remote_call(HANDLE process, LPTHREAD_START_ROUTINE fn, LPVOID arg)
{
    DWORD code = (DWORD)-1;
    HANDLE th = CreateRemoteThread(process, NULL, 0, fn, arg, 0, NULL);
    if (!th) return code;
    if (WaitForSingleObject(th, 30000) == WAIT_OBJECT_0) GetExitCodeThread(th, &code);
    CloseHandle(th);
    return code;
}

int main(int argc, char **argv)
{
    char dll_path[MAX_PATH], command[4096], *slash;
    char own_program[MAX_PATH], own_folder[MAX_PATH];
    const char *program, *work_folder = NULL;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HMODULE local_dll;
    FARPROC local_install;
    LPVOID remote_path;
    DWORD remote_base, hooks;
    int i, first = 1;

    for (;;) {
        if (argc > first + 1 && strcmp(argv[first], "--extension") == 0) {
            char full[MAX_PATH];
            if (!GetFullPathNameA(argv[first + 1], sizeof full, full, NULL)
                || GetFileAttributesA(full) == INVALID_FILE_ATTRIBUTES) {
                fail("The extension file given with --extension was not found");
                return 1;
            }
            SetEnvironmentVariableA("USB2LT48_EXTENSION", full);
            printf("usb2lt48_run: extension %s\n", full);
            first += 2;
        } else if (argc > first && strcmp(argv[first], "--force-firmware") == 0) {
            SetEnvironmentVariableA("USB2LT48_FORCE_FIRMWARE", "1");
            printf("usb2lt48_run: any stock firmware accepted (--force-firmware)\n");
            first += 1;
        } else if (argc > first + 1 && strcmp(argv[first], "--log") == 0) {
            char full[MAX_PATH];
            if (!GetFullPathNameA(argv[first + 1], sizeof full, full, NULL)) {
                fail("The log file name given with --log is not valid");
                return 1;
            }
            SetEnvironmentVariableA("USB2LT48_LOG", full);
            printf("usb2lt48_run: log into %s\n", full);
            first += 2;
        } else if (argc > first + 1 && strcmp(argv[first], "--capture") == 0) {
            char full[MAX_PATH];
            if (!GetFullPathNameA(argv[first + 1], sizeof full, full, NULL)) {
                fail("The capture file name given with --capture is not valid");
                return 1;
            }
            SetEnvironmentVariableA("USB2LT48_CAPTURE", full);
            printf("usb2lt48_run: capture into %s\n", full);
            first += 2;
        } else if (argc > first + 1 && strcmp(argv[first], "--server") == 0) {
            SetEnvironmentVariableA("USB2LT48_SERVER", argv[first + 1]);
            printf("usb2lt48_run: back end %s\n", argv[first + 1]);
            first += 2;
        } else if (argc > first && strcmp(argv[first], "--passthrough") == 0) {
            SetEnvironmentVariableA("USB2LT48_PASSTHROUGH", "1");
            printf("usb2lt48_run: pass-through: the real driver, recorded; the adapter is not used\n");
            first += 1;
        } else
            break;
    }
    /* usb2lt48.dll next to this launcher */
    GetModuleFileNameA(NULL, dll_path, sizeof dll_path);
    slash = strrchr(dll_path, '\\');
    slash = slash ? slash + 1 : dll_path;

    program = argc > first ? argv[first] : NULL;
    if (!program) {
        /* the application beside the launcher, as installed by usb2lt48_setup */
        static const char *const known[] = { "LT48WDR.exe", "DatamanWDR.exe" };
        for (i = 0; i < (int)(sizeof known / sizeof known[0]) && !program; i++) {
            strcpy(slash, known[i]);
            if (GetFileAttributesA(dll_path) != INVALID_FILE_ATTRIBUTES) {
                strcpy(own_program, dll_path);
                program = own_program;
                *slash = 0;
                strcpy(own_folder, dll_path);
                work_folder = own_folder;
            }
        }
        if (!program) program = "LT48WDR.exe";
    }
    starting_show(program);
    strcpy(slash, "usb2lt48.dll");
    local_dll = LoadLibraryExA(dll_path, NULL, DONT_RESOLVE_DLL_REFERENCES);
    local_install = local_dll ? GetProcAddress(local_dll, "U48_InstallHooks") : NULL;
    if (!local_install) { fail("usb2lt48.dll (next to usb2lt48_run.exe) could not be loaded"); return 1; }

    /* command line: the program, then the arguments as given */
    _snprintf(command, sizeof command, "\"%s\"", program);
    for (i = first + 1; i < argc; i++) {
        strncat(command, " ", sizeof command - strlen(command) - 1);
        strncat(command, argv[i], sizeof command - strlen(command) - 1);
    }
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessA(NULL, command, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, work_folder, &si, &pi)) {
        fail("The program could not be started");
        return 1;
    }

    /* LoadLibraryA(dll_path) in the target. kernel32 is at the same address
       in every 32-bit process of a session. */
    remote_path = VirtualAllocEx(pi.hProcess, NULL, sizeof dll_path, MEM_COMMIT, PAGE_READWRITE);
    if (!remote_path || !WriteProcessMemory(pi.hProcess, remote_path, dll_path, strlen(dll_path) + 1, NULL)) {
        fail("Could not write into the program");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }
    remote_base = remote_call(pi.hProcess,
                              (LPTHREAD_START_ROUTINE)GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA"),
                              remote_path);
    VirtualFreeEx(pi.hProcess, remote_path, 0, MEM_RELEASE);
    starting_pump();
    /* A module base is 64 KB aligned and below 2 GB. Anything else is the
       exit status of a thread that died: under Wine the first thread in a
       new process sets the process up, and if one of the program's own
       DLLs is missing it ends with e.g. C0000135h (DLL not found). */
    if (remote_base == 0 || remote_base == (DWORD)-1 || (remote_base & 0xFFFF) != 0
        || remote_base >= 0x80000000UL) {
        char text[300];
        if (remote_base == 0 || remote_base == (DWORD)-1)
            fail("usb2lt48.dll could not be loaded into the program");
        else {
            _snprintf(text, sizeof text, "The program could not be set up (status %08lXh%s); "
                      "under Wine, run it with WINEDEBUG=err+module to see which DLL it lacks",
                      (unsigned long)remote_base,
                      remote_base == 0xC0000135UL ? ": a DLL it needs was not found" : "");
            text[sizeof text - 1] = 0;
            SetLastError(0);
            fail(text);
        }
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }

    /* U48_InstallHooks at the same offset from the DLL's base */
    hooks = remote_call(pi.hProcess,
                        (LPTHREAD_START_ROUTINE)(remote_base + ((DWORD)local_install - (DWORD)local_dll)),
                        NULL);
    if (hooks == (DWORD)-1) {
        fail("The hooks could not be installed (the call into the program did not finish)");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }
    if (hooks == 0) {
        SetLastError(0);
        fail("The hooks could not be installed (no CreateFileA/DeviceIoControl imports found)");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }
    printf("usb2lt48_run: %lu import entries hooked, starting %s\n", (unsigned long)hooks, program);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    starting_wait(pi.hProcess, pi.dwProcessId);
    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hProcess);
    return 0;
}
