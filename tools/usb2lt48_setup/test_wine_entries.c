/*
 * test_wine_entries - tests setup's repair of the Wine folder in the menu
 * entries Wine writes for its shortcuts (fix_wine_prefix_text,
 * fix_wine_entries in usb2lt48_setup.c, which this file includes).
 *
 * Usage: test_wine_entries [--keep | --no-records]
 *   Always: the text repair on known good and bad .desktop lines.
 *   Under Wine also: makes a menu and a desktop shortcut named
 *   "USB2LT48 entry test" to this program and starts its second step as
 *   setup does (--fix-wine-entries, which this program takes like setup).
 *   Wine writes the .desktop files once this process has ended; the
 *   second step then repairs them, prints and checks them, and removes the
 *   shortcuts and Wine's files as uninstall does (remove_wine_entries),
 *   checking they are gone (--keep leaves them all; --no-records first
 *   drops Wine's records of the files, so they must be found by their
 *   places, as when a record names a drive letter that is gone). Its output
 *   comes after the first step's; wait for it with "$WINESERVER -w".
 *   To see a bad path made and repaired, give the test Wine folder a
 *   second drive letter for /:  ln -s / "$WINEPREFIX/dosdevices/e:"
 *
 * Build (from the repository root, Windows):
 *   tools\msvc.cmd x86 cl /nologo /W4 /O2 /MT /D_CRT_SECURE_NO_WARNINGS
 *     /I tools\common /I tools\usb2lt48_setup /I build\shim /Fo:build\
 *     /Fe:build\test_wine_entries.exe
 *     tools\usb2lt48_setup\test_wine_entries.c tools\common\is3_archive.c
 *     tools\common\usb2lpt_dev.c setupapi.lib user32.lib shell32.lib ole32.lib
 *     uuid.lib comdlg32.lib advapi32.lib
 * Exit code 0 when every check passes.
 */
#define main setup_main
#include "usb2lt48_setup.c"
#undef main

#define TEST_NAME "USB2LT48 entry test"

static int failures;

/* check_text - fix_wine_prefix_text on before must give after. */
static void check_text(const char *what, const char *before, const char *after)
{
    char text[1024];
    int changed;
    strcpy(text, before);
    changed = fix_wine_prefix_text(text);
    if (strcmp(text, after) != 0 || changed != (strcmp(before, after) != 0)) {
        printf("FAIL %s\n  got  %s\n  want %s\n", what, text, after);
        failures++;
    } else {
        printf("ok   %s\n", what);
    }
}

static void text_checks(void)
{
    check_text("drive e: leading to /",
               "Exec=env WINEPREFIX=\"/home/you/.wine/dosdevices/e:/home/you/.wine\" wine x\n",
               "Exec=env WINEPREFIX=\"/home/you/.wine\" wine x\n");
    check_text("drive leading to /home",
               "Exec=env WINEPREFIX=\"/home/you/.wine/dosdevices/h:/you/.wine\" wine x\n",
               "Exec=env WINEPREFIX=\"/home/you/.wine\" wine x\n");
    check_text("other paths through the same letter",
               "Exec=env WINEPREFIX=\"/p/w/dosdevices/E:/p/w\" wine start /Unix "
               "/p/w/dosdevices/E:/p/w/drive_c/a.lnk\nPath=/p/w/dosdevices/E:/tmp\n",
               "Exec=env WINEPREFIX=\"/p/w\" wine start /Unix /p/w/drive_c/a.lnk\nPath=/tmp\n");
    check_text("already right",
               "Exec=env WINEPREFIX=\"/home/you/.wine\" wine start /Unix "
               "/home/you/.wine/dosdevices/c:/users/you/Desktop/a.lnk\n",
               "Exec=env WINEPREFIX=\"/home/you/.wine\" wine start /Unix "
               "/home/you/.wine/dosdevices/c:/users/you/Desktop/a.lnk\n");
    check_text("drive not leading to the folder: left alone",
               "Exec=env WINEPREFIX=\"/home/you/.wine/dosdevices/e:/other/place\" wine x\n",
               "Exec=env WINEPREFIX=\"/home/you/.wine/dosdevices/e:/other/place\" wine x\n");
    check_text("no WINEPREFIX", "Exec=wine x\n", "Exec=wine x\n");
    check_text("not a drive letter",
               "Exec=env WINEPREFIX=\"/a/dosdevices/com1/a\" wine x\n",
               "Exec=env WINEPREFIX=\"/a/dosdevices/com1/a\" wine x\n");
}

/* print_entry - the WINEPREFIX line of a .desktop file; 1 if it exists. */
static int print_entry(const char *path)
{
    char line[2048];
    FILE *f = fopen(path, "r");
    if (!f) {
        printf("     (none) %s\n", path);
        return 0;
    }
    while (fgets(line, sizeof line, f))
        if (strstr(line, "WINEPREFIX")) {
            printf("     %s", line);
            if (strstr(line, "/dosdevices/") && strstr(line, "/dosdevices/") < strstr(line, "\" ")) {
                printf("FAIL the Wine folder still goes through a drive letter: %s\n", path);
                failures++;
            }
        }
    fclose(f);
    return 1;
}

/* entry_paths - the three places fix_wine_entries looks for the test's entries. */
static void entry_paths(char entries[3][MAX_PATH * 2], char *menu_folder, char *menu_link,
                        char *desktop_link)
{
    char home[MAX_PATH];
    if (!shortcut_paths(TEST_NAME, menu_folder, menu_link, desktop_link) || !wine_home(home))
        home[0] = 0;
    sprintf(entries[0], "%s\\.local\\share\\applications\\wine\\Programs\\" VENDOR_FOLDER
            "\\" TEST_NAME ".desktop", home);
    strcpy(entries[1], desktop_link);
    strcpy(entries[1] + strlen(entries[1]) - 4, ".desktop");
    sprintf(entries[2], "%s\\Desktop\\" TEST_NAME ".desktop", home);
}

/* forget_records - drops Wine's MenuFiles records made from link, leaving
   the files (--no-records). */
static void forget_records(const char *link)
{
    char file[MAX_PATH * 2], from[MAX_PATH * 2];
    DWORD i = 0, file_size, from_size, type;
    HKEY key;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Wine\\MenuFiles", 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    for (;;) {
        file_size = sizeof file;
        from_size = sizeof from - 1;
        if (RegEnumValueA(key, i, file, &file_size, NULL, &type, (BYTE *)from, &from_size)
            != ERROR_SUCCESS)
            break;
        from[from_size] = 0;
        if (type == REG_SZ && _stricmp(from, link) == 0
            && RegDeleteValueA(key, file) == ERROR_SUCCESS) {
            printf("     record dropped: %s\n", file);
            continue;
        }
        i++;
    }
    RegCloseKey(key);
}

/* make_test_shortcuts - the first step: shortcuts made, the repair
   started to run after this process, as setup does. */
static void make_test_shortcuts(void)
{
    char menu_folder[MAX_PATH], menu_link[MAX_PATH], desktop_link[MAX_PATH], self[MAX_PATH];
    char entries[3][MAX_PATH * 2];
    int i;
    entry_paths(entries, menu_folder, menu_link, desktop_link);
    for (i = 0; i < 3; i++) DeleteFileA(entries[i]);    /* from an earlier --keep */
    own_path(self);
    CoInitialize(NULL);
    CreateDirectoryA(menu_folder, NULL);
    if (!make_shortcut(menu_link, self, "C:\\", self, "USB2LT48 entry test")
        || !make_shortcut(desktop_link, self, "C:\\", self, "USB2LT48 entry test")) {
        printf("FAIL shortcuts not made\n");
        failures++;
    }
    CoUninitialize();
    if (!start_wine_entry_fix(self, TEST_NAME, 1)) {
        printf("FAIL the repair step did not start\n");
        failures++;
    } else {
        printf("shortcuts made; the repair step runs once this process has ended\n");
    }
}

/* repair_and_check - the second step (--fix-wine-entries, started by the
   first): the repair as setup's, then the entries printed and checked. */
static int repair_and_check(const char *name, int desktop, DWORD parent_pid, int keep,
                            int no_records)
{
    char menu_folder[MAX_PATH], menu_link[MAX_PATH], desktop_link[MAX_PATH];
    char entries[3][MAX_PATH * 2];
    int i, found = 0;
    fix_wine_entries_after(name, desktop, parent_pid);
    entry_paths(entries, menu_folder, menu_link, desktop_link);
    printf("Wine's entries after the repair:\n");
    for (i = 0; i < 3; i++) found += print_entry(entries[i]);
    if (!found) {
        printf("FAIL winemenubuilder wrote no entry (menus turned off in Wine?)\n");
        failures++;
    }
    if (!keep) {                    /* as uninstall: shortcuts, then Wine's files */
        char home[MAX_PATH], menu_file[MAX_PATH * 2];
        if (no_records) {
            forget_records(menu_link);
            forget_records(desktop_link);
        }
        DeleteFileA(menu_link);
        RemoveDirectoryA(menu_folder);
        DeleteFileA(desktop_link);
        remove_wine_entries(name);
        if (!wine_home(home)) home[0] = 0;
        sprintf(menu_file, "%s\\.config\\menus\\applications-merged\\wine-Programs-"
                VENDOR_FOLDER "-%s.menu", home, name);
        printf("Wine's files after the uninstall step:\n");
        for (i = 0; i < 3; i++)
            if (GetFileAttributesA(entries[i]) != INVALID_FILE_ATTRIBUTES) {
                printf("FAIL still there: %s\n", entries[i]);
                failures++;
            }
        if (GetFileAttributesA(menu_file) != INVALID_FILE_ATTRIBUTES) {
            printf("FAIL still there: %s\n", menu_file);
            failures++;
        }
        if (!failures) printf("     menu entry, .menu file and desktop icon removed\n");
    }
    printf(failures ? "repair step: %d FAILED\n" : "repair step: all passed\n", failures);
    return failures != 0;
}

int main(int argc, char **argv)
{
    int keep = argc > 1 && strcmp(argv[argc - 1], "--keep") == 0;
    int no_records = argc > 1 && strcmp(argv[argc - 1], "--no-records") == 0;
    quiet = 1;
    under_wine = running_under_wine();
    if (argc >= 5 && strcmp(argv[1], "--fix-wine-entries") == 0)  /* as setup's own step */
        return repair_and_check(argv[2], atoi(argv[3]), (DWORD)strtoul(argv[4], NULL, 10),
                                getenv("U48_TEST_KEEP") != NULL,
                                getenv("U48_TEST_NO_RECORDS") != NULL);
    text_checks();
    if (under_wine) {
        if (keep) SetEnvironmentVariableA("U48_TEST_KEEP", "1");
        if (no_records) SetEnvironmentVariableA("U48_TEST_NO_RECORDS", "1");
        make_test_shortcuts();
    } else {
        printf("(not under Wine: no shortcut check)\n");
    }
    printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures != 0;
}
