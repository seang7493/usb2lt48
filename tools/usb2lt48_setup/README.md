# usb2lt48_setup - install the LT48 software with USB2LT48

One program for the end user: it asks for the **original** LabTool-48 or
DataMan-48 installer (an InstallShield 3 self-extractor that no longer runs
on current Windows), takes the application's files out of it without running
it, and installs them together with the USB2LT48 shim. Afterwards the
application starts from the Start menu like any other program, through a
USB2LPT adapter.

The user supplies the installer; nothing of the LT48 software is part of this
project or of `usb2lt48_setup.exe`.

## Build

From the repository root:

```
tools\build_setup.cmd              builds the shim first (tools\build_shim.cmd)
tools\build_setup.cmd --no-shim    reuses build\usb2lt48.dll
```

Output: `build\usb2lt48_setup.exe` (32-bit, Windows XP and later), with
`usb2lt48.dll` and the windowed launcher embedded (`setup_resources.h`,
`usb2lt48_setup.rc`). The embedded manifest asks for no administrator rights
(`asInvoker`): without it, Windows would treat a program called "setup" as an
installer, ask for elevation and install for the wrong user.

## What it does

1. Checks the USB2LPT driver (`usb2lpt_driver_state` in
   `tools/common/usb2lpt_dev.c`; reads only, no administrator rights):

   | Found | Message |
   |---|---|
   | the driver serves a supported (FX2) adapter | none |
   | driver installed (service `usb2lpt`), no adapter plugged in | note: plug it in before starting |
   | adapter plugged in, but without the `usb2lpt` driver | warning: install the driver for it |
   | adapter has the driver, but no device interface | warning: not working, see Device Manager |
   | only USB2LPTs on another chip | warning: not the FX2 version |
   | no driver, no adapter | warning: install the USB2LPT driver |

   A warning offers to go on (the driver can be installed later) or stop;
   the final message then repeats the reminder. `--check-driver` runs only
   this check. Under Wine (Linux) there is no check: the LT48 server
   `lt48d` drives the adapter there (`docs/linux.md`), and the
   messages speak of Linux paths, the Wine folder and the applications
   menu instead.
2. A file-open dialog for the original installer (`--installer FILE` skips it).
3. Finds the InstallShield 3 archives (`tools/common/is3_archive.c`, the same
   code as `lt48_extract`) and in directory `Group1` the application:
   `LT48WDR.exe` (named LabTool-48) or `DatamanWDR.exe` (DataMan-48).
   Anything else stops with a message saying what was found; then run
   `lt48_extract --probe` / `--list` on the file.
4. Unpacks all of Group1 in memory and checks each file's size before
   writing anything. The old drivers (Groups 3 and 4), the uninstaller
   stubs and the runtime DLLs are not installed (`tools/lt48_extract/README.md`).
5. Installs for the current user, no administrator rights needed:

   | Where | What |
   |---|---|
   | `%LOCALAPPDATA%\Programs\USB2LT48\<Name>\` (XP: `Local Settings\Application Data\Programs\...`) | the Group1 files; `usb2lt48.dll`; `<Name>.exe`, the windowed launcher; `usb2lt48_setup.exe` (the uninstaller); `usb2lt48_installed.txt` (what was installed) |
   | Start menu, `USB2LT48\<Name>` | shortcut to the launcher, with the application's icon |
   | Desktop (if the user says yes) | the same shortcut |
   | `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\USB2LT48 <Name>` | the Add/Remove Programs entry (name, publisher "USB2LT48", setup's version, uninstall command, size) |
   | `HKCU\Software\USB2LT48\Adapters` | the adapter each program uses (written by the shim, removed on uninstall) |

   Running setup again over an installation replaces its files.

   Under Wine, Wine's `winemenubuilder` turns each shortcut into a Linux
   menu entry (`~/.local/share/applications/wine/Programs/USB2LT48/<Name>.desktop`,
   and `~/Desktop/<Name>.desktop` for the desktop shortcut), but only
   once setup has ended. On a PC where another drive letter also leads to
   `/` (Linux running from a removable drive, which Wine gives a letter)
   it names the Wine folder through that letter,
   `WINEPREFIX="/home/you/.wine/dosdevices/e:/home/you/.wine"` (`e:`,
   `f:` or another letter), and the entry does nothing when the letter is
   gone. So setup starts its
   installed copy with `--fix-wine-entries NAME DESKTOP PID`, which waits
   for setup and for `winemenubuilder` to end and then puts the plain
   Wine folder into the entries (the part before `/dosdevices/`; entries
   already right are left alone). Tested with
   `tools/usb2lt48_setup/test_wine_entries.c` (build line in its header)
   and a quiet install, under Wine 10.0 with an `e:` or `f:` link to `/`
   added to the test's Wine folder; on the native-Linux PC with `/` as
   `F:` (walkthrough 3). GNOME's menu keeps the entry it read before the
   repair until the user logs out and in (`docs/linux.md`).
6. Offers to start the application.

The launcher is `shim/launcher/usb2lt48_run.c` built without a console.
Started without arguments it finds `LT48WDR.exe` or `DatamanWDR.exe` in its
own folder and starts it with the shim, with that folder as working directory.
From its start until the application's first window appears (the shim's
questions count; at most 60 s) it shows a small "Starting <Name> ..."
window, so a slow start, under Wine for example, is not a blank screen.
Double-clicking `<Name>.exe` in the folder works too; double-clicking the
original exe starts it without the shim (it then reports that it cannot
open its driver).

## Logs and captures

For a problem report, the shim can write a log (text: every call, transfer
type and result, and what it does with the adapter) and a capture (pcapng
for Wireshark or `tools/u48_capture_dump.py`; `shim/README.md`, "Capture
files"). Both files are appended to: the log gets a header line per run with
the shim's version, the capture a new section per run. Delete them when
done.

**For one shortcut**: the launcher takes the same options as
`usb2lt48_run`. In the shortcut's Properties, add them to the end of
Target, after the quoted launcher path:

```
"...\USB2LT48\DataMan-48\DataMan-48.exe" --log "C:\Users\me\Documents\u48.log" --capture "C:\Users\me\Documents\u48.pcapng"
```

Use full paths: a relative name is taken from the shortcut's "Start in"
folder (the install folder). Copy the shortcut first to keep a plain one.

**For every start** (any shortcut, the desktop, the folder): set user
environment variables once, in PowerShell:

```
setx USB2LT48_LOG "$env:USERPROFILE\Documents\u48.log"
setx USB2LT48_CAPTURE "$env:USERPROFILE\Documents\u48.pcapng"
```

Programs started afterwards from the Start menu pick them up (programs
already running do not). An empty value is ignored. To stop, remove them:

```
[Environment]::SetEnvironmentVariable("USB2LT48_LOG", $null, "User")
[Environment]::SetEnvironmentVariable("USB2LT48_CAPTURE", $null, "User")
```

or System Properties, Environment Variables. A launcher option overrides
the variable for that start.

## Uninstall

Add/Remove Programs runs `usb2lt48_setup.exe --uninstall` from the install
folder. It copies itself to `%TEMP%` (a running program cannot delete
itself), and that copy removes exactly the files listed in
`usb2lt48_installed.txt`, the shortcuts and the entry, then the folder if it
is empty. Files the user saved there are kept, and the message says where.
If a file cannot be removed (the application still running), nothing else is
removed and the user is asked to close it and try again. The temporary copy
deletes itself.

Under Wine it also removes what Wine's `winemenubuilder` made of the
shortcuts, which Wine itself leaves behind when a `.lnk` goes:

- the menu entry (`<Name>.desktop`) and its `.menu` file under
  `~/.config/menus/applications-merged/`: Wine records both under
  `HKCU\Software\Wine\MenuFiles` with the `.lnk` they came from, and
  setup deletes those files and records (Wine's own `winemenubuilder -r`
  cleans up every program's stale entries the same way, but in a test its
  files were still there when its process had ended). Both are also
  looked for where Wine writes them, in case the record went through a
  drive letter Wine no longer has or is missing (walkthrough 3 found the
  `.menu` file left behind): the menu entry if it is Wine's entry, the
  `.menu` file (`$XDG_CONFIG_HOME` or `~/.config`) if it is Wine's
  (`<!DOCTYPE Menu`) and names this entry;
- the desktop icon (`<Name>.desktop` in `~/Desktop`), not recorded by
  Wine: removed if it is Wine's entry (`[Desktop Entry]` with
  `WINEPREFIX=`);
- the menu's `USB2LT48` folder and `wine-Programs-USB2LT48.directory`,
  once no other application of ours is in the folder.

Wine's shared `wine-Programs` / `wine-wine` `.directory` files stay, and so
do the icons it extracted (`~/.local/share/icons/hicolor/*/apps/
XXXX_LT48WDR.0.png`): Wine does not record them, and their name, a hash
and the program's name, may be shared with another entry.

## Options

| Option | Use |
|---|---|
| `--installer FILE` | no file-open dialog |
| `--quiet` (last) | no dialogs: install, no desktop shortcut, do not start; messages to stderr. For tests and scripted installs; installing needs `--installer` |
| `--uninstall` | what Add/Remove Programs runs |
| `--check-driver` | only the USB2LPT driver check |

## Tested

- Quiet install and uninstall on Windows 10 with a synthetic installer (same
  archive layout, made for the test): files, manifest, shortcut target and
  icon, Add/Remove Programs entry; uninstall left nothing behind, and kept a
  user file.
- The owner's DataMan-48 installer through the dialogs on Windows 10
  (2026-11-29): installed, and the application starts from the Start menu
  like any other program.
- Driver check, Windows 10: with the FX2 adapter plugged in and its driver
  installed, no message (ready); unplugged, the "driver installed, plug in
  the adapter" note (owner). The other cases are not tried yet.
- Antivirus: on the first start (from setup's "Start it now?") AVG held the
  launcher back until it had checked it, then let it run. The launcher is a
  new, unsigned program that writes into another process (that is how it
  loads the shim), which such scanners look at closely. Code signing would
  likely shorten this; not done.
- Uninstall under Wine 10.0 (WSL, 2026-12-08), each in a fresh Wine folder,
  with and without an `e:` link to `/`: `test_wine_entries` (menu and
  desktop shortcut, repair, removal) and a quiet LabTool-48 install and
  uninstall left only Wine's shared `.directory` files and the icons.
  `test_wine_entries --no-records` (Wine's records dropped first, so the
  files are found by place) passes with an `f:` link. On the native-Linux
  PC (walkthrough 3, release candidate 1.0.217): menu entry, desktop icon
  and `.directory` file removed, the `.menu` file left behind (fixed
  since, not yet tried there).
- Not yet: Windows XP (Add/Remove Programs entries under HKCU there are
  T.B.C.).
