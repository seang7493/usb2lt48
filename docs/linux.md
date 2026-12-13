# Running it on Linux (experimental)

The Windows application runs under [Wine](https://www.winehq.org/) with the
same shim DLL as on Windows. Under Wine the DLL does not drive the adapter
itself: it sends every transfer to `lt48d`, a small native Linux
program that drives the adapter through libusb (`server/README.md`). No
USB2LPT driver is needed on Linux.

**Experimental.** It has been run only on the developer's own setups, with
the real LT48 and Wine 10.0 on Ubuntu 26.04:

- on a PC with Ubuntu 26.04.1 installed (no WSL, no virtual machine),
  set up four times by following these steps: LabTool-48 and DataMan-48
  each read a chip, programmed it and verified it, installed with
  `usb2lt48_setup.exe` under Wine, with the LT48 server started by systemd when the
  application connects; a second copy of the application said the
  programmer was in use, and Abort ended it;
- under WSL2 on Windows (the adapter passed to Linux with usbipd):
  DataMan-48 starts, finds the programmer and recovers from unplugging the
  adapter.

Steps marked **untried** have not been done at all; they are our best
guess. Reports of what worked and what did not are welcome.

Not tried yet anywhere on Linux:
- Linux in a virtual machine of its own.
- Distributions other than Ubuntu 26.04, and Wine versions other than 10.0.

## What you need

- The hardware, as on Windows: a USB2LPT 1.7 adapter with its stock
  firmware, the Driver Board and the LT48 (README, "Getting the hardware").
- The application's own installer: see step 6.
- From release 1.1 or later: `usb2lt48_setup.exe` and
  `usb2lt48_tools.zip` (steps 5 and 6). Until it is out, a Windows PC to
  build them (step 5).

## Before you start

- Put the release's files (`usb2lt48_setup.exe`, `usb2lt48_tools.zip`)
  and the application's installer on the Linux PC first, somewhere
  easy to find such as `~/Downloads`: on a PC with few USB ports the
  adapter may later need the port your USB stick uses.
- The PC needs the network for steps 1, 4 and 6 (`apt`, `git` and
  `winetricks` download).

## 1. Packages

On Ubuntu (tried, 26.04):

```
sudo apt install build-essential pkg-config libusb-1.0-0-dev python3 git unzip wine winetricks
```

Ubuntu 26.04's Wine runs 32-bit programs (the application is one) in its
"experimental wow64 mode" with no extra setup. Every 32-bit program it
starts prints a line such as `err:environ:init_peb starting ... in
experimental wow64 mode`: that is harmless. Older Wine packages may need
32-bit support added first (**untried**).

Ubuntu keeps Wine's `wineserver` off the PATH, and `winetricks` (step 6)
then stops with "wineserver not found". Tell it where it is: this line
sets it in the terminal you are using and adds it to the end of
`~/.bashrc` for every later one (tried, 26.04):

```
export WINESERVER=/usr/lib/x86_64-linux-gnu/wine/wineserver && echo "export WINESERVER=$WINESERVER" >> ~/.bashrc
```

Run it once only (each run adds another line to `~/.bashrc`).

Never run `wine`, `winecfg` or `winetricks` with `sudo`: that makes a
separate Wine folder for root (`/root/.wine`), which your programs never
see.

## 2. Wine's first start, and its screen resolution

Wine sets up its folder, `~/.wine`, the first time it runs. That takes a
minute or more and shows a small progress window, whose text may be too
small to read: leave it, it closes by itself. Do it on its own, so that it
is not mistaken for our setup being slow (tried):

```
wineboot --init
```

It prints a dozen or more lines starting with `err:` (ole, rpcss,
setupapi, rpc) and `init_peb`; on a first start they are normal, and the
prompt may come back before the last of them.

On a high-resolution screen everything Wine draws is tiny at its default
of 96 DPI, our setup and the application included. Wine has no automatic
setting, and GNOME's own scaling (125 %, say) is no guide, because Wine is
not scaled with it. The size is yours to choose, with `winecfg`; but at 96
DPI `winecfg` itself is too small to use. So first paste this into the
same terminal: it gives Wine a readable starting size from the screen's
height (at least 1600 pixels, as on 3K and 4K screens: 192,
twice the default; at least 1200: 144; less: 96) and leaves a size you have
already set alone (tried on a 3072x1728 screen: 192). If `WINESERVER`
from step 1 is not set in this terminal it stops and says so (this check
**untried**):

```
if [ -z "$WINESERVER" ]; then
    echo "WINESERVER is not set: do step 1 (or open a new terminal) first"
else
    H=$(xrandr --current 2>/dev/null | awk '/\*/ { split($1, r, "x"); print r[2] + 0; exit }')
    D=96
    [ "${H:-0}" -ge 1200 ] && D=144
    [ "${H:-0}" -ge 1600 ] && D=192
    $WINESERVER -w
    if wine reg query 'HKCU\Control Panel\Desktop' /v LogPixels >/dev/null 2>&1; then
        echo "Wine's DPI is already set: left alone"
    else
        wine reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d $D /f >/dev/null
        echo "Wine's DPI set to $D (screen height ${H:-unknown})"
    fi
    $WINESERVER -w
fi
```

It must run before step 6: Wine takes the size only when it starts, and
keeps it while any Wine program runs (the `$WINESERVER -w` lines wait for
Wine to end). With several screens it goes by the first one `xrandr`
lists.

Then choose your size: run `winecfg`, and on its **Graphics** tab set
**Screen resolution** until the sample text is a comfortable size, then
OK (on a 3K laptop screen 192 to 200 was right). The same works at any
later time. This applies to every
program in the Wine folder, your other Wine programs too, and takes
effect for programs started afterwards: close every Wine program first,
or end them all with `$WINESERVER -k`.

## 3. Access to the adapter

Let your user open the adapter without root: save this rule as
`/etc/udev/rules.d/60-usb2lpt.rules` (writing there needs root; this
command does it):

```
echo 'SUBSYSTEM=="usb", ATTR{idVendor}=="16c0", ATTR{idProduct}=="06b3", GROUP="plugdev", MODE="0660"' | sudo tee /etc/udev/rules.d/60-usb2lpt.rules
```

then

```
sudo udevadm control --reload
sudo usermod -aG plugdev $USER
```

Log out and in again (for the group), and plug the adapter in again (for
the rule).

## 4. The LT48 server

The LT48 server and the files of step 5 go into a folder of their own,
`~/usb2lt48-run`, apart from the source in `~/usb2lt48` (the commands in
the later steps use these names). Get the source and build `lt48d`:

```
cd ~
git clone https://github.com/seang7493/usb2lt48.git
cd usb2lt48
```

If `~/usb2lt48` is already there from an earlier try, bring it up to
date instead of cloning (tried):

```
cd ~/usb2lt48
git pull
```

Then, in either case:

```
mkdir -p ~/usb2lt48-run
F="-Wall -Wextra -O2 -I shim -I tools/linux -I tools/common -I server"
C="shim/u48_session.c shim/u48_core.c tools/linux/u48_usb_linux.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c tools/common/u48_msgpack.c"
gcc $F -o ~/usb2lt48-run/lt48d server/lt48d.c $C $(pkg-config --cflags --libs libusb-1.0)
```

## 5. The firmware extension and the tools

The LT48 server loads the firmware extension into the adapter (into its
RAM; nothing is ever flashed). It loads it from a hex file,
`usb2lt48.hex`. The shim DLL carries its own copy, but that copy is used
only on Windows: under Wine the LT48 server drives the adapter, so the hex
file must be there, unpacked. Without it every connection fails ("claim
failed: Cannot open .../usb2lt48.hex" in the LT48 server's log) and the
application never finds the programmer.

Unpack the release's tools into `~/usb2lt48-run/` (tried with that
release's files before it came out):

```
unzip usb2lt48_tools.zip -d ~/usb2lt48-run
```

That gives `usb2lt48.hex`, and `usb2lt48.dll`, `usb2lt48_run.exe` and
`lt48_extract.exe` for step 6's other ways.

The 1.0 release has no hex file in its zip. Until 1.1 is out, build
the files from the repository on Windows (README, "Building"):

```
tools\build_firmware.cmd
tools\build_shim.cmd
```

and copy `build\usb2lt48.hex`, `build\usb2lt48.dll` and
`build\usb2lt48_run.exe` into `~/usb2lt48-run/` on the Linux PC.

Building them on Linux is **untried**: the extension needs the ASEM-51
assembler (its Windows version `ASEMW.EXE` under Wine, or its own Linux
version) and then `python3 tools/add_crc.py usb2lt48.hex`; the DLL would
need a 32-bit Windows cross-compiler such as MinGW, which the project does
not use.

## 6. The application's files

Any one of these:

- **`usb2lt48_setup.exe` under Wine** (tried):
  `wine usb2lt48_setup.exe`, and pick the application's original
  installer (for example `wadv467.exe` for LabTool-48). It installs into
  the Wine folder
  (`~/.wine/drive_c/users/$USER/AppData/Local/Programs/USB2LT48/<Name>/`),
  with an entry in the applications menu and an icon on the desktop.

  **Wine's windows may open behind the terminal** (tried, GNOME on
  Wayland): setup's dialogs, and later the application's, can appear
  underneath the window you started them from, so it looks as if nothing
  happened. Look for them with Alt+Tab or in the Activities overview.

  **Log out and in once after setup, before you use the menu entry.**
  Until then the applications menu may run a copy of the entry from
  before setup repaired it (below), and the application fails to start
  from the menu. The desktop icon works at once.

  Wine turns setup's shortcuts into the menu entry and the desktop icon a
  moment after setup closes. When Linux runs from a removable drive (a USB
  stick or external disk), Wine gives that drive's partitions letters too
  (`/` was `E:` on one such PC and `F:` on another, after the EFI
  partition), and may name the Wine folder in them through one
  (`WINEPREFIX="/home/you/.wine/dosdevices/f:/home/you/.wine"`), which
  works only while Wine has that letter; setup then puts the plain path
  in by itself (tried). **Log out and in before using the menu entry**:
  the menu keeps the entry it read before the repair until then (the
  desktop icon works at once). The 1.0 setup and release candidates before
  1.0.217 do not repair the entries: check with

  ```
  grep WINEPREFIX ~/.local/share/applications/wine/Programs/USB2LT48/*.desktop ~/Desktop/*.desktop
  ```

  Each should say `WINEPREFIX="/home/you/.wine"`. If one has
  `/dosdevices/`, put the plain path in (tried by editing the files by
  hand; this command **untried**), then log out and in (the menu keeps
  its old copy until then; the desktop icon works at once):

  ```
  sed -i 's|WINEPREFIX="[^"]*"|WINEPREFIX="'"$HOME"'/.wine"|' ~/.local/share/applications/wine/Programs/USB2LT48/*.desktop ~/Desktop/<Name>.desktop
  ```

  Setup's DLL reaches the LT48 server by itself: nothing needs replacing.
  The 1.0 setup's DLL cannot; with it, copy `usb2lt48.dll` from step 5 over
  the installed one.
- **Installed on Windows, copied over** (tried): install the application on
  a Windows PC with `usb2lt48_setup.exe` (README, "Installing and using"),
  and copy its folder, `%LOCALAPPDATA%\Programs\USB2LT48\<Name>\`, to the
  Linux PC. With the 1.0 setup, replace the `usb2lt48.dll` in it with the
  one from step 5.
- **Unpacked** (tried, under Wine): `wine ~/usb2lt48-run/lt48_extract.exe
  --extract INSTALLER DIR` takes the files out of the installer without
  running it. Put `usb2lt48.dll` and `usb2lt48_run.exe` from step 5
  beside the files.

Then give Wine the MFC library the application needs (without it the
application exits at once; tried):

```
winetricks -q mfc42
```

It downloads Microsoft's Visual C++ 6 runtime, so it needs the network.
It prints warnings, each twice, which are expected here: "Unknown file
arch of /usr/bin/wine", "You are using a 64-bit WINEPREFIX ... many verbs
only install 32-bit versions" and "WoW64 type could not be detected". It
prints no "done" line: it just returns to the prompt. To check that it
worked (tried, 26.04):

```
ls ~/.wine/drive_c/windows/syswow64/mfc42.dll
```

## 7. Running it

1. Connect the adapter, the Driver Board and the LT48 (parallel cable at
   most 2 m), and switch the LT48 on.
2. Let systemd start the LT48 server when the application first connects
   (socket activation; tried):

   ```
   mkdir -p ~/.config/systemd/user
   cp ~/usb2lt48/server/lt48d.socket ~/usb2lt48/server/lt48d.service ~/.config/systemd/user/
   systemctl --user daemon-reload
   systemctl --user enable --now lt48d.socket
   ```

   systemd then listens on 127.0.0.1, port 14848, from every login, and
   starts the LT48 server with the first connection. It runs
   `~/usb2lt48-run/lt48d --extension ~/usb2lt48-run/usb2lt48.hex` (edit
   `ExecStart` in the copied `lt48d.service` if yours are elsewhere, then
   `systemctl --user daemon-reload`). Its log: `journalctl --user -u lt48d
   -f`. Before running a tool that opens the adapter itself, such as the
   loader or a stress test, stop it (`systemctl --user stop lt48d`); the
   application's next connection starts it again. `systemctl --user
   disable --now lt48d.socket` turns this off.

   **Upgrading from an earlier setup:** the LT48 server was called
   `u48burnerd` until 2026-12-08. An old `u48burnerd.service` left
   enabled is restarted every 2 seconds for ever once its program is gone,
   filling the journal with "Unable to locate executable". Remove it
   first:

   ```
   systemctl --user disable --now u48burnerd
   rm ~/.config/systemd/user/u48burnerd.service
   systemctl --user daemon-reload
   ```

   A `lt48d.service` enabled on its own (started at every login) also
   still works; to change over to the socket, `systemctl --user disable
   --now lt48d` first.

   **Without systemd** (SysV init, as on Devuan or Slackware; **untried**
   on such a system, tried under WSL as an ordinary user): the script
   `server/lt48d.init` starts the LT48 server at boot, for the whole PC,
   as the user you name (who must be in `plugdev`, step 3), from that
   user's `~/usb2lt48-run`. As root:

   ```
   cp ~/usb2lt48/server/lt48d.init /etc/init.d/lt48d
   chmod 755 /etc/init.d/lt48d
   echo 'LT48D_USER=you' > /etc/default/lt48d
   update-rc.d lt48d defaults
   /etc/init.d/lt48d start
   ```

   (`update-rc.d` on Debian-like systems; elsewhere `chkconfig --add
   lt48d` or the system's own tool.) `LT48D_DIR=` in the same file
   points it elsewhere. Its log goes to syslog (ident `lt48d`);
   `/etc/init.d/lt48d status`, `stop` and `restart` do the rest. For other
   service managers (OpenRC, runit, s6, dinit, inetd) `lt48d` has the
   options their scripts need: `server/README.md`, "Service managers".

   Or start the LT48 server by hand, in a terminal of its own, and leave
   it running (Ctrl+C stops it; it also stops when the terminal closes or
   you log out):

   ```
   ~/usb2lt48-run/lt48d --extension ~/usb2lt48-run/usb2lt48.hex
   ```
3. Start the application:
   - installed by `usb2lt48_setup`: from the applications menu (after
     logging out and in once, step 6), the desktop icon, or the launcher
     named after the application in its folder (all tried):

     ```
     cd ~/.wine/drive_c/users/$USER/AppData/Local/Programs/USB2LT48/<Name>
     wine <Name>.exe
     ```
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
  `WINEDEBUG=err+module wine ...`. "MFC42.DLL not found" means step 6's
  `winetricks -q mfc42` is missing.
- **The menu entry or desktop icon does nothing** (the pointer spins, then
  nothing): the Wine folder in its `Exec=` line, step 6. With a repaired
  entry, the menu still holds the copy it read first (tried, GNOME): log
  out and in. `journalctl --user` shows `wine: chdir to
  /home/you/.wine/dosdevices/f:/... : No such file or directory` (any
  letter), or Wine failing to start on a folder named
  `F:\home\you\.wine`. Starting from a terminal always works.
- **The desktop icon says "Untrusted Desktop File"** (GNOME): right-click
  it and choose Allow Launching, once.
- **Everything is tiny:** step 2. A changed setting seems to do nothing
  while a Wine program still runs: close them all (`$WINESERVER -k`), and
  do not use `sudo`.
- **The application hangs**, or will not close: end every Wine program
  with `$WINESERVER -k` (step 1; on Ubuntu plain `wineserver` is not on
  the PATH: `/usr/lib/x86_64-linux-gnu/wine/wineserver -k`). If you can,
  first save the LT48 server's log (`journalctl --user -u lt48d`) for a
  report.
- **Paths:** Wine shows `/` as drive `Z:`, and may also give it another
  letter (`E:`, `F:` or later when Linux runs from a removable drive). `Z:/home/you/...` works
  either way.
- **"The hooks could not be installed"**: the launcher's message names the
  reason; with Wine it is usually a DLL the application could not load
  (the same `WINEDEBUG` setting shows which).
- **The programmer is not found:** is the LT48 server running? (Started in a
  terminal, it stopped when you logged out; with systemd, `systemctl
  --user status lt48d.socket lt48d`.) Its terminal or journal shows each
  connection; "claim failed: Cannot open .../usb2lt48.hex" means step 5's
  hex file is missing. `lt48d -v` shows every request. Without access to
  the adapter (step 3) it cannot open it.
- **"In use by another program"**: the application is already running
  (started twice, say). Abort ends this copy; the first one carries on.
  An LT48 server older than 0.2 did not answer a second copy at all, and
  it hung with no window (end it with `kill`).
- **A log for a problem report:** `USB2LT48_LOG=/home/you/u48.log wine
  ...` (the shim's log; `tools/usb2lt48_setup/README.md`, "Logs and
  captures"). Use a Linux path, or forward slashes: a backslash typed
  through a shell may be eaten. The log and a capture
  (`USB2LT48_CAPTURE`) are only ever added to, a capture quickly: set them
  for the report, not for good, and delete them afterwards. The LT48
  server writes no file of its own; under systemd its log is in the
  journal, which keeps its own size in check.

## Under WSL only (the developer's setup)

The adapter is passed from Windows to Linux with
[usbipd-win](https://github.com/dorssel/usbipd-win): `usbipd attach --wsl
--busid BUSID` (Windows loses it until `usbipd detach`). WSL drops the
attachment when it stops its virtual machine after an idle minute;
`--auto-attach` attaches it again by itself.
