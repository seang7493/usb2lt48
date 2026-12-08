/*
 * u48_notice.c - the Retry / Ignore question, and Abort / Retry / Ignore
 * (see u48_notice.h).
 *
 * Windows' message box has no Retry + Ignore pair, so this is a Retry +
 * Cancel box whose Cancel button is relabelled "Ignore" as the box opens
 * (a CBT hook on this thread sees it being activated). Cancel and closing
 * the box both mean Ignore. A watcher thread looks for the adapter and
 * presses Retry by posting the button's command to the box. Windows XP and
 * later.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

#include "u48_notice.h"

#define WATCH_STEP_MS 250

static HHOOK hook;
static volatile HWND box;           /* the open message box */
static volatile LONG pressed_by_watcher;

static LRESULT CALLBACK on_cbt(int code, WPARAM wparam, LPARAM lparam)
{
    if (code == HCBT_ACTIVATE && !box) {
        HWND w = (HWND)wparam;
        char cls[16];
        if (GetClassNameA(w, cls, sizeof cls) && lstrcmpA(cls, "#32770") == 0) {     /* a dialog */
            SetDlgItemTextA(w, IDCANCEL, "&Ignore");
            box = w;
        }
    }
    return CallNextHookEx(hook, code, wparam, lparam);
}

typedef struct {
    HANDLE stop;
    int (*present)(void);
} Watch;

static DWORD WINAPI watch(LPVOID arg)
{
    Watch *w = arg;
    int seen_absent = !w->present();
    while (WaitForSingleObject(w->stop, WATCH_STEP_MS) == WAIT_TIMEOUT) {
        if (!w->present()) {
            seen_absent = 1;
        } else if (seen_absent && box) {
            InterlockedExchange(&pressed_by_watcher, 1);
            PostMessageA(box, WM_COMMAND, MAKEWPARAM(IDRETRY, BN_CLICKED), 0);
            break;
        }
    }
    return 0;
}

int u48_ask_retry_ignore(const char *text, int (*present)(void))
{
    HWND owner = GetActiveWindow();
    Watch w;
    HANDLE thread = NULL;
    int r;

    box = NULL;
    pressed_by_watcher = 0;
    hook = SetWindowsHookExA(WH_CBT, on_cbt, NULL, GetCurrentThreadId());
    w.present = present;
    w.stop = present ? CreateEventA(NULL, TRUE, FALSE, NULL) : NULL;
    if (w.stop) thread = CreateThread(NULL, 0, watch, &w, 0, NULL);
    r = MessageBoxA(owner, text, "USB2LT48",
                    MB_RETRYCANCEL | MB_ICONWARNING | MB_SETFOREGROUND | (owner ? 0 : MB_TASKMODAL));
    if (thread) {
        SetEvent(w.stop);
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
    if (w.stop) CloseHandle(w.stop);
    if (hook) UnhookWindowsHookEx(hook);
    hook = NULL;
    box = NULL;
    if (r != IDRETRY) return 0;
    return pressed_by_watcher ? 2 : 1;  /* a click just as the watcher pressed counts as its */
}

/* The OK box runs in a thread of its own: while it waits for OK the shim
   must go on, so that a handle on an adapter that goes again is closed
   before the adapter comes back (USB2LPT.SYS: a handle held across the
   adapter's return leaves it unusable until it is unplugged). */
static volatile LONG telling;       /* an OK box is open */

static DWORD WINAPI tell_thread(LPVOID arg)
{
    char *text = arg;
    HMODULE self = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)(void *)tell_thread, &self);
    MessageBoxA(NULL, text, "USB2LT48", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
    HeapFree(GetProcessHeap(), 0, text);
    InterlockedExchange(&telling, 0);
    /* The thread holds a reference to the DLL (taken by u48_tell), so a
       FreeLibrary cannot unload the code it runs in. */
    FreeLibraryAndExitThread(self, 0);  /* does not return */
}

int u48_tell(const char *text)
{
    HMODULE self = NULL;
    HANDLE thread;
    char *copy;
    size_t len = strlen(text);

    if (InterlockedExchange(&telling, 1)) return 0;
    copy = HeapAlloc(GetProcessHeap(), 0, len + 1);
    if (copy && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void *)tell_thread, &self)) {
        memcpy(copy, text, len + 1);
        thread = CreateThread(NULL, 0, tell_thread, copy, 0, NULL);
        if (thread) {
            CloseHandle(thread);
            return 1;
        }
        FreeLibrary(self);
    }
    if (copy) HeapFree(GetProcessHeap(), 0, copy);
    InterlockedExchange(&telling, 0);
    return -1;
}

int u48_ask_abort_retry_ignore(const char *text)
{
    HWND owner = GetActiveWindow();
    int r = MessageBoxA(owner, text, "USB2LT48",
                        MB_ABORTRETRYIGNORE | MB_ICONWARNING | MB_SETFOREGROUND | (owner ? 0 : MB_TASKMODAL));
    return r == IDABORT ? -1 : r == IDRETRY ? 1 : 0;
}

int u48_confirm(const char *text)
{
    HWND owner = GetActiveWindow();
    return MessageBoxA(owner, text, "USB2LT48",
                       MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND | (owner ? 0 : MB_TASKMODAL)) == IDYES;
}
