/*
 * usb2lt48_setup - install the LT48 application (LabTool-48 or
 * DataMan-48) from its original InstallShield 3 installer, together with
 * the USB2LT48 shim, so that it starts like any other program.
 *
 * Usage:
 *   usb2lt48_setup [--installer FILE]
 *       Install: ask for the original installer (a file-open dialog unless
 *       --installer is given), unpack the application's files (archive
 *       directory Group1) without running the installer, and put them,
 *       usb2lt48.dll and a windowed launcher named after the application
 *       into this user's programs folder:
 *         %LOCALAPPDATA%\Programs\USB2LT48\<Name>\
 *       (XP: Local Settings\Application Data\Programs\...). Then a Start
 *       menu shortcut (USB2LT48\<Name>), optionally one on the desktop,
 *       and an entry in Add/Remove Programs for this user. No
 *       administrator rights needed; nothing outside these places is
 *       changed, and the original drivers are not installed.
 *   usb2lt48_setup --check-driver
 *       Only the USB2LPT driver check that install starts with: says
 *       whether the driver is installed and an adapter is ready (exit 0
 *       when ready, or when the user chooses to go on).
 *   ... --quiet (last argument, with any of these)
 *       No dialogs: the defaults are taken (install, no desktop shortcut,
 *       do not start the program); messages go to stderr. For tests and
 *       scripted installs; needs --installer when installing.
 *   usb2lt48_setup --uninstall
 *       Run from the installed copy (Add/Remove Programs does this):
 *       removes exactly the files, shortcuts and entry it made. Files the
 *       user saved in the folder are kept.
 *   usb2lt48_setup --uninstall-from FOLDER PID
 *       Internal: the uninstall step proper, run from a temporary copy
 *       once process PID (the installed copy) has ended.
 *   usb2lt48_setup --fix-wine-entries NAME DESKTOP PID
 *       Internal, under Wine: once process PID (setup) has ended, puts
 *       the Wine folder right in the menu entries Wine wrote for NAME's
 *       shortcuts (DESKTOP 1: the desktop icon too); fix_wine_entries.
 *
 * Under Wine (Linux) it skips the USB2LPT driver check (the LT48 server
 * lt48d drives the adapter there, docs/linux.md) and words its
 * messages for Linux: paths as Linux paths, the applications menu, the
 * Wine folder. Wine may name its folder through a drive letter in the
 * menu entries it writes for the shortcuts: setup puts that right
 * (fix_wine_entries).
 *
 * Embedded resources (tools\build_setup.cmd): usb2lt48.dll and the
 * windowed build of shim\launcher\usb2lt48_run.c. The launcher, started
 * without arguments, finds the application beside it.
 *
 * Build: tools\build_setup.cmd (32-bit; Windows XP and later).
 */
#define WIN32_LEAN_AND_MEAN
#include "is3_archive.h"
#include "setup_resources.h"
#include "usb2lpt_dev.h"
#include "u48_version.h"    /* tools/make_version.py writes it into build\shim */
#include <shlobj.h>
#include <tlhelp32.h>
#include <commdlg.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define TITLE               "USB2LT48 Setup"
#define PUBLISHER           "USB2LT48"          /* Add/Remove Programs; ProductName in VERSIONINFO */
#define VENDOR_FOLDER       "USB2LT48"
#define SETUP_COPY_NAME     "usb2lt48_setup.exe"
#define SHIM_DLL_NAME       "usb2lt48.dll"
#define MANIFEST_NAME       "usb2lt48_installed.txt"
#define MANIFEST_HEADER     "USB2LT48 install manifest 1"
#define UNINSTALL_KEY       "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\USB2LT48 "
#define REPORT_SIZE         4096
#define MAX_INSTALL_FILES   256
#define PARENT_WAIT_MS      15000

/* The applications we know: the program in Group1 and the name it gets. */
typedef struct {
    const char *program;
    const char *name;
} KnownApplication;

static const KnownApplication known_applications[] = {
    { "LT48WDR.exe",    "LabTool-48" },
    { "DatamanWDR.exe", "DataMan-48" },
};

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static int quiet;      /* --quiet: no dialogs, defaults taken, messages to stderr */
static int under_wine; /* running under Wine: messages for Linux, no driver check */

/* running_under_wine - 1 under Wine (its ntdll exports wine_get_version),
   as in shim/u48_driver_if.c. */
static int running_under_wine(void)
{
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    return ntdll && GetProcAddress(ntdll, "wine_get_version") != NULL;
}

/*
 * shown_path - a path as the user should read it: under Wine the Linux
 * path, else the path unchanged. Kernel32's wine_get_unix_file_name
 * converts only paths whose folders exist, so the longest existing
 * folder is converted and the rest appended with '/'. Wine reaches drive
 * C: through <prefix>/dosdevices/c:, a link to <prefix>/drive_c: shown
 * as drive_c, the real folder (other drive letters can come and go).
 * Returns one of two static buffers in turn, so a message can show two.
 */
static const char *shown_path(const char *path)
{
    typedef char *(__cdecl *UnixFileName)(const WCHAR *);
    static const char drive_c_link[] = "/dosdevices/c:/";
    static char buffers[2][MAX_PATH * 3];
    static int next;
    char *out = buffers[next];
    char head[MAX_PATH], *cut, *link;
    UnixFileName unix_file_name;
    WCHAR wide[MAX_PATH];
    char *unix_name = NULL;

    next ^= 1;
    strncpy(out, path, MAX_PATH * 3 - 1);
    out[MAX_PATH * 3 - 1] = 0;
    if (!under_wine || strlen(path) >= MAX_PATH) return out;
    unix_file_name = (UnixFileName)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                  "wine_get_unix_file_name");
    if (!unix_file_name) return out;
    strcpy(head, path);
    for (;;) {                                  /* the longest part that converts */
        if (GetFileAttributesA(head) != INVALID_FILE_ATTRIBUTES
            && MultiByteToWideChar(CP_ACP, 0, head, -1, wide, MAX_PATH)
            && (unix_name = unix_file_name(wide)) != NULL)  /* on the process heap */
            break;
        cut = strrchr(head, '\\');
        if (!cut || cut == head) return out;
        *cut = 0;
    }
    if (strlen(unix_name) + strlen(path + strlen(head)) < MAX_PATH * 3) {
        strcpy(out, unix_name);
        for (cut = out + strlen(out), link = (char *)path + strlen(head); *link; link++)
            *cut++ = *link == '\\' ? '/' : *link;
        *cut = 0;
        link = strstr(out, drive_c_link);
        if (link) {
            memcpy(link, "/drive_c", 8);
            memmove(link + 8, link + sizeof drive_c_link - 2, strlen(link + sizeof drive_c_link - 2) + 1);
        }
    }
    HeapFree(GetProcessHeap(), 0, unix_name);
    return out;
}

/*
 * message - a message box with printf-style text. Returns the button.
 * Quiet: writes the text to stderr and answers OK to OK/Cancel and No
 * to Yes/No (no desktop shortcut, do not start the program).
 */
static int message(UINT flags, const char *format, ...)
{
    char text[REPORT_SIZE + 512];
    va_list args;
    va_start(args, format);
    _vsnprintf(text, sizeof text, format, args);
    va_end(args);
    text[sizeof text - 1] = 0;
    if (quiet) {
        fprintf(stderr, "%s\n\n", text);
        return (flags & MB_TYPEMASK) == MB_YESNO ? IDNO : IDOK;
    }
    return MessageBoxA(NULL, text, TITLE, flags);
}

/*
 * join_path - out = folder + "\" + name. Returns 0 if it does not fit
 * in MAX_PATH.
 */
static int join_path(char *out, const char *folder, const char *name)
{
    size_t n = strlen(folder);
    int need_slash = n && folder[n - 1] != '\\';
    if (n + need_slash + strlen(name) >= MAX_PATH) return 0;
    strcpy(out, folder);
    if (need_slash) strcat(out, "\\");
    strcat(out, name);
    return 1;
}

/* own_path - this program's full path. */
static void own_path(char *out)
{
    GetModuleFileNameA(NULL, out, MAX_PATH);
    out[MAX_PATH - 1] = 0;
}

/*
 * embedded - find an embedded resource.
 * Out: *size. Returns its bytes, or NULL if missing (a build problem).
 */
static const BYTE *embedded(int id, DWORD *size)
{
    HRSRC found = FindResourceA(NULL, MAKEINTRESOURCEA(id), (LPCSTR)RT_RCDATA);
    HGLOBAL loaded = found ? LoadResource(NULL, found) : NULL;
    *size = found ? SizeofResource(NULL, found) : 0;
    return loaded ? (const BYTE *)LockResource(loaded) : NULL;
}

/*
 * folder_of_user - a shell folder of this user (CSIDL_...), created if
 * missing. Returns 0 if Windows does not give it.
 */
static int folder_of_user(int csidl, char *out)
{
    return SUCCEEDED(SHGetFolderPathA(NULL, csidl | CSIDL_FLAG_CREATE, NULL, 0, out));
}

/*
 * shortcut_paths - where the Start menu folder, its shortcut and the
 * desktop shortcut for application 'name' go. Returns 0 on failure.
 */
static int shortcut_paths(const char *name, char *menu_folder, char *menu_link,
                          char *desktop_link)
{
    char base[MAX_PATH], link_name[MAX_PATH];
    if (strlen(name) + 5 >= MAX_PATH) return 0;
    sprintf(link_name, "%s.lnk", name);
    if (!folder_of_user(CSIDL_PROGRAMS, base)) return 0;
    if (!join_path(menu_folder, base, VENDOR_FOLDER)) return 0;
    if (!join_path(menu_link, menu_folder, link_name)) return 0;
    if (!folder_of_user(CSIDL_DESKTOPDIRECTORY, base)) return 0;
    return join_path(desktop_link, base, link_name);
}

/*
 * install_folder - %LOCALAPPDATA%\Programs\USB2LT48\<name>.
 * Returns 0 on failure.
 */
static int install_folder(const char *name, char *out)
{
    char base[MAX_PATH], programs[MAX_PATH], vendor[MAX_PATH];
    return folder_of_user(CSIDL_LOCAL_APPDATA, base)
        && join_path(programs, base, "Programs")
        && join_path(vendor, programs, VENDOR_FOLDER)
        && join_path(out, vendor, name);
}

/* is_known_name - 1 if name is one of the application names we use. */
static int is_known_name(const char *name)
{
    int i;
    for (i = 0; i < (int)(sizeof known_applications / sizeof known_applications[0]); i++)
        if (strcmp(name, known_applications[i].name) == 0) return 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Shortcuts and the Add/Remove Programs entry                         */
/* ------------------------------------------------------------------ */

/*
 * make_shortcut - a .lnk at link_path starting target in folder, with
 * the icon of icon_file. Returns 0 on failure.
 */
static int make_shortcut(const char *link_path, const char *target, const char *folder,
                         const char *icon_file, const char *description)
{
    IShellLinkA *link = NULL;
    IPersistFile *file = NULL;
    WCHAR wide[MAX_PATH];
    int ok = 0;

    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkA, (void **)&link)))
        return 0;
    link->lpVtbl->SetPath(link, target);
    link->lpVtbl->SetWorkingDirectory(link, folder);
    link->lpVtbl->SetIconLocation(link, icon_file, 0);
    link->lpVtbl->SetDescription(link, description);
    if (SUCCEEDED(link->lpVtbl->QueryInterface(link, &IID_IPersistFile, (void **)&file))) {
        if (MultiByteToWideChar(CP_ACP, 0, link_path, -1, wide, MAX_PATH)
            && SUCCEEDED(file->lpVtbl->Save(file, wide, TRUE)))
            ok = 1;
        file->lpVtbl->Release(file);
    }
    link->lpVtbl->Release(link);
    return ok;
}

/* ------------------------------------------------------------------ */
/* Under Wine: the menu entries Wine writes for the shortcuts           */
/* ------------------------------------------------------------------ */

/*
 * Saving a .lnk under Wine starts winemenubuilder.exe, which writes a
 * .desktop file for it: the applications menu entry and, for a desktop
 * shortcut, the desktop icon. Its Exec= line names the Wine folder,
 * Exec=env WINEPREFIX="..." wine ..., which Wine passes on as the DOS
 * path in WINECONFIGDIR (\??\Z:\home\you\.wine) and converts back
 * through the first drive letter that reaches it. On a PC where another
 * letter also leads to / (E:, when Linux runs from a removable drive,
 * which Wine gives a letter) that gives
 *   WINEPREFIX="/home/you/.wine/dosdevices/e:/home/you/.wine"
 * which exists only while Wine has that letter, and then the entry does
 * nothing (docs/notes/usb2lpt-findings.md, "LabTool-48 on native Linux"
 * and "Linux walkthrough 2"). The Wine folder is exactly the part before
 * "/dosdevices/", so the entry can be put right without knowing more.
 */
#define MENU_BUILDER_EXE     "winemenubuilder.exe"
#define MENU_BUILDER_WAIT_MS 30000      /* it extracts icons: seconds at most */
#define ENTRY_MAX_SIZE       65536      /* a .desktop file is a few hundred bytes */

/* menu_builder_running - 1 while a winemenubuilder.exe process exists. */
static int menu_builder_running(void)
{
    PROCESSENTRY32 entry;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    int found = 0;
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    entry.dwSize = sizeof entry;
    if (Process32First(snapshot, &entry)) {
        do {
            if (_stricmp(entry.szExeFile, MENU_BUILDER_EXE) == 0) found = 1;
        } while (!found && Process32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

/*
 * wine_home - the user's Linux home folder as a Windows path, from Wine's
 * WINEHOMEDIR (an NT path, \??\Z:\home\you): \??\ becomes \\?\, which the
 * file functions take. Returns 0 if Wine does not set it.
 */
static int wine_home(char *out)
{
    char nt_path[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("WINEHOMEDIR", nt_path, sizeof nt_path);
    if (n == 0 || n >= sizeof nt_path || strncmp(nt_path, "\\??\\", 4) != 0) return 0;
    sprintf(out, "\\\\?\\%s", nt_path + 4);
    return 1;
}

/*
 * wine_data_folder - where winemenubuilder writes menu entries:
 * $XDG_DATA_HOME (a Linux path), else ~/.local/share, as a Windows path
 * (MAX_PATH). Returns 0 if Wine does not give the home folder.
 */
static int wine_data_folder(char *out)
{
    char home[MAX_PATH], unix_data[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("XDG_DATA_HOME", unix_data, sizeof unix_data);
    if (n > 0 && n < sizeof unix_data - 8 && unix_data[0] == '/') {
        char *c;
        sprintf(out, "\\\\?\\unix%s", unix_data);
        for (c = out + 4; *c; c++) if (*c == '/') *c = '\\';
        return 1;
    }
    if (!wine_home(home) || strlen(home) + 14 >= MAX_PATH) return 0;
    sprintf(out, "%s\\.local\\share", home);
    return 1;
}

/*
 * wine_desktop_entries - the two places the desktop icon of application
 * 'name' may be: <name>.desktop beside the desktop .lnk (Wine's desktop
 * folder normally links to ~/Desktop), and in ~/Desktop. Either is set
 * to "" if it cannot be made. Returns 0 if neither can.
 */
static int wine_desktop_entries(const char *name, char beside[MAX_PATH * 2],
                                char in_home[MAX_PATH * 2])
{
    char home[MAX_PATH], menu_folder[MAX_PATH], menu_link[MAX_PATH], desktop_link[MAX_PATH];
    size_t length;
    beside[0] = in_home[0] = 0;
    if (shortcut_paths(name, menu_folder, menu_link, desktop_link)
        && (length = strlen(desktop_link)) > 4 && length + 5 < MAX_PATH * 2) {
        strcpy(beside, desktop_link);
        strcpy(beside + length - 4, ".desktop");
    }
    if (wine_home(home) && strlen(home) + strlen(name) + 20 < MAX_PATH * 2)
        sprintf(in_home, "%s\\Desktop\\%s.desktop", home, name);
    return beside[0] || in_home[0];
}

/*
 * fix_wine_prefix_text - puts the Wine folder right in a .desktop file's
 * text: if its WINEPREFIX="V" has V = P/dosdevices/x:T with P ending in
 * T (drive x: leads to the folder D, P = D + T), every "P/dosdevices/x:"
 * in the text becomes D, so WINEPREFIX="P" and any other path through
 * that letter is the real one too.
 * In: text, NUL-terminated (it only gets shorter). Returns 1 if changed.
 */
static int fix_wine_prefix_text(char *text)
{
    static const char key[] = "WINEPREFIX=\"", devices[] = "/dosdevices/";
    char bad[ENTRY_MAX_SIZE / 4], good[ENTRY_MAX_SIZE / 4];
    const char *value = strstr(text, key), *end, *mark, *tail;
    size_t prefix_len, tail_len, bad_len, good_len;
    char *at;
    int changed = 0;

    if (!value) return 0;
    value += sizeof key - 1;
    end = strchr(value, '"');
    mark = strstr(value, devices);
    if (!end || !mark || mark > end || mark == value) return 0;
    prefix_len = (size_t)(mark - value);                    /* P */
    tail = mark + sizeof devices - 1;
    if (!((tail[0] >= 'a' && tail[0] <= 'z') || (tail[0] >= 'A' && tail[0] <= 'Z'))
        || tail[1] != ':')
        return 0;
    tail += 2;                                              /* T */
    tail_len = (size_t)(end - tail);
    if (tail_len == 0 || tail[0] != '/' || tail_len > prefix_len
        || memcmp(value + prefix_len - tail_len, tail, tail_len) != 0)
        return 0;                                           /* not P = D + T */
    bad_len = (size_t)(tail - value);                       /* P/dosdevices/x: */
    good_len = prefix_len - tail_len;                       /* D ("" for /) */
    if (bad_len >= sizeof bad) return 0;
    memcpy(bad, value, bad_len);
    bad[bad_len] = 0;
    memcpy(good, value, good_len);
    good[good_len] = 0;
    while ((at = strstr(text, bad)) != NULL) {              /* shorter: fits */
        memmove(at + good_len, at + bad_len, strlen(at + bad_len) + 1);
        memcpy(at, good, good_len);
        changed = 1;
    }
    return changed;
}

/*
 * fix_wine_entry - fix_wine_prefix_text on the .desktop file at path,
 * written back in place (same file, so its mode and GNOME's "trusted"
 * mark stay). A missing file is left alone. Returns 1 if it was fixed.
 */
static int fix_wine_entry(const char *path)
{
    static char text[ENTRY_MAX_SIZE + 1];
    HANDLE file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD size, done;
    int fixed = 0;
    if (file == INVALID_HANDLE_VALUE) return 0;
    size = GetFileSize(file, NULL);
    if (size != INVALID_FILE_SIZE && size <= ENTRY_MAX_SIZE
        && ReadFile(file, text, size, &done, NULL) && done == size) {
        text[size] = 0;
        if (strlen(text) == size && fix_wine_prefix_text(text)) {
            size = (DWORD)strlen(text);
            LARGE_INTEGER zero;
            zero.QuadPart = 0;
            fixed = SetFilePointerEx(file, zero, NULL, FILE_BEGIN)
                    && WriteFile(file, text, size, &done, NULL) && done == size
                    && SetEndOfFile(file);
        }
    }
    CloseHandle(file);
    return fixed;
}

/*
 * fix_wine_entries - after the shortcuts of application 'name' were made
 * under Wine: waits for winemenubuilder to finish, then fixes the menu
 * entry ($XDG_DATA_HOME or ~/.local/share, applications/wine/Programs/
 * USB2LT48/<name>.desktop) and, with a desktop shortcut, the desktop icon
 * (<name>.desktop beside the .lnk, which Wine's desktop folder links to
 * ~/Desktop, or in ~/Desktop). Entries already right are not touched;
 * with menus turned off in Wine there are none, and nothing is done.
 * Run only once the program that made the shortcuts has ended: Wine
 * writes the entries after that. Returns how many it fixed.
 */
static int fix_wine_entries(const char *name, int desktop)
{
    char data[MAX_PATH], path[MAX_PATH * 2], beside[MAX_PATH * 2], in_home[MAX_PATH * 2];
    DWORD start = GetTickCount();
    int fixed = 0;

    while (menu_builder_running() && GetTickCount() - start < MENU_BUILDER_WAIT_MS)
        Sleep(100);
    if (wine_data_folder(data) && strlen(data) + strlen(name) + 64 < sizeof path) {
        sprintf(path, "%s\\applications\\wine\\Programs\\" VENDOR_FOLDER "\\%s.desktop", data, name);
        fixed += fix_wine_entry(path);
    }
    if (desktop && wine_desktop_entries(name, beside, in_home)) {
        if (beside[0]) fixed += fix_wine_entry(beside);
        if (in_home[0]) fixed += fix_wine_entry(in_home);  /* nothing left to fix if the same file */
    }
    return fixed;
}

/*
 * fix_wine_entries_after - the --fix-wine-entries step: waits for process
 * parent_pid (setup, which made the shortcuts) to end, then
 * fix_wine_entries. winemenubuilder writes the entries only once the
 * program that saved the .lnk has ended, so setup cannot fix them itself.
 * Returns 0.
 */
static int fix_wine_entries_after(const char *name, int desktop, DWORD parent_pid)
{
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, parent_pid);
    if (parent) {
        WaitForSingleObject(parent, INFINITE);  /* its last dialog may stay open */
        CloseHandle(parent);
    }
    fix_wine_entries(name, desktop);
    return 0;
}

/*
 * start_wine_entry_fix - starts program (the installed copy of setup)
 * with --fix-wine-entries for application 'name', to run after this
 * process has ended. Returns 0 if it could not be started (the entries
 * may then need fixing by hand, docs/linux.md).
 */
static int start_wine_entry_fix(const char *program, const char *name, int desktop)
{
    char command[MAX_PATH * 3], temp_folder[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    if (strlen(program) + strlen(name) + 64 >= sizeof command) return 0;
    sprintf(command, "\"%s\" --fix-wine-entries \"%s\" %d %lu", program, name, desktop ? 1 : 0,
            GetCurrentProcessId());
    GetTempPathA(sizeof temp_folder, temp_folder);  /* not the install folder: uninstall removes it */
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessA(NULL, command, NULL, NULL, FALSE, 0, NULL, temp_folder, &si, &pi))
        return 0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

/*
 * file_has - 1 if the file at path (at most ENTRY_MAX_SIZE bytes) starts
 * with start and has needle in it.
 */
static int file_has(const char *path, const char *start, const char *needle)
{
    static char text[ENTRY_MAX_SIZE + 1];
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD size, done;
    int found = 0;
    if (file == INVALID_HANDLE_VALUE) return 0;
    size = GetFileSize(file, NULL);
    if (size != INVALID_FILE_SIZE && size <= ENTRY_MAX_SIZE
        && ReadFile(file, text, size, &done, NULL) && done == size) {
        text[size] = 0;
        found = strncmp(text, start, strlen(start)) == 0 && strstr(text, needle) != NULL;
    }
    CloseHandle(file);
    return found;
}

/*
 * is_wine_entry - 1 if the file at path is a .desktop file Wine wrote:
 * it starts with [Desktop Entry] and has a WINEPREFIX= in it.
 */
static int is_wine_entry(const char *path)
{
    return file_has(path, "[Desktop Entry]", "WINEPREFIX=");
}

/*
 * wine_config_folder - the folder that holds winemenubuilder's .menu files
 * (menus\applications-merged): $XDG_CONFIG_HOME (a Linux path), else
 * ~/.config, as a Windows path (MAX_PATH). Returns 0 if Wine does not give
 * the home folder.
 */
static int wine_config_folder(char *out)
{
    char home[MAX_PATH], unix_config[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("XDG_CONFIG_HOME", unix_config, sizeof unix_config);
    if (n > 0 && n < sizeof unix_config - 8 && unix_config[0] == '/') {
        char *c;
        sprintf(out, "\\\\?\\unix%s", unix_config);
        for (c = out + 4; *c; c++) if (*c == '/') *c = '\\';
        return 1;
    }
    if (!wine_home(home) || strlen(home) + 9 >= MAX_PATH) return 0;
    sprintf(out, "%s\\.config", home);
    return 1;
}

/*
 * remove_recorded_wine_files - winemenubuilder records each file it
 * writes for a shortcut under HKCU\Software\Wine\MenuFiles: the value's
 * name is the file (\\?\Z:\home\you\...\<name>.desktop or .menu, through
 * whatever drive letter it used), its data the .lnk it came from. Deletes
 * the files made from link, and their values. Returns how many.
 */
static int remove_recorded_wine_files(const char *link)
{
    char file[MAX_PATH * 2], from[MAX_PATH * 2];
    DWORD i = 0, file_size, from_size, type;
    HKEY key;
    int removed = 0;

    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Wine\\MenuFiles", 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return 0;
    for (;;) {
        file_size = sizeof file;
        from_size = sizeof from - 1;
        if (RegEnumValueA(key, i, file, &file_size, NULL, &type, (BYTE *)from, &from_size)
            != ERROR_SUCCESS)
            break;
        from[from_size] = 0;
        if (type == REG_SZ && _stricmp(from, link) == 0) {
            DeleteFileA(file);
            removed++;
            if (RegDeleteValueA(key, file) == ERROR_SUCCESS)
                continue;                   /* the next value moves to index i */
        }
        i++;
    }
    RegCloseKey(key);
    return removed;
}

/*
 * remove_wine_entries - under Wine, once uninstall has removed the
 * shortcuts of application 'name': removes what Wine made of them. The
 * menu entry and .menu file are recorded by Wine
 * (remove_recorded_wine_files; Wine's own "winemenubuilder -r" does the
 * same for every program, but in a test its records were gone and the
 * files still there when its process had ended, so it is not used). The
 * menu entry is also looked for where Wine writes it, in case the
 * recorded path went through a drive letter Wine no longer has; so is
 * the .menu file, if it is Wine's and names this entry (left behind in
 * "Linux walkthrough 3"). The desktop icon is not recorded: it is removed if it is Wine's entry,
 * like the menu entry found by place. The menu's USB2LT48 folder and its
 * .directory file go once the folder is empty (no other application of
 * ours left). Wine's shared wine-Programs / wine-wine .directory files
 * stay. (docs/notes/usb2lpt-findings.md, "Uninstall leaves Wine's menu
 * entry")
 */
static void remove_wine_entries(const char *name)
{
    char menu_folder[MAX_PATH], menu_link[MAX_PATH], desktop_link[MAX_PATH];
    char data[MAX_PATH], path[MAX_PATH * 2], beside[MAX_PATH * 2], in_home[MAX_PATH * 2];

    if (shortcut_paths(name, menu_folder, menu_link, desktop_link)) {
        remove_recorded_wine_files(menu_link);
        remove_recorded_wine_files(desktop_link);
    }
    if (wine_desktop_entries(name, beside, in_home)) {
        if (beside[0] && is_wine_entry(beside)) DeleteFileA(beside);
        if (in_home[0] && is_wine_entry(in_home)) DeleteFileA(in_home);
    }
    if (wine_data_folder(data) && strlen(data) + strlen(name) + 64 < sizeof path) {
        sprintf(path, "%s\\applications\\wine\\Programs\\" VENDOR_FOLDER "\\%s.desktop", data, name);
        if (is_wine_entry(path)) DeleteFileA(path);
        sprintf(path, "%s\\applications\\wine\\Programs\\" VENDOR_FOLDER, data);
        if (RemoveDirectoryA(path) || GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
            sprintf(path, "%s\\desktop-directories\\wine-Programs-" VENDOR_FOLDER ".directory", data);
            DeleteFileA(path);
        }
    }
    if (wine_config_folder(data) && strlen(data) + strlen(name) + 64 < sizeof path) {
        char entry[MAX_PATH];
        sprintf(path, "%s\\menus\\applications-merged\\wine-Programs-" VENDOR_FOLDER "-%s.menu",
                data, name);
        if (strlen(name) + 64 < sizeof entry) {
            sprintf(entry, "<Filename>wine-Programs-" VENDOR_FOLDER "-%s.desktop</Filename>", name);
            if (file_has(path, "<!DOCTYPE Menu", entry)) DeleteFileA(path);
        }
    }
}

/* set_string / set_dword - one value under an open key. */
static void set_string(HKEY key, const char *value_name, const char *text)
{
    RegSetValueExA(key, value_name, 0, REG_SZ, (const BYTE *)text, (DWORD)strlen(text) + 1);
}

static void set_dword(HKEY key, const char *value_name, DWORD value)
{
    RegSetValueExA(key, value_name, 0, REG_DWORD, (const BYTE *)&value, sizeof value);
}

/*
 * register_uninstall - the entry in Add/Remove Programs for this user.
 * Returns 0 on failure.
 */
static int register_uninstall(const char *name, const char *folder, const char *program,
                              DWORD size_kb)
{
    char key_name[MAX_PATH], text[MAX_PATH * 2], setup[MAX_PATH], icon[MAX_PATH];
    HKEY key;

    sprintf(key_name, "%s%s", UNINSTALL_KEY, name);
    if (!join_path(setup, folder, SETUP_COPY_NAME) || !join_path(icon, folder, program))
        return 0;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, key_name, 0, NULL, 0, KEY_SET_VALUE, NULL,
                        &key, NULL) != ERROR_SUCCESS)
        return 0;
    sprintf(text, "%s (USB2LT48)", name);
    set_string(key, "DisplayName", text);
    sprintf(text, "\"%s\" --uninstall", setup);
    set_string(key, "UninstallString", text);
    set_string(key, "InstallLocation", folder);
    set_string(key, "DisplayIcon", icon);
    set_string(key, "Publisher", PUBLISHER);
    set_string(key, "DisplayVersion", U48_VER_TEXT);
    set_dword(key, "VersionMajor", U48_VER_MAJOR);
    set_dword(key, "VersionMinor", U48_VER_MINOR);
    set_dword(key, "NoModify", 1);
    set_dword(key, "NoRepair", 1);
    set_dword(key, "EstimatedSize", size_kb);
    RegCloseKey(key);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Install                                                             */
/* ------------------------------------------------------------------ */

/* One file to install, held in memory until everything has unpacked. */
typedef struct {
    char name[IS3_MAX_PATH];     /* relative to the install folder */
    BYTE *data;                  /* malloc'd, or embedded (owned 0) */
    DWORD size;
    WORD dos_date, dos_time;
    int owned;
} InstallFile;

typedef struct {
    InstallFile files[MAX_INSTALL_FILES];
    int count;
    const KnownApplication *application;
} InstallSet;

static void free_install_set(InstallSet *set)
{
    int i;
    for (i = 0; i < set->count; i++)
        if (set->files[i].owned) free(set->files[i].data);
    set->count = 0;
}

/*
 * add_file - append one file to the set. Returns 0 if the set is full.
 */
static int add_file(InstallSet *set, const char *name, BYTE *data, DWORD size,
                    WORD dos_date, WORD dos_time, int owned)
{
    InstallFile *f;
    if (set->count >= MAX_INSTALL_FILES || strlen(name) >= IS3_MAX_PATH) return 0;
    f = &set->files[set->count++];
    strcpy(f->name, name);
    f->data = data;
    f->size = size;
    f->dos_date = dos_date;
    f->dos_time = dos_time;
    f->owned = owned;
    return 1;
}

/*
 * choose_installer - the file-open dialog. Returns 0 if cancelled.
 */
static int choose_installer(char *path)
{
    OPENFILENAMEA dialog;
    memset(&dialog, 0, sizeof dialog);
    path[0] = 0;
    dialog.lStructSize = sizeof dialog;
    dialog.lpstrFilter = "Programs (*.exe)\0*.exe\0All files (*.*)\0*.*\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrTitle = "Select the original LabTool-48 or DataMan-48 installer";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    return GetOpenFileNameA(&dialog);
}

/*
 * unpack_application - find the application in the installer's archives
 * and unpack all of its Group1 files into set (nothing written yet).
 * Returns 0 after a message box saying what was found.
 */
static int unpack_application(const char *installer, InstallSet *set)
{
    char report_text[REPORT_SIZE];
    Is3Report report;
    Is3Input input;
    Is3Archive archives[IS3_MAX_ARCHIVES];
    int count, a, k, good = 1;
    WORD f;

    memset(&report, 0, sizeof report);
    report.text = report_text;
    report.text_size = sizeof report_text;
    report_text[0] = 0;

    if (!is3_read_file(installer, &input, &report)) {
        message(MB_ICONERROR, "%s", report_text);
        return 0;
    }
    count = is3_find_archives(&input, archives, &report);
    if (!count) {
        message(MB_ICONERROR,
                "%s\n\nis not an InstallShield 3 installer: no archive was found in it.\n\n%s"
                "\nRun lt48_extract --probe on it (usb2lt48_tools.zip) to see what it is.",
                installer, report_text);
        is3_free_file(&input);
        return 0;
    }

    /* which application: the known program in Group1 */
    set->application = NULL;
    for (a = 0; a < count && !set->application; a++)
        for (f = 0; f < archives[a].file_count && !set->application; f++) {
            const Is3File *e = &archives[a].files[f];
            if (!is3_in_group(e, IS3_DEFAULT_GROUP)) continue;
            for (k = 0; k < (int)(sizeof known_applications / sizeof known_applications[0]); k++)
                if (_stricmp(e->path + e->name_at, known_applications[k].program) == 0)
                    set->application = &known_applications[k];
        }
    if (!set->application) {
        message(MB_ICONERROR,
                "%s\n\nholds %d InstallShield 3 archive(s), but no LT48WDR.exe or "
                "DatamanWDR.exe in its directory " IS3_DEFAULT_GROUP ".\n\n"
                "Run lt48_extract --list on it (usb2lt48_tools.zip) to see what it holds.",
                installer, count);
        is3_free_archives(archives, count);
        is3_free_file(&input);
        return 0;
    }

    for (a = 0; a < count && good; a++)
        for (f = 0; f < archives[a].file_count && good; f++) {
            const Is3File *e = &archives[a].files[f];
            const char *name = e->path + e->name_at;
            BYTE *data;
            if (!is3_in_group(e, IS3_DEFAULT_GROUP)) continue;
            if (!is3_safe_relative_path(name) || !_stricmp(name, SHIM_DLL_NAME)
                || !_stricmp(name, SETUP_COPY_NAME) || !_stricmp(name, MANIFEST_NAME)) {
                message(MB_ICONERROR, "The installer holds a file named \"%s\", which "
                        "cannot be installed safely.", e->path);
                good = 0;
                break;
            }
            data = is3_unpack(&input, &archives[a], e, &report);
            if (!data || !add_file(set, name, data, e->size, e->dos_date, e->dos_time, 1)) {
                message(MB_ICONERROR, "A file of the application could not be unpacked:\n\n%s",
                        data ? "too many files" : report_text);
                free(data);
                good = 0;
            }
        }
    is3_free_archives(archives, count);
    is3_free_file(&input);
    return good;
}

/*
 * write_manifest - the list of what was installed, for the uninstaller.
 * Returns 0 on failure.
 */
static int write_manifest(const char *folder, const InstallSet *set, int desktop)
{
    char path[MAX_PATH];
    FILE *out;
    int i;
    if (!join_path(path, folder, MANIFEST_NAME) || (out = fopen(path, "w")) == NULL) return 0;
    fprintf(out, "%s\nname=%s\nprogram=%s\ndesktop=%d\n", MANIFEST_HEADER,
            set->application->name, set->application->program, desktop);
    for (i = 0; i < set->count; i++) fprintf(out, "file=%s\n", set->files[i].name);
    fprintf(out, "file=%s\n", SETUP_COPY_NAME);
    return fclose(out) == 0;
}

/*
 * copy_setup - put this program into the folder as the uninstaller
 * (unless it already runs from there). Returns 0 on failure.
 */
static int copy_setup(const char *folder)
{
    char self[MAX_PATH], target[MAX_PATH];
    own_path(self);
    if (!join_path(target, folder, SETUP_COPY_NAME)) return 0;
    if (_stricmp(self, target) == 0) return 1;
    return CopyFileA(self, target, FALSE);
}

/*
 * driver_ok_to_continue - tell the user when the USB2LPT driver or the
 * adapter is not ready. The software can still be installed (the driver
 * can come later), so this only warns.
 * Returns 0 if the user chose to stop.
 */
static int driver_ok_to_continue(Usb2lptDriverState state)
{
    static const char continue_text[] =
        "\n\nYou can install the LT48 software now anyway and the driver later.";
    const char *text;

    switch (state) {
    case USB2LPT_DRIVER_READY:
        return 1;
    case USB2LPT_DRIVER_NO_ADAPTER:
        message(MB_ICONINFORMATION, "The USB2LPT driver is installed. No USB2LPT adapter "
                "is plugged in at the moment; plug it in before you start the software.");
        return 1;
    case USB2LPT_DRIVER_UNSUPPORTED_ADAPTER:
        text = "A USB2LPT adapter is plugged in, but not the version USB2LT48 works "
               "with (the high-speed one with the Cypress FX2 chip, CY7C68013A).";
        break;
    case USB2LPT_DRIVER_ADAPTER_NOT_WORKING:
        text = "A USB2LPT adapter is plugged in and has its driver, but Windows reports "
               "that it is not working. Look at it in Device Manager, or unplug it and "
               "plug it in again.";
        break;
    case USB2LPT_DRIVER_NOT_FOR_ADAPTER:
        text = "A USB2LPT adapter is plugged in, but its driver is not installed (Device "
               "Manager shows it without a driver, or with another one).\n\nInstall the "
               "USB2LPT driver (usb2lpt.inf, from the adapter's maker, haftmann#software) "
               "for it.";
        break;
    default:
        text = "The USB2LPT driver does not seem to be installed on this computer, and no "
               "USB2LPT adapter is plugged in.\n\nThe LT48 software reaches the programmer "
               "through that driver. Install it (usb2lpt.inf, from the adapter's maker, "
               "haftmann#software) and plug in the adapter.";
        break;
    }
    return message(MB_ICONWARNING | MB_OKCANCEL, "%s%s", text, continue_text) == IDOK;
}

/*
 * install - the whole install. Returns the process exit code.
 */
static int install(const char *installer_given)
{
    static InstallSet set;
    char installer[MAX_PATH], folder[MAX_PATH], path[MAX_PATH], launcher_name[MAX_PATH];
    char menu_folder[MAX_PATH], menu_link[MAX_PATH], desktop_link[MAX_PATH], text[MAX_PATH];
    Is3Report report;
    char report_text[REPORT_SIZE];
    const BYTE *dll, *launcher;
    DWORD dll_size, launcher_size, total = 0;
    int i, desktop;
    const char *name;
    Usb2lptDriverState driver;

    dll = embedded(IDR_SHIM_DLL, &dll_size);
    launcher = embedded(IDR_LAUNCHER, &launcher_size);
    if (!dll || !launcher || !is3_self_test()) {
        message(MB_ICONERROR, "This setup program is damaged (embedded files or "
                "decompressor check). Build it again with tools\\build_setup.cmd.");
        return 1;
    }

    if (!installer_given && quiet) {
        message(MB_ICONERROR, "--quiet needs --installer FILE");
        return 2;
    }
    if (!installer_given)
        message(MB_ICONINFORMATION,
                "This installs the LT48 programmer software (LabTool-48 or DataMan-48) "
                "with USB2LT48, so that it works through a USB2LPT adapter.%s\n\n"
                "You need the original installer of the software. Its files are taken "
                "out of it; it is not run, and its old drivers are not installed.\n\n"
                "Select the installer in a moment.",
                under_wine ? " Under Wine it reaches the adapter through the LT48 server "
                             "(lt48d); no USB2LPT driver is needed." : "");
    if (under_wine) {
        driver = USB2LPT_DRIVER_READY;          /* the LT48 server's job under Wine */
    } else {
        usb2lpt_accept_hwids_from_environment();
        driver = usb2lpt_driver_state();
        if (!driver_ok_to_continue(driver)) return 1;
    }
    if (installer_given) {
        if (!GetFullPathNameA(installer_given, MAX_PATH, installer, NULL)) return 1;
    } else if (!choose_installer(installer)) {
        return 1;
    }
    if (!unpack_application(installer, &set)) {
        free_install_set(&set);
        return 1;
    }
    name = set.application->name;

    if (!install_folder(name, folder)
        || !shortcut_paths(name, menu_folder, menu_link, desktop_link)) {
        message(MB_ICONERROR, "The system did not give this user's program folders.");
        free_install_set(&set);
        return 1;
    }
    if (message(MB_ICONQUESTION | MB_OKCANCEL,
                under_wine
                ? "Found %s (%d files).\n\nIt will be installed in your Wine folder (no sudo "
                  "needed), in\n\n%s\n\nwith an entry in your applications menu under "
                  VENDOR_FOLDER "."
                : "Found %s (%d files).\n\nIt will be installed for you (no administrator "
                  "rights needed) in\n\n%s\n\nwith a shortcut in the Start menu under "
                  VENDOR_FOLDER ".", name, set.count, shown_path(folder)) != IDOK) {
        free_install_set(&set);
        return 1;
    }
    desktop = message(MB_ICONQUESTION | MB_YESNO,
                      "Also put a shortcut to %s on the desktop?", name) == IDYES;

    /* the shim and the launcher, named after the application */
    sprintf(launcher_name, "%s.exe", name);
    if (!add_file(&set, SHIM_DLL_NAME, (BYTE *)dll, dll_size, 0, 0, 0)
        || !add_file(&set, launcher_name, (BYTE *)launcher, launcher_size, 0, 0, 0)) {
        message(MB_ICONERROR, "Too many files.");
        free_install_set(&set);
        return 1;
    }

    memset(&report, 0, sizeof report);
    report.text = report_text;
    report.text_size = sizeof report_text;
    report_text[0] = 0;
    for (i = 0; i < set.count; i++) {
        const InstallFile *f = &set.files[i];
        if (!join_path(path, folder, f->name)
            || !is3_write_file(path, f->data, f->size, f->dos_date, f->dos_time, 1, &report)) {
            message(MB_ICONERROR, "Installing failed:\n\n%s\n\nIf %s is running, close it "
                    "and run setup again.", report_text[0] ? report_text : f->name, name);
            free_install_set(&set);
            return 1;
        }
        total += f->size;
    }
    if (!copy_setup(folder) || !write_manifest(folder, &set, desktop)) {
        message(MB_ICONERROR, "Could not write the uninstaller into\n%s", shown_path(folder));
        free_install_set(&set);
        return 1;
    }

    /* shortcuts start the launcher, with the application's icon */
    CoInitialize(NULL);
    join_path(path, folder, launcher_name);
    join_path(text, folder, set.application->program);
    CreateDirectoryA(menu_folder, NULL);
    if (!make_shortcut(menu_link, path, folder, text, "Starts the LT48 software with USB2LT48")
        || (desktop && !make_shortcut(desktop_link, path, folder, text,
                                      "Starts the LT48 software with USB2LT48")))
        message(MB_ICONWARNING, under_wine ? "A shortcut could not be made. Start %s with\n"
                "wine \"%s\"" : "A shortcut could not be made. Start %s from\n%s",
                name, shown_path(path));
    CoUninitialize();
    if (under_wine) {                           /* Wine writes its menu entries after we end */
        join_path(text, folder, SETUP_COPY_NAME);
        start_wine_entry_fix(text, name, desktop);
    }
    if (!register_uninstall(name, folder, set.application->program, total / 1024 + 1))
        message(MB_ICONWARNING, under_wine
                ? "The entry in Wine's uninstaller (wine uninstaller) could not be made."
                : "The Add/Remove Programs entry could not be made.");
    free_install_set(&set);

    join_path(path, folder, launcher_name);
    if ((under_wine
         ? message(MB_ICONINFORMATION | MB_YESNO,
                   "%s is installed. Start it from your applications menu (Wine, "
                   VENDOR_FOLDER ")%s, or with\nwine \"%s\"\n\nStart the LT48 server "
                   "(lt48d) before it (docs/linux.md).\n\nStart it now?",
                   name, desktop ? " or the desktop" : "", shown_path(path))
         : message(MB_ICONINFORMATION | MB_YESNO,
                   "%s is installed. Start it from the Start menu (" VENDOR_FOLDER ")%s.\n\n%s"
                   "Start it now?", name, desktop ? " or the desktop" : "",
                   driver == USB2LPT_DRIVER_READY ? ""
                   : "Install the USB2LPT driver and plug in the adapter before you start it.\n\n"))
        == IDYES) {
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        sprintf(text, "\"%s\"", path);
        if (CreateProcessA(NULL, text, NULL, NULL, FALSE, 0, NULL, folder, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Uninstall                                                           */
/* ------------------------------------------------------------------ */

/* What an install wrote, read back from its manifest. */
typedef struct {
    char name[MAX_PATH];
    int desktop;
    char files[MAX_INSTALL_FILES][IS3_MAX_PATH];
    int count;
} Manifest;

/*
 * read_manifest - read and check FOLDER\usb2lt48_installed.txt.
 * Returns 0 if missing or not one of ours.
 */
static int read_manifest(const char *folder, Manifest *m)
{
    char path[MAX_PATH], line[IS3_MAX_PATH + 16];
    FILE *in;
    int ok = 0;

    memset(m, 0, sizeof *m);
    if (!join_path(path, folder, MANIFEST_NAME) || (in = fopen(path, "r")) == NULL) return 0;
    if (fgets(line, sizeof line, in) && strncmp(line, MANIFEST_HEADER,
                                                strlen(MANIFEST_HEADER)) == 0) {
        ok = 1;
        while (fgets(line, sizeof line, in)) {
            line[strcspn(line, "\r\n")] = 0;
            if (strncmp(line, "name=", 5) == 0) strcpy(m->name, line + 5);
            else if (strncmp(line, "desktop=", 8) == 0) m->desktop = atoi(line + 8);
            else if (strncmp(line, "file=", 5) == 0 && m->count < MAX_INSTALL_FILES
                     && is3_safe_relative_path(line + 5))
                strcpy(m->files[m->count++], line + 5);
        }
    }
    fclose(in);
    return ok && is_known_name(m->name);
}

/*
 * delete_self_later - remove this temporary copy once it has ended (a
 * hidden cmd waits a moment, then deletes it).
 */
static void delete_self_later(void)
{
    char self[MAX_PATH], command[MAX_PATH * 2 + 128], comspec[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    own_path(self);
    if (!GetEnvironmentVariableA("ComSpec", comspec, sizeof comspec)) strcpy(comspec, "cmd.exe");
    sprintf(command, "\"%s\" /c ping -n 3 127.0.0.1 >nul & del /f /q \"%s\"", comspec, self);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessA(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

/*
 * uninstall_start - --uninstall: confirm, then hand over to a temporary
 * copy (this file cannot delete itself while it runs).
 * Returns the process exit code.
 */
static int uninstall_start(void)
{
    char self[MAX_PATH], folder[MAX_PATH], temp_folder[MAX_PATH], temp_copy[MAX_PATH];
    char command[MAX_PATH * 3], *slash;
    static Manifest m;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    own_path(self);
    strcpy(folder, self);
    slash = strrchr(folder, '\\');
    if (slash) *slash = 0;
    if (!read_manifest(folder, &m)) {
        join_path(temp_copy, folder, MANIFEST_NAME);
        message(MB_ICONERROR, "Nothing to uninstall: %s is missing.", shown_path(temp_copy));
        return 1;
    }
    if (message(MB_ICONQUESTION | MB_OKCANCEL,
                "Remove %s (USB2LT48) from %s?\n\n"
                "Files you saved yourself in\n%s\nare kept.", m.name,
                under_wine ? "your Wine folder" : "this computer", shown_path(folder)) != IDOK)
        return 1;
    GetTempPathA(sizeof temp_folder, temp_folder);
    sprintf(command, "usb2lt48_uninstall_%lu.exe", GetCurrentProcessId());
    if (!join_path(temp_copy, temp_folder, command) || !CopyFileA(self, temp_copy, FALSE)) {
        message(MB_ICONERROR, "Could not copy the uninstaller to %s", shown_path(temp_folder));
        return 1;
    }
    sprintf(command, "\"%s\" --uninstall-from \"%s\" %lu%s", temp_copy, folder,
            GetCurrentProcessId(), quiet ? " --quiet" : "");
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessA(NULL, command, NULL, NULL, FALSE, 0, NULL, temp_folder, &si, &pi)) {
        message(MB_ICONERROR, "Could not start the uninstaller.");
        DeleteFileA(temp_copy);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

/*
 * forget_adapters - removes the adapters the shim remembered for the
 * installed programs (shim/u48_usb.c), and the keys if nothing is left.
 */
static void forget_adapters(const char *folder, const Manifest *m)
{
    char path[MAX_PATH];
    DWORD values = 1;
    HKEY key;
    int i;

    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\USB2LT48\\Adapters", 0,
                      KEY_SET_VALUE | KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return;
    for (i = 0; i < m->count; i++)
        if (join_path(path, folder, m->files[i])) RegDeleteValueA(key, path);
    if (RegQueryInfoKeyA(key, NULL, NULL, NULL, NULL, NULL, NULL, &values, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
        values = 1;
    RegCloseKey(key);
    if (values) return;
    RegDeleteKeyA(HKEY_CURRENT_USER, "Software\\USB2LT48\\Adapters");
    /* the parent too, if it is empty */
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\USB2LT48", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return;
    {
        DWORD subkeys = 1;
        if (RegQueryInfoKeyA(key, NULL, NULL, NULL, &subkeys, NULL, NULL, &values, NULL, NULL, NULL, NULL)
            != ERROR_SUCCESS) subkeys = 1;
        RegCloseKey(key);
        if (!subkeys && !values) RegDeleteKeyA(HKEY_CURRENT_USER, "Software\\USB2LT48");
    }
}

/*
 * uninstall_finish - --uninstall-from: remove what the manifest lists,
 * the shortcuts and the entry. Keeps the manifest and the entry if a
 * file could not be removed, so it can be tried again.
 * Returns the process exit code.
 */
static int uninstall_finish(const char *folder, DWORD parent_pid)
{
    static Manifest m;
    char path[MAX_PATH], menu_folder[MAX_PATH], menu_link[MAX_PATH], desktop_link[MAX_PATH];
    char key_name[MAX_PATH], vendor[MAX_PATH], *slash;
    HANDLE parent;
    int i, failed = 0;

    parent = OpenProcess(SYNCHRONIZE, FALSE, parent_pid);
    if (parent) {
        WaitForSingleObject(parent, PARENT_WAIT_MS);
        CloseHandle(parent);
    }
    if (!read_manifest(folder, &m)) {
        join_path(path, folder, MANIFEST_NAME);
        message(MB_ICONERROR, "Nothing to uninstall: %s is missing.", shown_path(path));
        delete_self_later();
        return 1;
    }
    for (i = 0; i < m.count; i++) {
        if (!join_path(path, folder, m.files[i])) continue;
        if (!DeleteFileA(path) && GetLastError() != ERROR_FILE_NOT_FOUND
            && GetLastError() != ERROR_PATH_NOT_FOUND)
            failed++;
    }
    if (failed) {
        message(MB_ICONERROR, "%d file(s) in\n%s\ncould not be removed. If %s is running, "
                "close it and uninstall again.", failed, shown_path(folder), m.name);
        delete_self_later();
        return 1;
    }
    if (shortcut_paths(m.name, menu_folder, menu_link, desktop_link)) {
        DeleteFileA(menu_link);
        RemoveDirectoryA(menu_folder);          /* only if empty */
        if (m.desktop) DeleteFileA(desktop_link);
    }
    if (under_wine) remove_wine_entries(m.name);
    sprintf(key_name, "%s%s", UNINSTALL_KEY, m.name);
    RegDeleteKeyA(HKEY_CURRENT_USER, key_name);
    forget_adapters(folder, &m);
    join_path(path, folder, MANIFEST_NAME);
    DeleteFileA(path);
    if (RemoveDirectoryA(folder)) {
        strcpy(vendor, folder);                 /* ...\Programs\USB2LT48, if empty */
        slash = strrchr(vendor, '\\');
        if (slash) {
            *slash = 0;
            RemoveDirectoryA(vendor);
        }
        message(MB_ICONINFORMATION, "%s (USB2LT48) has been removed.", m.name);
    } else {
        message(MB_ICONINFORMATION, "%s (USB2LT48) has been removed. Files you saved "
                "yourself are still in\n%s", m.name, shown_path(folder));
    }
    delete_self_later();
    return 0;
}

int main(int argc, char **argv)
{
    under_wine = running_under_wine();
    if (argc > 1 && strcmp(argv[argc - 1], "--quiet") == 0) {
        quiet = 1;
        argc--;
    }
    if (argc == 2 && strcmp(argv[1], "--uninstall") == 0) return uninstall_start();
    if (argc == 4 && strcmp(argv[1], "--uninstall-from") == 0)
        return uninstall_finish(argv[2], (DWORD)strtoul(argv[3], NULL, 10));
    if (argc == 5 && strcmp(argv[1], "--fix-wine-entries") == 0)
        return fix_wine_entries_after(argv[2], atoi(argv[3]), (DWORD)strtoul(argv[4], NULL, 10));
    if (argc == 3 && strcmp(argv[1], "--installer") == 0) return install(argv[2]);
    if (argc == 2 && strcmp(argv[1], "--check-driver") == 0) {
        if (under_wine) {
            message(MB_ICONINFORMATION, "Under Wine no USB2LPT driver is needed: the LT48 server "
                    "(lt48d) drives the adapter (docs/linux.md).");
            return 0;
        }
        usb2lpt_accept_hwids_from_environment();
        return driver_ok_to_continue(usb2lpt_driver_state()) ? 0 : 1;
    }
    if (argc == 1) return install(NULL);
    message(MB_ICONERROR, "usage: usb2lt48_setup [--installer FILE] [--quiet]\n"
            "       usb2lt48_setup --uninstall [--quiet]\n"
            "       usb2lt48_setup --check-driver [--quiet]");
    return 2;
}
