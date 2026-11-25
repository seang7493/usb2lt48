/*
 * u48_hook.c - shim mode (shim spec 5.2): patch the import table of the
 * main program (LT48WDR.exe) so that its calls of CreateFileA, CreateFileW,
 * DeviceIoControl and CloseHandle from KERNEL32 reach the DLL's U48_
 * functions. Only that one import table is patched; the device-library DLLs
 * are not touched. Nothing is hooked when the DLL is loaded: the launcher
 * calls U48_InstallHooks afterwards (in a thread of its own, not in
 * DllMain).
 */
#include "u48_windriver.h"

#include <string.h>

static const struct {
    const char *name;
    void *replacement;
} hooked[] = {
    { "CreateFileA",     (void *)U48_CreateFileA },
    { "CreateFileW",     (void *)U48_CreateFileW },
    { "DeviceIoControl", (void *)U48_DeviceIoControl },
    { "CloseHandle",     (void *)U48_CloseHandle },
};

static int patch_entry(void **slot, void *replacement)
{
    DWORD old;
    if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) return 0;
    *slot = replacement;
    VirtualProtect(slot, sizeof *slot, old, &old);
    return 1;
}

DWORD WINAPI U48_InstallHooks(LPVOID unused)
{
    BYTE *base = (BYTE *)GetModuleHandleA(NULL);
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dir;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    DWORD patched = 0;
    (void)unused;

    u48_windriver_init();
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir->VirtualAddress) return 0;

    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir->VirtualAddress); imp->Name; imp++) {
        IMAGE_THUNK_DATA *names, *slots;
        if (_stricmp((const char *)(base + imp->Name), "kernel32.dll") != 0) continue;
        slots = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        names = imp->OriginalFirstThunk ? (IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk) : NULL;
        for (; slots->u1.Function; slots++, names = names ? names + 1 : NULL) {
            size_t k;
            for (k = 0; k < sizeof hooked / sizeof hooked[0]; k++) {
                int match;
                if (names) {
                    /* by name, from the import name table */
                    IMAGE_IMPORT_BY_NAME *by_name;
                    if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) { match = 0; }
                    else {
                        by_name = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
                        match = strcmp((const char *)by_name->Name, hooked[k].name) == 0;
                    }
                } else {
                    /* no name table: by the address the loader put there */
                    match = (void *)slots->u1.Function == (void *)GetProcAddress(kernel32, hooked[k].name);
                }
                if (match && patch_entry((void **)&slots->u1.Function, hooked[k].replacement))
                    patched++;
            }
        }
    }
    return patched;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)instance; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        u48_windriver_init();
    } else if (reason == DLL_PROCESS_DETACH) {
        /* reserved != NULL: the process is ending (not FreeLibrary) */
        u48_windriver_shutdown(reserved != NULL);
    }
    return TRUE;
}
