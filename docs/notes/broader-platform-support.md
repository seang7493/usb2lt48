# Broader platform support: ideas note

Status: ideas only (owner, 2026-12-05). Nothing decided, nothing written
or tried. Direction liked by the owner: a native Linux LT48 server (option
3 below), as the path to Wine, native Linux programs and more programmers,
and to an adapter used over the network from any OS.

## Where we are

Everything runs on Windows (XP SP3 and later) through the stock
`USB2LPT.SYS`. Above the USB transport all of our code is user mode: the
shim takes the WinDriver calls over at the import table, so the old
WinDriver kernel driver is never needed. `u48_session.c` already sits
behind a transport interface (`u48_usb.c` is the only one today).

What we use of `USB2LPT.SYS` (`usb2lpt-findings.md`, "Driver interface"):

| Call | On the wire |
|---|---|
| `IOCTL_VLPT_OutIn` | bulk EP2 OUT, replies on bulk EP6 IN |
| `IOCTL_VLPT_AbortPipe` | ends a posted read whose reply never comes |
| `IOCTL_VLPT_XramRead` / `XramWrite` | vendor request A3h (extension load and check) |
| `IOCTL_VLPT_EepromRead` | vendor request A2h (stock firmware check) |
| `IOCTL_VLPT_GetLastError` | last USBD status, for error reports |
| `IOCTL_VLPT_UserCfg` (read only) | `usb2lpt_probe` only: is it really `USB2LPT.SYS` |

## ReactOS

Not tried. Our images pass the XP SP3 import check, and ReactOS aims at
NT 5.2 compatibility, so the user-mode side has a fair chance. The risk is
`USB2LPT.SYS` on ReactOS's USB stack: several bulk transfers in flight,
AbortPipe, the EEPROM read, re-enumeration. Full speed is a fallback if
its EHCI driver is the problem. ReactOS does not check driver signatures.

First tries, in order: `usb2lpt_probe --list` / `--no-timing`, the loader
self-test, a short `usb2lt48_stress` with `--inject-timeouts`,
`test_shim_hw`, the application. Use the XP build. Real hardware rather
than a VM (VM USB passthrough is one more unknown).

Watch the driver's port trapping (debug registers, IDT): off by default
on NT/XP according to its change log, but `Usb2lpt.c` around line 1442
sets defaults including the debug-register flag. Check it is off.

## A cut-down driver

If the driver ever had to change (ReactOS, Wine option 1):

- Keep: the calls in the table above, PnP, power, create/close. Range
  check AbortPipe's pipe number.
- Drop: port trapping (most of `Vlpt.c`, likely `amd64.asm`), the
  parallel port class interface (`IOCTL_INTERNAL_*`, the LPT number),
  `EepromWrite`, `AnchorDownload`, `RamRead/RamWrite` (confirm first),
  `AccessCnt`, WMI, the write cache. Refusing feature register writes
  (opcode 0Fh) in OutIn would make the EEPROM caution impossible to break.
- Same IOCTL codes and buffers, so every tool works with either driver;
  same interface GUID or `usb2lpt_dev.c` looks for both. Same VID/PID, so
  it is one driver or the other per adapter (own INF).
- Its own name (e.g. `u48usb.sys`), not one that reads as a USB2LPT
  release. It would be a derived work: sharing it needs the author's
  agreement (no licence statement found in the sources). Never in this
  repository.
- 64-bit Windows Vista and later need a signed driver (Windows 10/11:
  Microsoft attestation signing, EV certificate): realistically a
  ReactOS / 32-bit option only.

Alternative: WinUSB (Microsoft's signed generic driver, XP SP2+ through
its co-installer) covers everything in the table with our own user-mode
code: bulk pipes, `WinUsb_AbortPipe`, the A2h/A3h vendor requests. No
third-party driver, no signing, no licence question. A larger change to
the "through the stock driver" design; WinUSB on ReactOS not checked.

## Wine on Linux

Three routes:

1. Run `USB2LPT.SYS` inside Wine's kernel emulation on its libusb-based
   USB bus driver. Incomplete URB support, no real ring 0: fragile. No.
2. A Wine DLL with a Unix side calling libusb directly. Lean, but built
   on Wine internals that are not a stable interface.
3. **A native Linux LT48 server (`lt48d`, libusb) that the shim reaches
   over a local socket.** Our own interface, any Wine version. The socket
   adds tens of microseconds per call against ~260 us of USB round trip.

### Option 3 in more detail

LT48 server:
- Finds the adapter by VID/PID; builds the same `USB\VID_...&PID_...&REV_...`
  strings from the descriptors, so the whole-string hardware ID rule and
  `USB2LT48_ACCEPT_HWID` still hold. Instance IDs stay opaque.
- Claims the interface (exclusive: "one program per adapter").
- EP2 OUT writes, a pool of EP6 IN reads (libusb async), A3h XRAM and
  A2h EEPROM reads (setup packets: `usb2lpt-findings.md`, "On the wire:
  the USB requests behind each IOCTL"). Cancelling a transfer replaces
  AbortPipe.
- Hotplug for unplug and replug (the idle watcher's logic), including the
  re-enumeration after `usb2lt48_speed`.
- Never writes the EEPROM or the feature register.
- A udev rule for non-root access. Local TCP on 127.0.0.1 is the safest
  socket across Wine versions (AF_UNIX support in Wine is newer).
- `usb2lt48_run` can start it (Wine can start a Unix program), or it
  runs as a user service.

Shim (the split is in "Layers for what comes after"):
- A remote back end beside the local one: the driver interface turns the
  application's calls into transfers as now, and sends them to the LT48 server
  instead of running the core and session in-process. Chosen at run time:
  Wine detected through `wine_get_version` in ntdll by GetProcAddress (XP
  rule kept), or an env var. The Windows path and the XP build stay as
  they are.
- The LT48 server loads the extension and checks the stock firmware itself
  (`u48_ext.c` goes with the core and session).
- The low-level tools (loader, stress, speed, send) work on packets and
  USB directly: built natively for Linux on the LT48 server's USB code rather
  than going through the LT48 server.
- Capture files: driver interface records unchanged; the USB layer from
  Linux usbmon in Wireshark unless the LT48 server records it.

Install: `usb2lt48_setup` and `lt48_extract` are plain Win32; the
InstallShield 3 installer (16-bit) never has to run. Wine makes desktop
entries from Start menu shortcuts.

The application under Wine: not tried, but the owner expects no trouble
(2026-12-05). Apart from the driver it is plain processing with an MFC
user interface, which Wine handles well, and the shim keeps the driver
out of the picture. Small things to watch: help files (WinHelp `.hlp`
through Wine's `winhlp32`, CHM through `hhctrl`), fonts and dialog sizes
(winetricks `corefonts`), high-DPI scaling, printing through CUPS,
absolute paths under `Z:\`. The real unknown is our own code under Wine
(launcher, import table patch, hooks): the first experiment below.

First experiment, before any code: `test_shim.exe` and
`test_adapters.exe` under Wine (no hardware), then the application
through `usb2lt48_run`, which should start and show the "no adapter" box.
That checks the launcher, the import table patch and the GUI.

**Done (2026-12-05, DataMan-48, Wine 10.0 in WSL2):** `test_shim` and
`test_adapters` pass; with `mfc42` from winetricks the application
starts through its installed launcher, the hooks go in, it runs its whole
start-up against the shim (`\\.\WINDRVR`, licence, version, card lock,
port writes, KP_OPEN), the shim finds no adapter and asks Retry /
Ignore, and after Ignore the application offers Demo Mode. The GUI looks
right (owner). What remains is the path to the adapter: the LT48 server.
Details in `usb2lpt-findings.md`, "The application under Wine".

## Over the network

Idea (owner, 2026-12-05): the LT48 server on a small Linux box (a NUC, a
Raspberry Pi) next to the programmer, every client (the Windows shim,
Wine, macOS, native programs) reaching it over the LAN. With the socket
interface of option 3 this costs little more than a remote address.

- Timing: all pin timing and Busy timeouts run in the FX2, so network
  jitter cannot cause a bad strobe or a false timeout on the LT48. The
  box needs nothing real-time.
- Speed: the application makes one synchronous call per transfer, so
  each reply costs a round trip: wired LAN about 0.2..0.5 ms on top of
  ~260 us of USB (DataMan-48's 488-transfer EEPROM read: roughly 0.25 s
  more). Bulk work with 3 packets in flight hardly changes. Wi-Fi works
  but is slower and jumpier: the shim's reply timeouts need margin.
- Failures: a lost link is handled like an unplug (timeout at the first
  unconfirmed wait, the Retry / Ignore box: to the application a pulled
  parallel cable). The idle watcher's reconnect becomes a reconnect to
  the server.
- Security: a network service that can switch programming voltages onto
  a socket.
  - Off by default; listens only when configured, only on the LAN.
  - A shared key or pairing, or no invented protocol at all: SSH port
    forwarding to an LT48 server that listens on localhost only.
  - One client at a time (the claim rule across the network).
  - The LT48 server itself refuses EEPROM and feature register writes,
    whatever a client sends.
  - TLS (discussed 2026-12-08; nothing decided, left until this idea is
    developed further, owner): the leaning is the plain protocol on
    127.0.0.1 only, as now, and TLS-only on a separate port for the
    network, so a release without network support needs nothing. Not
    null ciphers on loopback (none in standard TLS 1.3, off by default
    in the libraries, forbidden by NIST SP 800-52, and encryption costs
    nothing measurable at our data rates). Candidate libraries: OpenSSL
    from the distribution for lt48d, Mbed TLS linked into the shim (XP's
    Schannel has only TLS 1.0); TLS behind a small transport interface
    (connect/accept, send, receive, close), whole implementations
    pluggable, not primitives.
  - What the instrument world does (read 2026-12-08): HiSLIP 2.0
    (IVI-6.1, 4.1) upgrades in-band on port 4880 (AsyncStartTLS, then
    StartTLS), with a server-chosen "encryption mandatory" mode that
    closes connections that do not upgrade; the server shows an X.509
    certificate (CA-signed, or self-signed, as the owner arranges); the
    client logs in with SASL after TLS. LXI Security Extended Function
    1.1: TLS versions and cipher suites restrictable to NIST SP 800-52,
    IEEE 802.1AR device certificates with owner provisioning (CSR or
    self-signed), SASL ANONYMOUS, PLAIN and SCRAM required, unsecure
    network protocols switchable off and an "Unsecure Mode" reported.
    No pre-shared keys in either. For us that suggests per-user SCRAM
    logins over TLS and a server certificate the client pins, if this
    is ever built.
- Finding the server: an address in the registry or an env var first,
  maybe mDNS later. The server reports the adapter's own ID strings; the
  shim compares them whole as before.

### Trying it without new hardware

- **USB/IP, no code**: Linux `usbip` exports the adapter, usbip-win2
  attaches it on Windows as if local, so the stock `USB2LPT.SYS` and our
  whole Windows stack run against a remote adapter. Shows the latency and
  whether AbortPipe survives the trip. Check usbip-win2's driver signing
  and stability first. If good enough it may cover the Windows case on
  its own; the LT48 server is still needed for Wine, macOS and native programs.
- **WSL2 + usbipd-win** (the opposite direction: Windows exports a local
  USB device to WSL2 over USB/IP): the real Linux LT48 server with libusb on
  this PC, no second machine. Exercises libusb, hotplug and USB/IP too.
- **A Windows build of the LT48 server** (on `usb2lpt_dev.c` and the stock
  driver) with a Linux VM as the client over the virtual network: tests
  the socket protocol and the client side without USB passthrough. It
  also lets other machines use an adapter plugged into a Windows PC.
- A VM with USB passthrough (VirtualBox, VMware; Hyper-V has none) for
  the LT48 server on Linux: works too, one more USB layer to doubt.

### Remote access for other developers

The need (owner, 2026-12-05): a developer adding LT48 support to their
own application has no LT48 to test against. With the LT48 server they could
use the owner's, across the internet.

- Reaching it: no port opened on the router. A VPN between the two
  (WireGuard, or a service such as Tailscale), or SSH port forwarding to
  an LT48 server listening on localhost only. The owner decides when it is
  reachable.
- Speed: an internet round trip is ~20..100 ms instead of ~0.3 ms, so a
  program making one call per transfer slows down a lot (the 488-transfer
  EEPROM read: tens of seconds). Fine for checking that the code talks to
  the LT48 correctly, not for daily use. Safety is unchanged: the FX2
  still does all the pin timing.
- The hardware stays the owner's: for early testing the ZIF socket is
  empty or holds a chip that does not matter, and the hardware cautions
  are enforced in the LT48 server, not left to the client. Much can be checked
  with an empty socket (`test_shim_hw`, the stress tests). A camera on the
  LEDs helps.
- What the client talks to: transfers, close to the driver's transfer
  types (driver spec), the same requests the vendor application makes.
  Packing, sequence numbers and recovery stay in the LT48 server next to the
  LT48 (see "Layers for what comes after"). This makes the interface
  public for the first time: stable, versioned and documented. Licensing
  of a client library, if there is one: owner's decision, T.B.D.

### Protocols to build on

The transport is a solved problem; the payload (transfers) stays ours.
Free and royalty-free options, as far as known (check each licence before
relying on it):

| Protocol | From | Fit for transfers over the network |
|---|---|---|
| HiSLIP (TCP 4880) | IVI Foundation, lab instruments | Good: request/reply with binary blocks, exclusive and shared locks (one client), a separate channel for abort and device clear, TLS and client authentication from version 2.0. Clients exist (VISA, the open-source pyvisa-py): an outside developer could treat the LT48 as an instrument |
| VXI-11 | lab instruments (ONC RPC) | Works, older and clumsier, no security |
| SCPI over a raw socket (TCP 5025) | lab instruments | Text commands, no locks, no security |
| LXI | LAN instrument umbrella | Specs readable; certification needs membership; not needed |
| Modbus TCP | industrial controllers | Register model, a poor fit for transfers |
| OPC UA (IEC 62541) | industrial | Secure and rich (open62541), far too heavy here |
| MQTT | OASIS | Broker-based publish/subscribe; request/reply and latency fit less |
| EPICS, Tango | physics labs | Whole control systems: overkill |
| Xilinx Virtual Cable | remote JTAG | The same pattern (a few commands, the hardware does the timing, a small daemon by the board); a tiny published protocol, a model for one of our own |
| GDB remote protocol, OpenOCD remote bitbang, RFC 2217 | debuggers, serial ports | More precedents for "local device, remote user" |
| ZeroMQ | general | Messaging library (MPL), not an RPC or a protocol on its own |

RPC (owner, 2026-12-05: a natural fit, since a transfer is already a
call that waits for its result):

| RPC system | Licence | Notes |
|---|---|---|
| ONC RPC / XDR (RFC 5531, RFC 4506) | open IETF standards | Basis of NFS and VXI-11. Small, binary, `rpcgen` makes C stubs from an IDL. Fine on XP with a small client |
| gRPC (Protocol Buffers) | Apache 2.0 | Typed IDL, generated clients in every language, TLS, concurrent calls, streaming. Heavy C++ library; very likely no XP |
| Apache Thrift | Apache 2.0 | IDL and generated code, simpler transports; older releases may build for XP, large C++ dependencies |
| Cap'n Proto RPC | MIT | Fast, zero-copy; its call pipelining does not help a synchronous application; C++14, XP doubtful |
| JSON-RPC 2.0 | public spec | A page of spec, trivial in C or Python, request ids allow concurrent calls; text, so buffers as base64 or hex. Friendliest for outside developers |
| MessagePack-RPC | open | JSON-RPC's model, binary; small C implementations exist |
| DCE / MS-RPC | built into Windows, Samba on Linux | Works, heavy and awkward off Windows |
| CORBA, XML-RPC | open | Too heavy or too dated |

What decides it:
- The client runs on XP inside the application (the shim; every import
  through `check_xp.py`): plain C with XP imports only. ONC RPC, JSON-RPC,
  MessagePack-RPC or protobuf-c messages over our own framing qualify;
  full gRPC does not on the shim side (other clients could still use it).
- Abort: HiSLIP has a separate channel for device clear. An RPC must
  allow a second call (abort, status) while the first waits, or use a
  second connection.
- Session and lock: RPC systems do not define "one client holds the
  adapter"; we would (the session is the connection, closing it releases
  the adapter, as in HiSLIP).
- Security: built into gRPC; TLS around the socket, SSH or a VPN for the
  rest.
- For outside developers an IDL file (protobuf, Thrift, XDR) or a short
  JSON-RPC method list is the documentation, simpler than HiSLIP's state
  machine.

Directions, nothing chosen:

1. **HiSLIP**, a transfer per message: standard locking, abort and TLS,
   off-the-shelf clients. Costs some IEEE 488.2 machinery we would not
   use.
2. **RPC with an IDL** (protobuf or XDR) over a simple framed TCP
   connection with TLS, a hand-written C client in the shim for XP;
   outside developers generate their own clients from the same IDL.
   **JSON-RPC** if readability and easy debugging matter more than bytes.
3. **A small protocol of our own** (XVC-sized) over SSH or a VPN: least
   to build.

With transfers rather than packets on the wire, HiSLIP's synchronous mode
is enough; nothing has to be matched by sequence number across the
network.

### MessagePack-RPC and Apache Thrift compared

For the transfer-level link between the shim and the LT48 server (looked up
2026-12-05; nothing chosen).

MessagePack-RPC (spec: github.com/msgpack-rpc/msgpack-rpc, spec.md):
- Three messages, each a MessagePack array: request `[0, msgid, method,
  params]`, response `[1, msgid, error, result]`, notification `[2,
  method, params]` (no reply).
- Several calls in flight on one connection, matched by msgid: `abort`
  or `status` can go while a `transfer` waits.
- Either side may send notifications: the LT48 server could push "adapter
  unplugged", "LT48 unpowered", "Driver Board fault".
- Binary is a native type (`bin`): transfer buffers as raw bytes.
- Self-describing: logs and capture dumps readable without a schema.
- C for the shim: MPack (MIT, two source files, no OS calls; XP to be
  checked). Mature MessagePack libraries for Python, C++, Rust and others.
- In real use: Neovim's plugin API.
- Weak points: no IDL or code generation (method layouts in our own
  document, every client written by hand); the spec project is dormant,
  which matters little for three messages.

Apache Thrift (latest stable 0.25.0, 2026-09-30):
- IDL with code generation for many languages: structs, typed
  exceptions, `oneway` calls, numbered fields for versioning. Binary or
  compact protocol over a framed transport; a call and its reply share a
  sequence id.
- For the XP shim: the C++ library targets Windows 7 or later (XP and
  Vista support ended with 0.12.0), needs C++11, OpenSSL, pthreads, librt;
  the only C library is the GLib one, far too heavy inside the
  application. That leaves Thrift <= 0.12 or a hand-written encoder,
  which gives up the generated code.
- The usual clients make one call at a time per connection; no built-in
  cancel of a call in progress; server-to-client events need a second
  service or polling.
- Actively maintained, with security fixes (several C++ CVEs fixed in
  0.25.0): one more dependency to keep current.
- Strong points: the IDL is the documentation, outside developers
  generate their own clients, typed errors, clean evolution.

| | MessagePack-RPC | Apache Thrift |
|---|---|---|
| XP client in the shim | MPack, a few hundred lines | Hand-written encoder, or Thrift <= 0.12 |
| Several calls in flight, one connection | Yes, by msgid | Not in the usual clients |
| Abort while a transfer waits | Second call, same connection | Second connection or custom |
| LT48 server pushes events | Notifications | Not built in |
| Schema and code generation | None (our own document) | IDL, generated code |
| Versioning | By convention (a version in `hello`) | Field numbers |
| Debugging | Self-describing | Needs the IDL |
| Dependencies | None worth mentioning | C++11, OpenSSL; GLib for C |

MessagePack-RPC (decided, below), with what the missing IDL would
have given made up by:
- a method table in our own spec: `hello` (versions, capabilities),
  `claim`, `transfer`, `abort`, `status`, `release`, and the
  notifications, each with exact parameter and result layouts;
- a conformance test and a simulated LT48 behind the LT48 server (the
  extension's LOOPBACK mode, the emulator's LT48 model): something an
  outside developer, or their AI agent, can run against;
- optionally the same table as a small machine-readable file, to check or
  partly generate clients later.

In the instrument of the thought bubble below, the outside interface
would be HiSLIP or its own commands; MessagePack-RPC stays the inside
link between the shim and the LT48 server.

**Decided (owner, 2026-12-05): standard MessagePack-RPC**, string method
names included: the spec's own convention (method is "a string"), so any
MessagePack-RPC library works unchanged. (Integer method numbers were
considered first and dropped: they save a few bytes against a ~260 us USB
round trip.) Draft: `docs/specs/LT48 Server RPC Protocol Specification
(draft).md`.

**Wanted (owner, 2026-12-05): proof-of-concept tests of this RPC**
between the application (the shim) and the LT48 server, both as a Linux
daemon and as a Windows service. Started 2026-12-06: a first Linux
LT48 server (`server/README.md`) runs the LT48 stress test through the RPC
(10 min, 38.4 million strobes, no failures) and passes 30 protocol checks
(`usb2lpt-findings.md`, "The LT48 stress test through the LT48 server").
Still to do: the shim's remote back end (Winsock, XP), so the application
under Wine reaches the adapter; the Windows service.

## Layers for what comes after

The reliability layer belongs next to the LT48 (owner, 2026-12-05).
Sequence numbers, the opcode "a" bit, packing and packets in flight protect the USB
hop between the PC side and the FX2. A network transport brings its own
reliability (TCP, TLS), so network messages carry transfers, close to the
driver's transfer types, and none of that.

1. **LT48 server** (`lt48d`, the agent next to the adapter): takes transfers,
   runs the core and session (`u48_core.c`, `u48_session.c`, extension
   loading and the stock firmware check) and owns the USB transport (raw
   packets, XRAM, EEPROM read, cancel, hotplug, claim). One client at a
   time; the hardware cautions enforced here. libusb, so Linux and macOS;
   a Windows build on the stock driver is possible.
2. **Network protocol**: transfers in, results out. No sequence numbers,
   packing or recovery of our own: the transport is reliable and in order.
   Versioned; encoded portably (not raw structures; encoding T.B.D.). A
   lost link: the client sees a pulled cable, as with a USB fault, and the
   LT48 server brings the LT48 to a safe state (T.B.D.: let the operation in
   progress finish or abort it, leave the mode after a while).
3. **Front ends**: the shim's driver interface for the vendor application
   (local USB in-process as today, or remote through the LT48 server), Wine
   (the shim against a local LT48 server), outside developers' programs, our
   own native programs.
4. **Firmware handlers**: the extension's opcode table. Target-specific
   timing belongs here, the only place with microsecond control.

The core and session stay one portable C library: linked into the shim
for local USB, into the LT48 server for remote use. One copy, placed where the
USB is.

Settle 2's messages before any Wine-specific code.

### Native Linux programs

The tools come almost free on the LT48 server's USB code. A native programming
application is a different size of job: device algorithms, a device list
and a UI, all written by us from the specs. That is where the work is.

### More programmers

- Other LabTool models with a related parallel protocol: a new or changed
  byte loop in the extension and a new core, same LT48 server and session. The
  current product line stays out of scope.
- Handshaking programmers (byte out, Busy back, like the LT48) fit the
  model directly: a handler in the extension and a front end.
- Bit-banging programmers (the PC software toggles pins and does the
  timing with raw port I/O) expect a real port with PC timing; over USB
  that is slow. Either their port I/O is hooked and batched into FX2
  sequences (per application), or a native program moves the timing loop
  into an FX2 handler. Each is a small project of its own.

## Choosing the adapter: the application's port mapped to a device

Idea (owner, 2026-12-05), nothing decided. Would replace the per-program
memory in HKCU and the "next free adapter" rule (2026-12-04, shim spec
section 2): a change to specified behaviour, owner's decision when.

The application lets the user choose LPT1, LPT2 or LPT3, as on a PC where
each is a fixed port and a second program finds a busy port busy. Keep
that model: a persistent mapping from the application's port to a
physical adapter, no memory of which program used what.

- Key: the base address the shim receives (KP_OPEN's
  `LTPortSpec_t.PortIoBaseAddress`, later TT 0E/2A; `u48_driver_if.c`
  already keeps it for nReset). Mapped by value, not by the name "LPT1":
  which address the application uses for each port is its own business.
- Value: the adapter's instance ID (opaque, compared as a whole string).
- One adapter: no configuration, every base address maps to it (today's
  behaviour).
- Several: a small tool or a page in setup assigns them (like COM port
  numbers in Device Manager). An unmapped base address gives a clear
  message, not a guess.
- A port change in the application mid-session (TT 0E/2A with a new base
  address): the shim moves to the mapped adapter.
- Same port from two programs: the second gets "in use"; different
  ports, different adapters, both work.
- Stored in a small file in the user's folder (`%LOCALAPPDATA%\USB2LT48\`,
  `~/.config/usb2lt48/`) or the LT48 server's configuration, not the registry:
  the same on Windows and Linux. Precedent (owner): the application
  itself records the selected device type in a small file of its own.
  Plain text, readable and fixable by hand.

With a gatekeeper LT48 server, who holds which adapter is its in-memory table
(adapter -> client connection), released the moment a connection closes
(exit, crash or kill), and it can name the holder in an "in use" message.
While the in-process path and the tools open adapters directly, the
LT48 server also takes the existing named semaphore per adapter, so all of
them still exclude each other.

## Thought bubble: a programming instrument

Owner, 2026-12-05. A possible direction, nothing decided.

The application falls into partitions: (1) the user interface, (2)
managing the images to program, (3) the component (device) library, (4)
the high-level part of the programmer. The low-level part, (5), runs
inside the LT48. Seen as an instrument, 3 + 4 + 5 belong together: the
LT48 server could present them as a self-contained programming instrument with
an IVI-style interface, leaving 1 and 2 to user-facing programs.

- Not by taking the vendor's code out of the application: 3 and 4 would
  be our own, written clean-room from behaviour-level specifications.
  The vendor's work on its device support is respected, not reused.
- The instrument can start with an empty library; a community builds it
  up over time, with strict rules on where information comes from.
- The vendor application keeps working beside it through the transfer
  level (the shim), so nobody loses anything while the library grows.
- There is no IVI instrument class for device programmers (nor a SCPI
  subsystem): it would be a class-less instrument with its own commands,
  ideally in SCPI style. HiSLIP fits as its transport, since the payload
  is ours anyway.

### First step either way: a lightweight RPC at the transfer level

Between the shim and the LT48 server, for the vendor application locally,
under Wine and over the network. Not throwaway: in an instrument, 3 and 4
inside the LT48 server drive the LT48 through the same transfer layer, as one
more (in-process) client. To design:

- what a transfer request and its result contain, encoded portably
- abort and status calls while a transfer waits
- session and claim rules (the session is the connection)
- a C client for XP inside the shim

### Provenance of a community library (to decide)

- Every device entry names its sources: a datasheet or programming
  specification (document and revision), or our own measurement (what,
  when, by whom).
- A sign-off per contribution (in the style of the Developer Certificate
  of Origin): the contributor has the right to contribute it.
- Open, owner's decision: may captures of the vendor application be used
  as a source, or only as a check? Observing one's own copy's behaviour
  is legal in principle; "datasheets first, captures only to check"
  keeps the library clearly independent.
- Few well-documented devices beat many doubtful ones.
- Before publishing such a library: a short talk with an IP lawyer,
  mainly about device data as a database and the application's licence
  terms.

### The device engine: one FPGA image, algorithms as soft opcodes

Owner, 2026-12-05. An idea, nothing decided or tried.

No FPGA image per part. One image that behaves as the parallel spec's
**P2** assumes (section 8: pin number and state, out low, out high, input
expecting low, input expecting high), and the device algorithms in 8051
code as soft opcodes on the LT48, called at a higher level ("read 256
bytes from address N") instead of sending pin operations over the link.

What the parallel spec already says:
- The default logic-map is nearly a P2 engine (section 6): each pin
  number selects only its own pin, the reply carries the pin's level. It
  has an input (states 2 and 3, biased down or up by LABTOOL_OP_11) and a
  high at the Vp level (state 1), but no compare (all measured
  2026-12-05).
- The XC3030A sits on the MCU's bus (section 10.2): D7..D0, A5..A0, /RD
  and /WR decoded by the CPLD at F000h. A soft opcode reaches it with
  MOVX at F000h..F03Fh (about 1 us per MOVX at 24 MHz), no strobes.
- Soft opcodes 70h..77h run code at XRAM 4000h..47FFh (256 bytes each),
  calling convention in section 9; we have written some (the timing test
  handlers on 71h/72h, emulated in `firmware/test/test_lt48_timing.py`).
  LABTOOL_OP_38 loads a logic-map (0ADAh bytes).
- RAM (owner, 2026-12-05): 32 KB of XRAM from 4000h to BFFFh, code and
  data alike. The soft opcode entry points are only its first 2 KB:
  routines and buffers can be much larger. The built-in firmware does not
  use XRAM itself (owner): it only puts RET into the soft opcode entries
  at reset. 4800h onwards is used by LABTOOL_OP_3D (code buffer), OP_14
  (voltage ramp waveform) and OP_4A (FPGA burst write buffer), parallel
  spec memory map: keep clear of 4800h while using those.

Why soft opcodes:
- The link carries commands and data, not pin operations.
- Pulses and waits (an EPROM's 100 us pulse, a flash's ready wait) are
  timed on the LT48: a USB hiccup or a slow PC cannot stretch them.
- 8051 code: ASEM-51, the emulator and its LT48 model, known ground.

Rough speed even pin by pin over the link (P2 bytes, ~6.5 us per strobe
on the pins, ~8.7 us through the DLL): reading a 27C512 about 4..6 s,
programming one about 15..18 s. Soft opcodes would be faster.

To find out:
- First experiment, no new image: a soft opcode writes a P2 byte to
  F000h and reads it back, socket empty. The default map can only pull a
  pin low or release it, so no contention is possible. Shows whether the
  MCU-bus path behaves like the port path, its addresses and its speed.
  **Done 2026-12-05** (findings, "The FPGA over the LT48's own bus"):
  - 32 bytes gave the same replies on both paths.
  - On the scope a write to F000h changes the pin at that write. The MCU
    wrote a byte every 1.5 us (3 machine cycles).
  - States 2 and 3 are the same input, weakly biased: down with the
    pull-ups off (after a 01 about 1.1 us to fall to 2.5 V, where state 0
    takes 8 ns), up to the Vp level with them on.
    With socket pins bridged they read a driven pin. There is no compare,
    and only reply bit 0 carries information.
  - All of F000h..F03Fh act the same: the default image ignores A5..A0.
- What "high" should mean: the Vp rail is adjustable (logic-high for 5 V
  and lower-voltage parts), so "release to Vp" may be the right high, not
  the FPGA driving its own 5 V. The owner's knowledge of the board decides.
- Long operations keep Busy high: chunk them, or set BusyDurationTimeout
  for them (20 ms default; a 256-byte EPROM block is ~64 ms).
- Soft opcodes and the logic-map are lost at every LT48 reset: the shim
  or LT48 server loads them again after LT48_RESET, as it loads the FX2
  extension.

What the default image is enough for (owner, 2026-12-05). A thought,
nothing decided:
- It is a complete pin engine: drive low (state 0), drive high (state 1,
  at the Vp level), read (state 2 or 3, bit 0). Only the compare is
  missing, and it can be done in code:
  - on the LT48, in the soft opcode that made the read; no link traffic;
  - or in the FX2 for pin operations sent over the port. The extension's
    ArrayTest with CheckBits already does this, as the old driver did.
- Rough speed on the MCU path: reading a 27C512 byte is about 10 bus
  accesses. That is about 2 address-pin changes when counting up, plus 8
  data-pin reads, at 1.5..3.5 us each: about 20..30 us per byte, or
  1.5..2 s for the chip. Tuned 8051 code may do better. For programming,
  the device's own pulse times dominate.
- Things the routines must respect:
  - **Bus direction.** A state 1 pin against a device driving low ends up
    in between (two LT48 pins: about 2.5 V). Data pins go to state 2
    before the device's output enable goes active, and back to output
    only after it is released.
  - **High levels.** State 1's high is the Vp level: about 1.06 V at
    Vp 0, 0.32 V per step, up to about 5.25 V. That covers 5 V, 3.3 V
    and 1.8 V parts as outputs. The current it can source is not
    measured, nor whether a 1.8 V output reads as high (threshold).
  - **Floating inputs** read 0 with the pull-ups off and 1 with them on
    (Vp above the threshold). Reading a pin both ways tells a floating
    pin from a driven one, so "no device" and "device outputs 00" can be
    told apart.
  - **The read threshold** is below about 2.4 V, which suits 5 V TTL and
    3.3 V outputs. The exact value is not known.
  - **One pin per access** is the real cost. It is fine for EPROMs,
    EEPROMs and slow flash. A custom image that reads 8 pins in one
    access would only be needed for large parallel flash, if ever.

The device library then is per-family 8051 routines plus data (pin
roles, voltages, timing), testable in the emulator against device models
and on the hardware with the socket empty first.
