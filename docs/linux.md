# Running it on Linux (experimental)

The Windows application runs under [Wine](https://www.winehq.org/) with the
same shim DLL as on Windows. Under Wine the DLL does not drive the adapter
itself: it sends every transfer to `u48burnerd`, a small native Linux
program that drives the adapter through libusb (`burner/README.md`). No
USB2LPT driver is needed on Linux.

**Experimental.** It has been run only on the developer's own setup:
DataMan-48 with the real LT48, Wine 10.0, Ubuntu 26.04 under WSL2 (the
adapter passed to Linux with usbipd). There it starts, finds the programmer
and recovers from unplugging the adapter. Steps marked **untried** have not
been done at all; they are our best guess. Reports of what worked and what
did not are welcome.

Not tried yet anywhere on Linux:
- Linux without WSL (a PC or a virtual machine of its own).
- Distributions other than Ubuntu 26.04, and Wine versions other than 10.0.
- The LabTool-48 software (only DataMan-48 so far).
- Programming a device (not tried on Windows either).

## What you need

- The hardware, as on Windows: a USB2LPT 1.7 adapter with its stock
  firmware, the Driver Board and the LT48 (README, "Getting the hardware").
- The application's own files: see step 5.
- A Windows PC, until the next release (steps 4 and 5).

## 1. Packages

On Ubuntu (tried, 26.04):

```
sudo apt install build-essential pkg-config libusb-1.0-0-dev python3 git wine winetricks
```

Ubuntu 26.04's Wine runs 32-bit programs (the application is one) in its
"experimental wow64 mode" with no extra setup. Older Wine packages may need
32-bit support added first (**untried**).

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

## 3. The burner

Get the source and build `u48burnerd` (from the repository root):

```
git clone https://github.com/seang7493/usb2lt48.git
cd usb2lt48
mkdir -p ~/usb2lt48
F="-Wall -Wextra -O2 -I shim -I tools/linux -I tools/common -I burner"
C="shim/u48_session.c shim/u48_core.c tools/linux/u48_usb_linux.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c tools/common/u48_msgpack.c"
gcc $F -o ~/usb2lt48/u48burnerd burner/u48burnerd.c $C $(pkg-config --cflags --libs libusb-1.0)
```

## 4. The firmware extension and the shim DLL

The burner loads the firmware extension into the adapter (into its RAM;
nothing is ever flashed). It needs the extension as a hex file, which no
release contains yet. The application needs a shim DLL that can reach the
burner, which the 1.0 release does not have (it came out before the burner).
Until the next release, both come from a build of the repository on Windows
(README, "Building"):

```
tools\build_firmware.cmd
tools\build_shim.cmd
```

Copy `build\usb2lt48.hex`, `build\usb2lt48.dll` and `build\usb2lt48_run.exe`
to the Linux PC, e.g. into `~/usb2lt48/`.

Building them on Linux is **untried**: the extension needs the ASEM-51
assembler (its Windows version `ASEMW.EXE` under Wine, or its own Linux
version) and then `python3 tools/add_crc.py usb2lt48.hex`; the DLL would
need a 32-bit Windows cross-compiler such as MinGW, which the project does
not use.

## 5. The application's files

Any one of these:

- **Installed on Windows, copied over** (tried): install the application on
  a Windows PC with `usb2lt48_setup.exe` (README, "Installing and using"),
  and copy its folder, `%LOCALAPPDATA%\Programs\USB2LT48\<Name>\`, to the
  Linux PC. Replace the `usb2lt48.dll` in it with the one from step 4.
- **`usb2lt48_setup.exe` under Wine** (**untried**): `wine
  usb2lt48_setup.exe`, pick the application's `SETUP.EXE`, then replace the
  installed `usb2lt48.dll` as above. It installs into the Wine prefix
  (`~/.wine/drive_c/users/$USER/AppData/Local/Programs/USB2LT48/<Name>/`).
- **Unpacked** (**untried** under Wine): `lt48_extract.exe --extract
  SETUP.EXE DIR` takes the files out of the installer without running it
  (built on Windows, README "Building"; also untried under Wine). Put
  `usb2lt48.dll` and `usb2lt48_run.exe` from step 4 beside them.

Then give Wine the MFC library the application needs (without it the
application exits at once):

```
winetricks -q mfc42
```

## 6. Running it

1. Connect the adapter, the Driver Board and the LT48 (parallel cable at
   most 2 m), and switch the LT48 on.
2. Start the burner and leave it running (a terminal of its own):

   ```
   ~/usb2lt48/u48burnerd --extension ~/usb2lt48/usb2lt48.hex
   ```

   It waits for the application on 127.0.0.1, port 48480; Ctrl+C stops it.
3. Start the application through its launcher, from its folder:
   - installed by `usb2lt48_setup`: `wine <Name>.exe` (the launcher named
     after the application; tried);
   - unpacked: `wine usb2lt48_run.exe LT48WDR.exe` (or `DatamanWDR.exe`;
     **untried** with the application, tried with a test program).

   Under Wine the shim finds the burner by itself. When the application
   opens the programmer, the burner loads the extension, powers the Driver
   Board and resets the LT48, as on Windows.

Unplugging the adapter does no harm: the burner opens it again when it is
back, and the shim asks Retry / Ignore if a transfer was running (it
presses Retry by itself when the adapter is back).

## If something goes wrong

- **The application does nothing visible:** start it with
  `WINEDEBUG=err+module wine ...`. "MFC42.DLL not found" means step 5's
  `winetricks -q mfc42` is missing.
- **"The hooks could not be installed"**: the launcher's message names the
  reason; with Wine it is usually a DLL the application could not load
  (the same `WINEDEBUG` setting shows which).
- **The programmer is not found:** is the burner running? Its terminal
  shows each connection; `u48burnerd -v` shows every request. Without
  access to the adapter (step 2) it cannot open it.
- **A log for a problem report:** `USB2LT48_LOG=/home/you/u48.log wine
  ...` (the shim's log; `tools/usb2lt48_setup/README.md`, "Logs and captures"). Inside Wine use forward
  slashes or a Linux path: a backslash typed through a shell may be eaten.

## Under WSL only (the developer's setup)

The adapter is passed from Windows to Linux with
[usbipd-win](https://github.com/dorssel/usbipd-win): `usbipd attach --wsl
--busid BUSID` (Windows loses it until `usbipd detach`). WSL drops the
attachment when it stops its virtual machine after an idle minute;
`--auto-attach` attaches it again by itself.
