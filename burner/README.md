# USB2LT48 burner (first cut)

`u48burnerd` is the program next to the USB2LPT adapter that the burner RPC
protocol talks to (`docs/specs/USB2LT48 Burner RPC Protocol Specification
(draft).md`, draft 0.4, TENTATIVE). It claims the adapter, checks the stock
firmware, loads the extension, and runs its client's transfers through the
shim's own core and session (`shim/u48_core.c`, `shim/u48_session.c`) over
libusb (`tools/linux/u48_usb_linux.c`). Background:
`docs/notes/broader-platform-support.md`.

Linux only for now. The name is the owner's (2026-12-06; first called
`u48usbd`, "the helper"); the port is T.B.D. in the draft, 48480 a working
value.

## Files

| File | What |
|---|---|
| `u48burnerd.c` | the burner |
| `u48_client.c/.h` | a client: hello, any request, and `u48c_transfer`, which takes and leaves a `U48Transfer` exactly as `u48_session_transfer` does. POSIX sockets on Linux, Winsock on Windows: the shim DLL's remote back end (`shim/README.md`, "Two back ends") |
| `test/test_msgpack.c` | the MessagePack codec (`tools/common/u48_msgpack.c`, our own: nothing third-party in the repository, and the shim's XP client will need it too) |
| `test/test_burner_protocol.c` | the burner's answers to wrong and unusual requests; loopback only, the Driver Board stays off |

The LT48 stress test runs through the burner with `test_shim_stress
--burner PORT` (`shim/test/test_shim_stress.c`, Linux build). The shim DLL
is a client too: under Wine it reaches the burner at 127.0.0.1:48480 by
itself, and on Windows with `USB2LT48_BURNER`.

Run the burner without `-v` for timing: `-v` logs two lines per request,
which costs milliseconds per call when the log is on a slow file system
(`/mnt/c` under WSL).

## Build and run (Ubuntu, from the repository root)

```
F="-Wall -Wextra -O2 -I shim -I tools/linux -I tools/common -I burner"
C="shim/u48_session.c shim/u48_core.c tools/linux/u48_usb_linux.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c tools/common/u48_msgpack.c"
L="$(pkg-config --cflags --libs libusb-1.0)"
gcc $F -o /tmp/usb2lt48/u48burnerd burner/u48burnerd.c $C $L
gcc $F -o /tmp/usb2lt48/test_shim_stress shim/test/test_shim_stress.c burner/u48_client.c $C $L
gcc $F -o /tmp/usb2lt48/test_msgpack burner/test/test_msgpack.c tools/common/u48_msgpack.c
gcc $F -o /tmp/usb2lt48/test_burner_protocol burner/test/test_burner_protocol.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_msgpack.c $L

/tmp/usb2lt48/u48burnerd [--port N] [--extension HEX] [-v]  (Ctrl+C stops)
/tmp/usb2lt48/test_shim_stress --burner 48480 --seconds 60   (ZIF socket empty)
/tmp/usb2lt48/test_burner_protocol 48480                     (adapter free)
```

`/tmp` in WSL's Ubuntu is a tmpfs, emptied when WSL stops the distribution
a few seconds after the last command: build and run in one session, and
keep logs under `/mnt/c/...`.

## What this first cut does not do yet

- One client at a time: others wait in the listen queue. One thread, so
  requests run strictly in order, `abort` always answers NOT_FOUND, and a
  running transfer cannot be ended early.
- No notifications and no hotplug: an adapter unplugged while claimed
  makes transfers time out until the client releases and claims again.
- `list_adapters`: `extension_version` only for the claimed adapter;
  every other adapter shows state 0 (one held by another program shows
  up when `claim` answers IN_USE); no holder map.
- No slicing of test-vector transfers larger than a message (draft
  5.8.1); the client refuses them.
- No policies (draft 7.2): every client is unrestricted. It listens on
  127.0.0.1 only.
- `adapter_lost` and `strobes` are not in the transfer result.

## Transfer fields: only what the transfer wrote

A request carries only the fields the transfer reads (ResumeData only for
the resume types 3F/41 and their first-generation numbers); results that
are only outputs (ReturnData, CheckBitsActual) are never sent to the
burner. The shim's core marks every result field it writes
(`U48Transfer.written`, `U48_WROTE_*` in `shim/u48_core.h`), and the
burner returns exactly those (draft 0.4, owner 2026-12-06: nothing is
echoed just to have something to say). ReturnData goes as its one byte,
and the client puts it into the low byte of ReturnData_ResumeData, as the
core does in-process; the client leaves every unwritten field as it was.
`test_shim` checks the marks: applying only the written fields to the
transfer's start values must give the reference model's result
(a missing mark shows up as a "written:" failure).
