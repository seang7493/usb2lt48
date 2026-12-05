# USB2LT48 helper (first cut)

`u48usbd` is the program next to the USB2LPT adapter that the helper
protocol talks to (`docs/specs/USB2LT48 Helper Protocol Specification
(draft).md`, draft 0.3, TENTATIVE). It claims the adapter, checks the stock
firmware, loads the extension, and runs its client's transfers through the
shim's own core and session (`shim/u48_core.c`, `shim/u48_session.c`) over
libusb (`tools/linux/u48_usb_linux.c`). Background:
`docs/notes/broader-platform-support.md`.

Linux only for now. Name and port are T.B.D. in the draft: `u48usbd` and
48480 are working values.

## Files

| File | What |
|---|---|
| `u48usbd.c` | the helper |
| `u48_client.c/.h` | a client: hello, any request, and `u48c_transfer`, which takes and leaves a `U48Transfer` exactly as `u48_session_transfer` does |
| `test/test_msgpack.c` | the MessagePack codec (`tools/common/u48_msgpack.c`, our own: nothing third-party in the repository, and the shim's XP client will need it too) |
| `test/test_helper_protocol.c` | the helper's answers to wrong and unusual requests; loopback only, the Driver Board stays off |

The LT48 stress test runs through the helper with `test_shim_stress
--helper PORT` (`shim/test/test_shim_stress.c`, Linux build).

## Build and run (Ubuntu, from the repository root)

```
F="-Wall -Wextra -O2 -I shim -I tools/linux -I tools/common -I helper"
C="shim/u48_session.c shim/u48_core.c tools/linux/u48_usb_linux.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_ext.c tools/common/u48_msgpack.c"
L="$(pkg-config --cflags --libs libusb-1.0)"
gcc $F -o /tmp/usb2lt48/u48usbd helper/u48usbd.c $C $L
gcc $F -o /tmp/usb2lt48/test_shim_stress shim/test/test_shim_stress.c helper/u48_client.c $C $L
gcc $F -o /tmp/usb2lt48/test_msgpack helper/test/test_msgpack.c tools/common/u48_msgpack.c
gcc $F -o /tmp/usb2lt48/test_helper_protocol helper/test/test_helper_protocol.c tools/linux/usb2lpt_dev_linux.c tools/common/u48_msgpack.c $L

/tmp/usb2lt48/u48usbd [--port N] [--extension HEX] [-v]     (Ctrl+C stops)
/tmp/usb2lt48/test_shim_stress --helper 48480 --seconds 60   (ZIF socket empty)
/tmp/usb2lt48/test_helper_protocol 48480                     (adapter free)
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

## Transfer fields: why ReturnData and CheckBitsActual go in the request

Draft 0.2 sent ResumeData only for the resume types and never sent
CheckBitsActual. Started from zeros, the helper could not tell a field the
transfer left alone from one it set, and a field it left alone would have
come back as 0 instead of the application's value. Since draft 0.3 (owner,
2026-12-06) the client sends both, the helper starts the transfer from the
request's values, and returns each field whose value changed; the client
keeps the others. So the application's LtTransfer_t ends up as the shim
leaves it in-process (the shim's core, for example, replaces only the low
byte of ReturnData_ResumeData).
