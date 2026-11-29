/*
 * u48_driver_if.h - the driver interface, the DLL's exports: the Windows calls the LT48
 * application makes on the old WinDriver device, with the same signatures
 * (shim spec 5.2), and the hook installer for shim mode.
 */
#ifndef U48_DRIVER_IF_H
#define U48_DRIVER_IF_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>

void u48_driver_if_init(void);

/* Called from DllMain on DLL_PROCESS_DETACH: leaves USB2LT48_MODE (Driver
   Board off) and finishes the posted USB reads, which the driver cannot
   cancel; with reads still pending the process could not end. At process
   exit (process_exit != 0) the other threads are gone, so the lock is only
   tried. */
void u48_driver_if_shutdown(int process_exit);

HANDLE WINAPI U48_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                              DWORD disposition, DWORD flags, HANDLE template_file);
HANDLE WINAPI U48_CreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                              DWORD disposition, DWORD flags, HANDLE template_file);
BOOL WINAPI U48_DeviceIoControl(HANDLE h, DWORD code, LPVOID in, DWORD in_size, LPVOID out,
                                DWORD out_size, LPDWORD returned, LPOVERLAPPED overlapped);
BOOL WINAPI U48_CloseHandle(HANDLE h);

/* Shim mode: patches the main program's import table so its CreateFileA,
   CreateFileW, DeviceIoControl and CloseHandle reach the functions above.
   Called by the launcher after injecting the DLL. Returns the number of
   entries patched. */
DWORD WINAPI U48_InstallHooks(LPVOID unused);

/* Normal-DLL mode only: options for the sessions this process opens, for
   programs written for the shim (shim spec 5.7). Call before the first
   KP_OPEN. Returns the options in force before the call.
   U48_OPTION_NO_LT48_RESET: do not hard-reset the LT48 when the first
   session opens, so that what an earlier run set in it (DACs, relays, soft
   opcodes) stays. The application's own nReset still resets it. */
#define U48_OPTION_NO_LT48_RESET 0x00000001u
DWORD WINAPI U48_SetOptions(DWORD options);

#endif
