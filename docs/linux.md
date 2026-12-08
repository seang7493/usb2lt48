# Running it on Linux (experimental)

The Windows application runs under [Wine](https://www.winehq.org/) with the
same shim DLL as on Windows. Under Wine the DLL does not drive the adapter
itself: it sends every transfer to `lt48d`, a small native Linux
program that drives the adapter through libusb (`server/README.md`). No
USB2LPT driver is needed on Linux.

**Experimental.** It has been run only on the developer's own setups, with
the real LT48 and Wine 10.0 on Ubuntu 26.04:

- on a PC with Ubuntu 26.04.1 installed (no WSL, no virtual machine):
  LabTool-48 read a chip and verified it, installed with
  `usb2lt48_setup.exe` under Wine and started from the applications menu,
  with the LT48 server as a service;
- under WSL2 on Windows (the adapter passed to Linux with usbipd):
  DataMan-48 starts, finds the programmer and recovers from unplugging the
  adapter.

Steps marked **untried** have not been done at all; they are our best
guess. Reports of what worked and what did not are welcome.

Not tried yet anywhere on Linux:
- Linux in a virtual machine of its own.
- Distributions other than Ubuntu 26.04, and Wine versions other than 10.0.
- Programming a device (done once on Windows: a flash chip, DataMan-48).
- Two copies of the application at once since `lt48d` 0.2: the second
  one should say the programmer is in use (see "If something goes
  wrong").

## What you need

- The hardware, as on Windows: a USB2LPT 1.7 adapter with its stock
  firmware, the Driver Board and the LT48 (README, "Getting the hardware").
- The application's own installer: see step 5.
- A Windows PC, until the next release (steps 4 and 5).

## 1. Packages

On Ubuntu (tried, 26.04):

```
sudo apt install build-essential pkg-config libusb-1.0-0-dev python3 git wine winetricks
```

Ubuntu 26.04's Wine runs 32-bit programs (the application is one) in its
"experimental wow64 mode" with no extra setup. Every 32-bit program it
starts prints a line such as `err:environ:init_peb starting ... in
experimental wow64 mode`: that is harmless. Older Wine packages may need
32-bit support added first (**untried**).

Ubuntu keeps Wine's `wineserver` off the PATH, and `winetricks` (step 5)
then stops with "wineserver not found". Tell it where it is, e.g. at the
end of `~/.bashrc` (tried, 26.04):

```
export WINESERVER=/usr/lib/x86_64-linux-gnu/wine/wineserver
```

## 2. Access to the adapter

Let your user open the adapter without root: save this rule as
`/etc/udev/rules.d/60-usb2lpt.rules`

```
SUBSYSTEM=="usb", ATTR{idVendor}=="16c0", ATTR{idProduct}=="06b3", GROUP="plugdev", MODE="0660"
```

then

```
sudo udevadm control --reload
sudo usermod -aG plugdev $USER
```

Log out and in again (for the group), and plug the adapter in again (for
the rule).

## 3. The LT48 server

The LT48 server and the files of step 4 go into a folder of their own,
`~/usb2lt48-run`, apart from the source (the commands in steps 4 and 6
use that name). Get the source and build `lt48d` into it:

```
git clone https://github.com/seang7493/usb2lt48.git
cd usb2lt48
mkdir -p ~/usb2lt48-run
F="-Wall -Wextra -O2 -I shim -I tools/linux -I tools/common -I server"
C="shim/u48_session.c shim/u48_core.c tools/linux/u48_usb_linux.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c tools/common/u48_msgpack.c"
gcc $F -o ~/usb2lt48-run/lt48d server/lt48d.c $C $(pkg-config --cflags --libs libusb-1.0)
```

## 4. The firmware extension and the shim DLL

The LT48 server loads the firmware extension into the adapter (into its RAM;
nothing is ever flashed). It needs the extension as a hex file, which no
release contains yet. The application needs a shim DLL that can reach the
LT48 server, which the 1.0 release does not have (it came out before the server).
Until the next release, both come from a build of the repository on Windows
(README, "Building"):

```
tools\build_firmware.cmd
tools\build_shim.cmd
```

Copy `build\usb2lt48.hex`, `build\usb2lt48.dll` and `build\usb2lt48_run.exe`
to the Linux PC, into `~/usb2lt48-run/`.

Building them on Linux is **untried**: the extension needs the ASEM-51
assembler (its Windows version `ASEMW.EXE` under Wine, or its own Linux
version) and then `python3 tools/add_crc.py usb2lt48.hex`; the DLL would
need a 32-bit Windows cross-compiler such as MinGW, which the project does
not use.

## 5. The application's files

Any one of these:

- **`usb2lt48_setup.exe` under Wine** (tried with the 1.0 setup):
  `wine usb2lt48_setup.exe`, pick the application's original installer
  (for example `wadv467.exe` for LabTool-48), then replace the installed
  `usb2lt48.dll` with the one from step 4:

  ```
  cp ~/usb2lt48-run/usb2lt48.dll ~/.wine/drive_c/users/$USER/AppData/Local/Programs/USB2LT48/<Name>/
  ```

  It installs into the Wine folder
  (`~/.wine/drive_c/users/$USER/AppData/Local/Programs/USB2LT48/<Name>/`),
  with an entry in the applications menu. The 1.0 setup speaks of Windows:
  it warns that the USB2LPT driver is missing (choose OK to go on: Linux
  needs no driver), and offers "Start it now?" at the end. Answer No: the
  1.0 DLL cannot reach the LT48 server, so the application would not find the
  programmer until the DLL is replaced and the LT48 server runs (step 6).
- **Installed on Windows, copied over** (tried): install the application on
  a Windows PC with `usb2lt48_setup.exe` (README, "Installing and using"),
  and copy its folder, `%LOCALAPPDATA%\Programs\USB2LT48\<Name>\`, to the
  Linux PC. Replace the `usb2lt48.dll` in it with the one from step 4.
- **Unpacked** (tried, under Wine): `wine lt48_extract.exe --extract
  INSTALLER DIR` takes the files out of the installer without running it.
  `lt48_extract.exe` is not in a release yet: build it on Windows (README,
  "Building"). Put `usb2lt48.dll` and `usb2lt48_run.exe` from step 4
  beside the files.

Then give Wine the MFC library the application needs (without it the
application exits at once; tried):

```
winetricks -q mfc42
```

## 6. Running it

1. Connect the adapter, the Driver Board and the LT48 (parallel cable at
   most 2 m), and switch the LT48 on.
2. Start the LT48 server and leave it running (a terminal of its own):

   ```
   ~/usb2lt48-run/lt48d --extension ~/usb2lt48-run/usb2lt48.hex
   ```

   It waits for the application on 127.0.0.1, port 14848; Ctrl+C stops it.

   An LT48 server started this way stops when you log out, so after every login
   it has to be started again, or the application says that no LT48 server
   answers. Instead, let systemd start it when the application first
   connects (socket activation; from the repository root):

   ```
   mkdir -p ~/.config/systemd/user
   cp server/lt48d.socket server/lt48d.service ~/.config/systemd/user/
   systemctl --user daemon-reload
   systemctl --user enable --now lt48d.socket
   ```

   systemd then listens on port 14848 from every login and starts the LT48
   server with the first connection; it runs the same command as above,
   from `~/usb2lt48-run/` (edit `ExecStart` in the copied
   `lt48d.service` if yours is elsewhere). Its log: `journalctl --user -u
   lt48d -f`. Before running a tool that opens the adapter itself, such
   as the loader or a stress test, stop it (`systemctl --user stop
   lt48d`); the application's next connection starts it again. `systemctl
   --user disable --now lt48d.socket` turns this off. If you installed
   `lt48d.service` alone before (started at login), that still works;
   to change over, `systemctl --user disable --now lt48d` first. Socket
   activation was tried under WSL (Ubuntu 26.04), not yet on a PC running
   Linux.
3. Start the application:
   - installed by `usb2lt48_setup`: from the applications menu, or from its
     folder with `wine <Name>.exe` (the launcher named after the
     application); both tried;
   - unpacked: `wine usb2lt48_run.exe LT48WDR.exe` (or `DatamanWDR.exe`)
     from its folder (**untried** with the application, tried with a test
     program).

   Under Wine the shim finds the LT48 server by itself. When the application
   opens the programmer, the LT48 server loads the extension, powers the Driver
   Board and resets the LT48, as on Windows. A program started from a
   terminal may print Wine's messages there after the prompt has come
   back: press Enter to see the prompt.

Unplugging the adapter does no harm: the LT48 server opens it again when it is
back, and the shim asks Retry / Ignore if a transfer was running (it
presses Retry by itself when the adapter is back).

## If something goes wrong

- **The application does nothing visible:** start it with
  `WINEDEBUG=err+module wine ...`. "MFC42.DLL not found" means step 5's
  `winetricks -q mfc42` is missing.
- **The menu entry or desktop icon does nothing:** look at its `Exec=`
  line (`~/.local/share/applications/wine/Programs/USB2LT48/<Name>.desktop`,
  or `~/Desktop/<Name>.desktop`). On a PC with more disks mounted, Wine may
  have written the Wine folder there through a drive letter,
  `WINEPREFIX="/home/you/.wine/dosdevices/e:/home/you/.wine"`, which
  exists only while Wine has that drive; Wine then crashes before a window
  appears (`journalctl --user` shows it). Change it to
  `WINEPREFIX="/home/you/.wine"`, then log out and in (the menu keeps its
  old copy until then). Running setup again may write the bad path again.
  Starting from a terminal always works.
- **The desktop icon says "Untrusted Desktop File"** (GNOME): right-click
  it and choose Allow Launching, once.
- **Dialogs are tiny** on a high-resolution screen: Wine draws at 96 DPI.
  Raise it on `winecfg`'s Graphics tab ("Screen resolution"), or with
  `wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d
  192 /f` (200 %; `/d 96` undoes it). It takes effect at the next start
  of a Wine program.
- **Paths:** Wine shows `/` as drive `Z:`, and may also give it another
  letter (`E:` on a PC with more disks mounted). `Z:/home/you/...` works
  either way.
- **"The hooks could not be installed"**: the launcher's message names the
  reason; with Wine it is usually a DLL the application could not load
  (the same `WINEDEBUG` setting shows which).
- **The programmer is not found:** is the LT48 server running? (Started in a
  terminal, it stopped when you logged out; as a service, `systemctl
  --user status lt48d`.) Its terminal or journal shows each
  connection; `lt48d -v` shows every request. Without access to the
  adapter (step 2) it cannot open it.
- **"In use by another program"**: the application is already running
  (started twice, say). Abort ends this copy; the first one carries on.
  An LT48 server older than 0.2 did not answer a second copy at all, and
  it hung with no window (end it with `kill`).
- **A log for a problem report:** `USB2LT48_LOG=/home/you/u48.log wine
  ...` (the shim's log; `tools/usb2lt48_setup/README.md`, "Logs and captures"). Inside Wine use forward
  slashes or a Linux path: a backslash typed through a shell may be eaten.

## Under WSL only (the developer's setup)

The adapter is passed from Windows to Linux with
[usbipd-win](https://github.com/dorssel/usbipd-win): `usbipd attach --wsl
--busid BUSID` (Windows loses it until `usbipd detach`). WSL drops the
attachment when it stops its virtual machine after an idle minute;
`--auto-attach` attaches it again by itself.
