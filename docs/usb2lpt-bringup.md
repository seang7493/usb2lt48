# Bringing up a blank USB2LPT 1.7 board

How to put the USB2LPT firmware into the boot EEPROM of a CY7C68013A
board whose EEPROM is empty, so that it becomes a USB2LPT 1.7. This
covers a new board and a CY7C68013A development board alike.

The steps follow the USB2LPT author's own WebUSB burner page and his
source code. **They have not yet been tried as written here.** The
adapter this project was developed on came already programmed. Please
report what differs.

## First: does your board need this?

Most USB2LPT boards are sold already programmed, but don't assume it.
Plug the board in, open Device Manager, and look at the device's
*Properties → Details → Hardware Ids*:

| Hardware ID starts with | The board | What to do |
|---|---|---|
| `USB\VID_16C0&PID_06B3` | runs USB2LPT firmware | Nothing here: install the USB2LPT driver if Windows has none, then run `build\usb2lpt_probe.exe --no-timing`. If it reports a firmware date other than 2011-09-22, burn that build: see "A different firmware date" below. |
| `USB\VID_04B4&PID_8613` | is a blank FX2 | Follow this guide. |
| anything else | runs some other firmware, or is not an FX2 board at all (a USB printer adapter, for example, shows up under *Printers* or as *USB Printing Support*) | See "What the board needs". A printer adapter cannot be used. |

## What the board needs

- A **CY7C68013A** (FX2LP), in the SSOP or QFN package.
- A serial **EEPROM of 24C64 or larger at I²C address A2h**, with two
  address bytes. The USB2LPT 1.7 uses this, and so do most CY7C68013A
  development boards. Some development boards have a jumper that
  disconnects the EEPROM.
- **An EEPROM that is blank.** At power-up the FX2 only boots from the
  EEPROM if it holds a firmware image. Otherwise it appears on USB as the
  Cypress default device, **VID 04B4, PID 8613**, and accepts firmware
  into its RAM. That is the state this procedure starts from.

If the EEPROM already holds some other firmware, the board boots that
firmware instead. On a board with an EEPROM jumper, open the jumper
while you plug the board in. Close it again once Windows has found the
04B4/8613 device, because the burner still needs to reach the EEPROM.
The FX2 reads the EEPROM only at power-up.

## What you need on the PC

- **Windows 8 or later.** A web page can only talk to a device that uses
  Microsoft's WinUSB driver. WinUSB is part of Windows, but Windows does
  not choose it for these boards by itself, because neither the blank
  FX2 nor the USB2LPT firmware asks for it. You assign it by hand in
  Device Manager (see "Assigning WinUSB" below). This uses only
  Microsoft's own signed files and changes nothing else.
- **Chrome or Edge.** The burner page uses WebUSB, which Firefox lacks.
- The author's **burner page**:
  [heha.fwh.is/usb/USB2LPT/Brenner.htm](https://heha.fwh.is/usb/USB2LPT/Brenner.htm).
  It is in German and shows its progress only in the browser's console.
  It fetches the firmware `USB2LPT2.IIC` from the author's site by
  itself. That file is the build of 2011-09-22, the one USB2LT48 needs
  (checked: byte for byte the same as the copy in `usb2lpt.zip`).
- The **USB2LPT driver** (`usb2lpt.inf` and `usb2lpt.sys` from the
  author's `usb2lpt.zip`, linked from the
  [USB2LPT home page](https://heha.fwh.is/usb/USB2LPT/index.en.htm)).
  The driver is signed: it installed on 64-bit Windows 10 without
  issue.

The page's German words:

| On the page or in the console | Means |
|---|---|
| Verbinden / Trennen | Connect / Disconnect |
| Seriennummer | serial number |
| Firmware geladen, Länge = 3602 Bytes | firmware fetched, 3602 bytes |
| Lade IIC-Daten in RAM... / Starte neu... | loading the firmware into RAM / restarting |
| Firmware arbeitet, Seriennummer abfragen... | firmware running, reading the serial number |
| Seriennummer lautet N | the serial number is N (-1: none yet) |
| Brenne Firmware... | writing the firmware to the EEPROM |
| Vergleiche EEPROM... | reading it back to compare |
| Erste Ungleichheit bei Adresse X! | **first difference at address X: the write failed** |
| Fertig. | done |

## Steps

1. **Plug the board in.** Windows finds a device without a driver
   (04B4/8613; check its hardware ID as above). Assign it **WinUSB** (see
   "Assigning WinUSB" below).

2. **Load the firmware into RAM.** Open the burner page in Chrome or
   Edge. Press F12 and open the *Console* tab. Wait for "Firmware
   geladen, Länge = 3602 Bytes". Click **Verbinden** and choose the
   Cypress device. The console shows "Lade IIC-Daten in RAM..." and
   "Starte neu...".

   The board now runs the USB2LPT firmware from RAM. It leaves the USB
   bus and comes back as a new device: **USB2LPT, VID 16C0, PID 06B3**.

3. **Give the new device WinUSB too.** Find the device whose hardware
   ID starts with `USB\VID_16C0&PID_06B3`. If there are several, pick
   the one with `&MI_00` (interface 0). Assign it **WinUSB** in the same
   way.

4. **Burn the EEPROM.** Reload the burner page and open the console
   again. If the board is new, type a serial number into
   *Seriennummer*. Any number other than 0 will do. The page writes it
   only if the EEPROM holds no serial number yet, into the EEPROM's
   last four bytes. Click **Verbinden** and choose the USB2LPT device.
   The console shows "Brenne Firmware...", "Vergleiche EEPROM..." and
   "Fertig.".

   If "Erste Ungleichheit bei Adresse ..." appears, the EEPROM does not
   hold the firmware: repeat this step. If it keeps failing, check the
   EEPROM's size and address (see "What the board needs").

5. **Install the USB2LPT driver.** Unplug the board and plug it in
   again. It now boots the firmware from its EEPROM, as USB2LPT
   16C0/06B3, but still with WinUSB. In Device Manager, open that
   device and choose *Update driver → Browse my computer → Let me pick →
   Have Disk*. Point it at `usb2lpt.inf`. Afterwards the adapter appears
   as an LPT port under *Ports (COM & LPT)*.

6. **Check it.** From the repository root:

   ```
   build\usb2lpt_probe.exe --list
   build\usb2lpt_probe.exe --no-timing
   ```

   The first should list the adapter as a supported USB2LPT 1.7. The
   second opens it and checks that it runs the firmware of 2011-09-22.

## Assigning WinUSB

In Device Manager, right-click the device and choose:

1. *Update driver → Browse my computer for drivers → Let me pick from a
   list of available drivers on my computer*.
2. If a list of device types appears, choose *Universal Serial Bus
   devices*.
3. Manufacturer **WinUsb Device**, model **WinUsb Device**, then *Next*.
4. Windows warns that it cannot verify that the driver is compatible.
   Answer *Yes*. The driver is Microsoft's, but this device does not
   name it.

To undo it, uninstall the device in Device Manager and plug the board in
again, or choose another driver for it the same way.

**Zadig** ([zadig.akeo.ie](https://zadig.akeo.ie/)) does the same in a
few clicks: *Options → List All Devices*, select the device by its USB
ID, choose WinUSB, *Install Driver*. It writes a small INF for the
device and signs it with a certificate it makes and adds to the
computer's trusted certificate stores. Device Manager avoids that.

## A different firmware date

If the board already runs USB2LPT firmware, but not the build of
2011-09-22, start at step 3 above. The board is already the 16C0/06B3
device, so step 4 burns the right build over the old one, and step 5
puts the USB2LPT driver back. Alternatively, the property page's
firmware update (below) can do it with the `USB2LPT2.IIC` from
`usb2lpt.zip`. Not tried either way.

## Other ways, and one that is not one

- **The property page's firmware update** (the USB2LPT driver's page in
  Device Manager) cannot bring up a blank board. It works through the
  firmware already running on the adapter, so it can only replace
  USB2LPT firmware with other USB2LPT firmware.
- **`Brenner.exe`** in the author's `usb2lpt.zip` (`src/fw-utils`) does
  the same as the web page from the command line. It needs Cypress's old
  `EZUSB.SYS` driver for the 04B4/8613 device, which is 32-bit and from
  the Windows XP era. It is an option on XP only.
