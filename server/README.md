# LT48 server (first cut)

`lt48d`, the LT48 server ("the server" here), is the daemon next to the
USB2LPT adapter that the LT48 Server RPC Protocol talks to
(`docs/specs/LT48 Server RPC Protocol Specification (draft).md`, draft
0.4, TENTATIVE). It claims the adapter, checks the stock firmware, loads
the extension, and runs its client's transfers through the shim's own
core and session (`shim/u48_core.c`, `shim/u48_session.c`) over libusb
(`tools/linux/u48_usb_linux.c`). Background:
`docs/notes/broader-platform-support.md`.

Linux only for now; a Windows build would be the LT48 service. The name is
the owner's (2026-12-08; first `u48usbd`, "the helper", then `u48burnerd`,
"the burner", a word now kept for the programmer itself). The port is
14848, as in the draft.

## Files

| File | What |
|---|---|
| `lt48d.c` | the server |
| `lt48d.socket` | systemd user socket: starts the server when the application first connects (socket activation; `docs/linux.md`, "Running it") |
| `lt48d.service` | systemd user service: the server, started by `lt48d.socket`, or at login when enabled alone |
| `lt48d.init` | SysV init script, for systems without systemd: runs the server as a chosen user, system-wide (`docs/linux.md`, "Without systemd") |
| `u48_client.c/.h` | a client: hello, any request, and `u48c_transfer`, which takes and leaves a `U48Transfer` exactly as `u48_session_transfer` does. POSIX sockets on Linux, Winsock on Windows: the shim DLL's remote back end (`shim/README.md`, "Two back ends") |
| `test/test_msgpack.c` | the MessagePack codec (`tools/common/u48_msgpack.c`, our own: nothing third-party in the repository, and the shim's XP client will need it too) |
| `test/test_server_protocol.c` | the server's answers to wrong and unusual requests; loopback only, the Driver Board stays off |

The LT48 stress test runs through the server with `test_shim_stress
--server PORT` (`shim/test/test_shim_stress.c`, Linux build). The shim DLL
is a client too: under Wine it reaches the server at 127.0.0.1:14848 by
itself, and on Windows with `USB2LT48_SERVER`.

Run the server without `-v` for timing: `-v` logs two lines per request,
which costs milliseconds per call when the log is on a slow file system
(`/mnt/c` under WSL).

Each connection is served by a process of its own. `ps`, `top` and
`systemctl --user status lt48d` show what each one does, for example:

```
lt48d       lt48d: listening on 127.0.0.1:14848
lt48d-conn  lt48d: usb-1-1 for usb2lt48.dll 1.0.N in LT48WDR.exe (127.0.0.1:53998)
```

A connection shows "no adapter" until its client claims one. The title
uses the space of the original arguments and environment, so a server
started with an almost empty environment may show it cut short.

## Build and run (Ubuntu, from the repository root)

```
F="-Wall -Wextra -O2 -I shim -I tools/linux -I tools/common -I server"
C="shim/u48_session.c shim/u48_core.c tools/linux/u48_usb_linux.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c tools/common/u48_msgpack.c"
L="$(pkg-config --cflags --libs libusb-1.0)"
gcc $F -o /tmp/usb2lt48/lt48d server/lt48d.c $C $L
gcc $F -o /tmp/usb2lt48/test_shim_stress shim/test/test_shim_stress.c server/u48_client.c $C $L
gcc $F -o /tmp/usb2lt48/test_msgpack server/test/test_msgpack.c tools/common/u48_msgpack.c
gcc $F -o /tmp/usb2lt48/test_server_protocol server/test/test_server_protocol.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_msgpack.c $L

/tmp/usb2lt48/lt48d [--port N] [--extension HEX] [-v]  (Ctrl+C stops; more options: "Service managers")
/tmp/usb2lt48/test_shim_stress --server 14848 --seconds 60   (ZIF socket empty)
/tmp/usb2lt48/test_server_protocol 14848                     (adapter free)
```

`/tmp` in WSL's Ubuntu is a tmpfs, emptied when WSL stops the distribution
a few seconds after the last command: build and run in one session, and
keep logs under `/mnt/c/...`.

## Service managers

`lt48d` is written to fit any service manager; the project ships units for
systemd (`lt48d.socket`, `lt48d.service`) and one SysV script
(`lt48d.init`), and a script for another system can be written from this
section. What it does by default, and the options that change it:

| | Default | Options |
|---|---|---|
| Process | stays in the foreground | `--daemon`: once listening, into the background (new session, working folder `/`, standard files on `/dev/null`); errors before that, such as the port in use, still go to the terminal with exit code 1 |
| Log | stderr, a line per event with time and PID | `--syslog`: syslog, ident `lt48d`, facility daemon; implied by `--daemon` and `--inetd` |
| PID file | none | `--pidfile FILE`: the listening process's PID; with `--daemon` written before `lt48d` returns; removed when it stops cleanly |
| User | whoever started it | `--user NAME`: started as root, becomes that user with its groups (`plugdev` for the adapter) before anything else |
| Listening socket | its own on 127.0.0.1, `--port` (14848) | from systemd (fd 3, `LISTEN_FDS`; automatic), or `--inetd`: from stdin, as inetd and xinetd pass it to a `wait` service |
| Lifetime | until stopped | `--idle-exit SECONDS`: exits cleanly once no connection has been served that long; only useful when systemd or inetd holds the socket and starts it again for the next connection (a connection arriving meanwhile waits in the socket's queue) |
| Readiness | none | `--ready-fd N`: a newline written to fd N once listening, then closed |
| EEPROM images | `$XDG_RUNTIME_DIR/lt48d` (memory only without it: each connection reads the EEPROM again) | `--image-dir DIR` |

- **Stopping:** SIGTERM, SIGINT or SIGHUP: each connection process leaves
  the mode and releases its adapter, then the server ends with exit code
  0 (also after `--idle-exit`). Give it a few seconds. A non-zero exit
  code means it could not start (1) or was given wrong options (2).
- **Processes:** one listener and a process per connection (`ps` shows
  what each does); a manager should treat the listener as the service
  and stop it, not each process.
- **Access:** the user it runs as needs the adapter (step 3 of
  `docs/linux.md`: a udev rule for group `plugdev`; on systems without
  that group, or with mdev instead of udev, the same in their terms) and
  the extension's hex file (`--extension`). Relative paths are taken from
  the folder it was started in.

How some managers map onto this (only systemd and the SysV script are
tried; the rest is what each documents):

| Manager | Runs `lt48d` with |
|---|---|
| systemd, socket activation | `lt48d.socket` + `lt48d.service`; the shipped unit keeps it running; add `--idle-exit 600` to `ExecStart` to let it end when unused |
| SysV init | `--daemon --pidfile ... --user ... --image-dir ...` (`lt48d.init`) |
| OpenRC (Alpine, Gentoo) | foreground with `--syslog`, and `command_background`, `command_user`, `pidfile` in its script; or `supervisor=supervise-daemon` |
| runit, s6, dinit | foreground, stderr to the manager's logger; s6 `notification-fd` or dinit `ready-notification = pipefd:N` with `--ready-fd N` |
| inetd, xinetd | a `stream tcp wait` service on 127.0.0.1:14848 with `--inetd --idle-exit SECONDS`: started at the first connection |

## The application under Wine (experimental)

The user's guide, with every step and what is untried:
`docs/linux.md`. How DataMan-48 was run with the real LT48 (Wine 10.0, Ubuntu 26.04 under
WSL2; findings, "The application under Wine"), and LabTool-48 on native
Linux (findings, "LabTool-48 on native Linux"). Not tried yet for
programming a device (done once on Windows, local USB).

1. **Access to the adapter without root**: a udev rule, then attach or
   plug the adapter again. The user must be in the `plugdev` group.

   ```
   # /etc/udev/rules.d/60-usb2lpt.rules
   SUBSYSTEM=="usb", ATTR{idVendor}=="16c0", ATTR{idProduct}=="06b3", GROUP="plugdev", MODE="0660"
   ```
   `sudo udevadm control --reload` reads it.
2. **MFC for the application**: Wine does not ship it, and without it
   the application exits at once (with `WINEDEBUG=err+module`: `MFC42.DLL`
   not found, status C0000135h). `winetricks -q mfc42` puts it into the
   Wine prefix.
3. **The server**: build and start `lt48d` (above), and leave it
   running. It loads the extension into the adapter.
4. **The application through its launcher**: the copy installed by
   `usb2lt48_setup` (on Windows, under `%LOCALAPPDATA%\Programs\USB2LT48\`)
   was started with `wine` through the launcher named after the
   application; `usb2lt48_run.exe` from the tools does the same for an
   unpacked folder. Under Wine the shim uses the server at
   127.0.0.1:14848 by itself (`USB2LT48_SERVER` or the launcher's
   `--server` choose another). `usb2lt48_setup` itself also runs under
   Wine (`docs/linux.md`, step 6).

Under WSL only: the adapter is attached with `usbipd attach --wsl --busid
BUSID` (Windows loses it until `usbipd detach`), and the attachment goes
when WSL stops its VM after an idle minute; attach again (`--auto-attach`
keeps it).

## What this first cut does not do yet

- One thread per connection, so a connection's requests run strictly in
  order, `abort` always answers NOT_FOUND, and a running transfer cannot
  be ended early.
- `list_adapters`: `extension_version` only for the claimed adapter;
  every other adapter shows state 0 (one held by another program shows
  up when `claim` answers IN_USE); no holder map.
- The only lock on an adapter is the kernel's claim of its USB
  interface, held by the connection's process (the processes are
  independent of the listener; owner, 2026-12-08). While a claimed adapter
  is unplugged its claim is gone, so another client's `claim` made as it
  comes back can take it before the process that had it reopens it.
  Unlikely with one application (a second copy would have to claim in
  that window). If it matters later: a lock per adapter place held
  through the reconnect (`flock` in `$XDG_RUNTIME_DIR/lt48d/`), or
  bookkeeping in the listener; the protocol needs no change for either.
- No slicing of test-vector transfers larger than a message (draft
  5.8.1); the client refuses them.
- No policies (draft 7.2): every client is unrestricted. It listens on
  127.0.0.1 only.
- `strobes` is not in the transfer result.
- The only notifications are `adapter_gone` and `adapter_back`.

## An unplugged adapter

The claimed adapter is remembered by its place (instance ID). A request
that needs it while it is missing answers NO_ADAPTER, with nothing done;
a transfer during which it went waits up to 3 s for it (`--resume-wait
MS`) and carries on if it comes back with its FX2 still running, the
extension still loaded (shim spec 5.8, "Dropouts"); otherwise it returns
its timeout result with `adapter_lost` true (draft 5.8.2). While waiting for the client the server
looks at it 10 times a second: when it goes, `adapter_gone`; when it is
back at the same place (not under the lost device's USB address, which
is forgotten once nothing is listed there, or after 2 s) and has stayed there for
0.5 s without a gap, the server opens it again, compares the stock firmware
with the boot EEPROM (with the image it kept, below), loads the extension if it is not there (a real
unplug loses it), and sends `adapter_back`. A request finding it back
first does the same. The next transfer enters the mode again by itself.
The shim's remote back end asks Retry / Ignore on NO_ADAPTER and after
`adapter_lost` (`shim/README.md`, "Two back ends").

The boot EEPROM is read once per adapter place: later claims and
reconnections compare the RAM with the image kept (log: "EEPROM not
read"). The images are kept in files under `$XDG_RUNTIME_DIR/lt48d/`
(one per place, `eeprom-<place>`), so every connection's process uses
them (log: "EEPROM image of ... taken from ..."); the folder is emptied
at logout or reboot. Without `XDG_RUNTIME_DIR` each process keeps its
own in memory. If the RAM differs from it (another adapter
plugged in at that place, say), the EEPROM is read again before the
firmware is called damaged. The reason: the stock firmware reads the
EEPROM over I2C in loops without a time limit, so a read that meets a
stuck I2C bus hangs the FX2 until it is unplugged (findings).

Under WSL an unplugged adapter is detached from Linux; to have it
attached again when it is plugged in, keep
`usbipd attach --wsl --busid 1-3 --auto-attach` running.

## Transfer fields: only what the transfer wrote

A request carries only the fields the transfer reads (ResumeData only for
the resume types 3F/41 and their first-generation numbers); results that
are only outputs (ReturnData, CheckBitsActual) are never sent to the
server. The shim's core marks every result field it writes
(`U48Transfer.written`, `U48_WROTE_*` in `shim/u48_core.h`), and the
server returns exactly those (draft 0.4, owner 2026-12-06: nothing is
echoed just to have something to say). ReturnData goes as its one byte,
and the client puts it into the low byte of ReturnData_ResumeData, as the
core does in-process; the client leaves every unwritten field as it was.
`test_shim` checks the marks: applying only the written fields to the
transfer's start values must give the reference model's result
(a missing mark shows up as a "written:" failure).
