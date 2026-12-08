"""check_xp.py DIR - checks that the Windows images in DIR can load on Windows XP.

For every .exe and .dll under DIR (recursively):
  - the PE header: 32-bit x86, operating system and subsystem version at most
    5.01 (XP refuses images that ask for 6.0 with "not a valid Win32
    application");
  - every imported DLL is one that XP has (no api-ms-win-* sets);
  - every imported function is in XP_API below: functions reviewed as present
    on Windows XP SP3. The Windows 7.1A SDK headers cannot be used for this:
    limited to XP (_WIN32_WINNT 0x0501) they still declare some Vista
    functions (CancelIoEx, InitializeSRWLock, FlsAlloc). A function not in
    the list fails the check until someone has confirmed that XP SP3 has it
    (Microsoft's documentation, "Minimum supported client") and added it.

Run from the repository root (tools\\build_xp.cmd does). Exit code 0 when all
images pass, 1 otherwise.
"""
import os
import struct
import sys

# Functions the XP build imports, reviewed as present on Windows XP SP3. Most
# date from Windows 2000 or earlier; the later ones are noted.
XP_API = {
    "kernel32.dll": """
        CancelIo CloseHandle CompareStringW CopyFileA CreateDirectoryA CreateEventA
        CreateEventW CreateFileA CreateFileW CreateProcessA CreateRemoteThread CreateSemaphoreW CreateThread
        DeleteCriticalSection DeleteFileA DeviceIoControl DisableThreadLibraryCalls
        DosDateTimeToFileTime EnterCriticalSection ExitProcess FindClose FindFirstFileExA
        FindNextFileA FindResourceA FlushFileBuffers FreeEnvironmentStringsW FreeLibrary
        FreeLibraryAndExitThread GetACP GetCPInfo GetCommandLineA GetCommandLineW GetConsoleCP
        GetConsoleMode GetCurrentProcess GetCurrentProcessId GetCurrentThread GetCurrentThreadId
        GetEnvironmentStringsW GetEnvironmentVariableA GetEnvironmentVariableW GetExitCodeProcess GetExitCodeThread
        GetFileAttributesA GetFileSize GetFileSizeEx GetFileType GetFullPathNameA GetLastError
        GetModuleFileNameA GetModuleFileNameW GetModuleHandleA GetModuleHandleW GetOEMCP
        GetOverlappedResult GetProcAddress GetProcessHeap GetStartupInfoW GetStdHandle
        GetStringTypeW GetSystemTimeAsFileTime GetTempPathA GetTickCount GetVersionExA HeapAlloc HeapFree
        HeapReAlloc HeapSize InitializeCriticalSection InitializeCriticalSectionAndSpinCount
        InterlockedExchange IsDebuggerPresent IsProcessorFeaturePresent IsValidCodePage
        LCMapStringW LeaveCriticalSection LoadLibraryA LoadLibraryExA LoadLibraryExW LoadResource
        LocalFileTimeToFileTime LockResource MultiByteToWideChar OpenProcess OpenSemaphoreW
        QueryPerformanceCounter QueryPerformanceFrequency RaiseException ReadConsoleW ReadFile ReleaseSemaphore
        RemoveDirectoryA ResetEvent ResumeThread RtlUnwind SetConsoleCtrlHandler SetEndOfFile
        SetEnvironmentVariableA SetEnvironmentVariableW SetEvent SetFilePointerEx SetFileTime
        SetLastError SetStdHandle SetThreadPriority SetUnhandledExceptionFilter SizeofResource
        Sleep TerminateProcess TlsAlloc TlsFree TlsGetValue TlsSetValue TryEnterCriticalSection
        UnhandledExceptionFilter VirtualAllocEx VirtualFreeEx VirtualProtect VirtualQuery WaitForSingleObject
        WideCharToMultiByte WriteConsoleW WriteFile WriteProcessMemory lstrcmpA
        GetModuleHandleExW InitializeSListHead InterlockedFlushSList
        GetLocalTime GetProcessTimes
        CreateToolhelp32Snapshot Process32First Process32Next
        DecodePointer EncodePointer
    """,                        # last line: XP SP2
    "advapi32.dll": """
        RegCloseKey RegCreateKeyExA RegCreateKeyExW RegDeleteKeyA RegDeleteValueA RegDeleteValueW RegEnumValueA RegOpenKeyExA
        RegOpenKeyExW RegQueryInfoKeyA RegQueryValueExW RegSetValueExA RegSetValueExW
    """,
    "comdlg32.dll": "GetOpenFileNameA",
    "ole32.dll": "CoCreateInstance CoInitialize CoUninitialize",
    "setupapi.dll": """
        SetupDiDestroyDeviceInfoList SetupDiEnumDeviceInfo SetupDiEnumDeviceInterfaces
        SetupDiGetClassDevsW SetupDiGetDeviceInstanceIdW SetupDiGetDeviceInterfaceDetailW
        SetupDiGetDeviceRegistryPropertyW
    """,
    "shell32.dll": "SHGetFolderPathA",
    "user32.dll": """
        CallNextHookEx GetActiveWindow GetClassNameA MessageBoxA PostMessageA SetDlgItemTextA
        SetWindowsHookExA UnhookWindowsHookEx
        AllowSetForegroundWindow CreateDialogParamA DestroyWindow DispatchMessageA EnumWindows
        GetWindowThreadProcessId IsWindowVisible MsgWaitForMultipleObjects PeekMessageA
        ShowWindow TranslateMessage UpdateWindow
    """,
    "version.dll": "GetFileVersionInfoA GetFileVersionInfoSizeA VerQueryValueA",
    # Winsock 2 (the shim's remote back end). The classic functions are
    # imported by ordinal, fixed since Windows NT 4 / wsock32: #3 closesocket,
    # #4 connect, #16 recv, #18 select, #19 send, #21 setsockopt, #23 socket,
    # #111 WSAGetLastError, #115 WSAStartup, #116 WSACleanup. getaddrinfo and
    # freeaddrinfo: Windows XP and later.
    "ws2_32.dll": "#3 #4 #16 #18 #19 #21 #23 #111 #115 #116 getaddrinfo freeaddrinfo",
}
XP_API = {dll: set(names.split()) for dll, names in XP_API.items()}

MAX_VERSION = (5, 1)


def read_pe(path):
    """Returns (machine, os_version, subsystem_version, {dll: [names]})."""
    data = open(path, "rb").read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("not a PE image")
    machine, nsections = struct.unpack_from("<HH", data, pe + 4)
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    if struct.unpack_from("<H", data, opt)[0] != 0x10B:
        raise ValueError("not a 32-bit image")
    os_ver = struct.unpack_from("<HH", data, opt + 40)
    sub_ver = struct.unpack_from("<HH", data, opt + 48)
    import_rva = struct.unpack_from("<I", data, opt + 96 + 8)[0]
    sections = []
    for i in range(nsections):
        s = opt + opt_size + 40 * i
        vsize, va, rawsize, rawptr = struct.unpack_from("<IIII", data, s + 8)
        sections.append((va, max(vsize, rawsize), rawptr))

    def off(rva):
        for va, size, raw in sections:
            if va <= rva < va + size:
                return rva - va + raw
        raise ValueError("RVA %08X outside the sections" % rva)

    def cstr(o):
        return data[o:data.index(b"\0", o)].decode("ascii")

    imports = {}
    if import_rva:
        d = off(import_rva)
        while True:
            lookup, _, _, name_rva, iat = struct.unpack_from("<IIIII", data, d)
            if name_rva == 0:
                break
            names = []
            t = off(lookup or iat)
            while True:
                entry = struct.unpack_from("<I", data, t)[0]
                if entry == 0:
                    break
                if entry & 0x80000000:
                    names.append("#%d" % (entry & 0xFFFF))
                else:
                    names.append(cstr(off(entry) + 2))
                t += 4
            imports[cstr(off(name_rva)).lower()] = names
            d += 20
    return machine, os_ver, sub_ver, imports


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    images = []
    for root, _, files in os.walk(sys.argv[1]):
        images += [os.path.join(root, f) for f in files if f.lower().endswith((".exe", ".dll"))]
    if not images:
        sys.exit("check_xp: no images in " + sys.argv[1])
    failed = 0
    for path in sorted(images):
        problems = []
        machine, os_ver, sub_ver, imports = read_pe(path)
        if machine != 0x14C:
            problems.append("machine %04X, not x86" % machine)
        if os_ver > MAX_VERSION:
            problems.append("operating system version %d.%02d" % os_ver)
        if sub_ver > MAX_VERSION:
            problems.append("subsystem version %d.%02d" % sub_ver)
        count = 0
        for dll, names in imports.items():
            if dll not in XP_API:
                problems.append("imports %s, not in the reviewed list" % dll)
                continue
            for n in names:
                count += 1
                if n not in XP_API[dll]:
                    problems.append("%s!%s is not in the reviewed XP list" % (dll, n))
        status = "OK  " if not problems else "FAIL"
        print("%s %-28s OS %d.%02d, subsystem %d.%02d, %3d imports from %s"
              % (status, os.path.relpath(path, sys.argv[1]), os_ver[0], os_ver[1], sub_ver[0], sub_ver[1],
                 count, ", ".join(sorted(imports))))
        for p in problems:
            print("       " + p)
        failed += bool(problems)
    print("%d of %d images fail" % (failed, len(images)) if failed else "all %d images pass" % len(images))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
