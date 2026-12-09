# LT48 Server RPC Protocol Specification (draft 0.5, TENTATIVE)
USB2LT48 Project. 2026.

**Status: TENTATIVE draft (2026-12-05; 0.4 on 2026-12-06: a transfer's
result fields are exactly those it wrote, ReturnData as one byte, 5.8; 0.3
of the same day, which sent ReturnData and CheckBitsActual in requests, is
withdrawn; named Burner RPC Protocol, before Helper Protocol, on 2026-12-06,
and LT48 Server RPC Protocol on 2026-12-08;
the byte fields of a request: only their low byte is used, 5.8;
0.5 on 2026-12-08: port 14848, was 48480, section 3).
Every method, field and value
here is TENTATIVE until the owner accepts it.** Background and the choices
behind it: `docs/notes/broader-platform-support.md`. A first LT48 server:
`server/README.md`.

## 1. Introduction

The **LT48 server** ("the server" in this document) is a program next to
the USB2LPT adapter (on Linux the daemon `lt48d`, owner 2026-12-08; a
Windows build would be the LT48 service). It
owns the adapter and the LT48 session: it finds and claims the adapter,
checks the stock firmware, loads the firmware extension, and runs the
application's transfers through the shim's core and session ([2],
sections 4 and 5). Its clients reach it over a TCP connection with the
protocol below:

- the shim DLL inside the application, under Wine or on another PC;
- outside developers' programs;
- our own native programs.

The protocol carries **transfers**: a TransferType of the driver interface
specification ([1], section 4) with its LtTransfer_t fields, and the bytes
of the application's buffer. It does not carry USB2LT48 packets. Packing,
SequenceNumbers, the opcode "a" bit and packets in flight stay in the
server, next to the adapter. TCP already delivers every message, in order.

The protocol is **standard MessagePack-RPC** [3] over TCP (owner,
2026-12-05): MessagePack [4] encoding, string method names. Any
MessagePack-RPC client library can talk to the server unchanged. This
document defines the methods, their parameters and results, the errors
and the notifications.

[1] LabTool-48 to PC Device Driver Interface Specification.
[2] USB2LT48 Shim DLL to USB Protocol Specification.
[3] MessagePack-RPC specification,
    https://github.com/msgpack-rpc/msgpack-rpc/blob/master/spec.md
    (no version or date given).
[4] MessagePack specification, https://github.com/msgpack/msgpack/blob/master/spec.md
[5] LabTool-48 to PC Parallel Interface Specification.

## 2. MessagePack-RPC as used here

The three messages of [3], each a MessagePack array:

```plaintext
| Message      | Array                          | Sent by
|:-------------|:-------------------------------|:--------
| Request      | [0, msgid, method, params]     | the client only
| Response     | [1, msgid, error, result]      | the server only
| Notification | [2, method, params]            | the server only
```

- **msgid**: an unsigned 32-bit integer chosen by the client, not in use
  by any of its outstanding requests. The response carries the same
  msgid.
- **method**: a string, the method or notification name (sections 5, 6).
- **params**: an array, always, even when empty.
- **error**: nil on success. Otherwise an array `[code, text]`: an integer
  status code (section 4) and a string for people (logs, message boxes),
  which a program must not parse. When error is not nil, result is nil.
- **result**: as given for each method, or nil.

Types and encodings:

- An **integer** may use any MessagePack integer encoding that holds its
  value. Encoders normally pick the shortest, and receivers must accept
  them all.
- **Booleans** are MessagePack true and false.
- **Strings** are MessagePack str, in UTF-8. They carry names and IDs,
  never bytes of the LT48's data.
- **Bytes** of the application's buffer are MessagePack bin.
- A **map** has string keys. A receiver ignores keys it does not know, so
  later versions can add them. A key the receiver needs but cannot find
  counts as 0, false or empty, unless the method says otherwise.

## 3. Connection

- TCP, port 14848. The server listens on 127.0.0.1 only, unless it is
  configured to listen on other addresses (`broader-platform-support.md`,
  "Over the network": security).
- The messages follow one another on the connection with nothing in
  between: MessagePack values delimit themselves.
- **One connection is one client session.** A claim belongs to the
  connection that made it.
- The first request must be `hello`. Any other first request gets error
  BAD_STATE.
- **Message size.** Until `hello` has been answered, neither side sends a
  message longer than 65536 bytes (T.B.C.). After that, each side's limit
  is the max_message it gave in `hello`.
- **Bad input.** A message that is valid MessagePack but not a request of
  this protocol gets error BAD_MESSAGE, if it has a msgid that can be
  read. Bytes that are not valid MessagePack, or a message over the size
  limit, make the server close the connection, since it can no longer
  find where the next message starts.
- **When the connection closes** (the client exits or crashes, or the link
  fails), the server lets the transfer in progress finish (it cannot be
  stopped halfway through a USB packet), leaves USB2LT48_MODE (Driver Board
  off) and releases the adapter. Queued requests are dropped. How a
  silently dead link is detected (TCP keepalive, timers) is T.B.D.

## 4. Status codes

The code in an error array. Code 0 is never sent: success is error nil.

```plaintext
|  val | Symbolic Name     | Description
|-----:|:------------------|:-------------
|    1 | BAD_MESSAGE       | Not a request of this protocol: wrong array length, a missing or wrong-typed parameter, an out_data length that does not match the transfer.
|    2 | UNKNOWN_METHOD    | No such method in this protocol version.
|    3 | VERSION_MISMATCH  | hello: the major protocol versions differ. The server closes the connection after this response.
|    4 | BAD_STATE         | Not allowed now: no hello yet, a second hello, no adapter claimed, a second claim.
|    5 | NO_ADAPTER        | No adapter is connected: a claim with none plugged in, or a request while the claimed one is unplugged. Nothing was done.
|    6 | IN_USE            | claim: the adapter is held by another client of this server, or by a program on the server's machine.
|    7 | FIRMWARE_UNKNOWN  | claim: the adapter's stock firmware is not a known build ([2], section 2). claim with force_firmware overrides this.
|    8 | FIRMWARE_MODIFIED | claim, or a later reload of the extension: the stock firmware in RAM differs from the boot EEPROM. The adapter must be unplugged and plugged in again.
|    9 | EXTENSION_FAILED  | The firmware extension could not be loaded or verified.
|   10 | TOO_LARGE         | The response would exceed the client's max_message. Nothing was done.
|   11 | NOT_FOUND         | abort: no request with that msgid is running or queued.
|   12 | INTERNAL          | The server failed in a way not covered above. Its log has the details.
|   13 | REFUSED           | transfer: the client's policy does not allow what the transfer would send to the LT48 (section 7). Nothing of it was sent.
```

## 5. Methods

```plaintext
| Method        | Purpose
|:--------------|:---------
| hello         | Protocol versions, message size limits, names
| list_adapters | The adapters the server can see, and who holds them
| claim         | Take an adapter for this connection; load the extension
| release       | Leave the mode and give the adapter up
| enter         | Enter USB2LT48_MODE (Driver Board on, or loopback)
| leave         | Leave USB2LT48_MODE (Driver Board off, pins back to the stock firmware)
| reset_lt48    | Hard-reset the LT48 ([2], section 4.4.1, LT48_RESET)
| transfer      | Run one TransferType
| abort         | End a running or queued request early
| status        | The session's state, for display and logs
```

**Order.** The server carries out requests in the order they arrive, one
at a time. A client may send several without waiting (pipelining), and
each gets its own response. abort and status are the exception: they are
answered at once, even while another request runs, so their responses
may overtake responses to earlier requests ([3] allows replies in any
order). The vendor application never pipelines: the shim sends one
transfer and waits for its response.

### 5.1. hello

params: `[info]`. result: `info`, the server's own. info is a map:

```plaintext
| Key         | Type           | Description
|:------------|:---------------|:------------
| protocol    | [int, int]     | [major, minor]: [0, 5] for this draft. Majors must be equal; a higher minor only adds things, and the lower one is used.
| max_message | int            | Largest message the sender accepts, in bytes. At least 131072 (T.B.C.): enough for any transfer of bytes (at most 65535) and any single test vector (at most 32767 bytes), with room to spare.
| name        | string         | Client: a name for people, shown as the holder of an adapter. Server: its name and version.
| features    | array of string| Optional features the sender supports; none defined yet.
| program     | string         | Client, optional: its program file name, e.g. DatamanWDR.exe
| pid         | int            | Client, optional: its own process ID (under Wine, the Windows one)
| user        | string         | Client, optional: the user it runs as
| host        | string         | Client, optional: the name of the machine it runs on
```

The client's optional keys only describe it to people (5.2.1). The server
does not check them and never acts on them.

### 5.2. list_adapters

params: `[]`. Allowed before claim. result: an array with one map per
adapter:

```plaintext
| Key               | Type            | Description
|:------------------|:----------------|:------------
| instance_id       | string          | Opaque. Compared only as a whole string.
| hardware_ids      | array of string | In the form USB\VID_xxxx&PID_xxxx&REV_xxxx, built by the server from the device descriptor ([2], section 2). The client compares them whole, like the Windows ones.
| state             | int             | 0 free; 1 claimed by this connection; 2 claimed by another client of this server; 3 in use by a program on the server's machine.
| holder            | map             | state 2 or 3: who holds the adapter (5.2.1). Absent in state 0 and 1.
| high_speed        | bool            | true at high speed, false at full speed
| extension_version | int             | Version of the extension in the FX2 now, 0 if none
```

#### 5.2.1. The holder map

Who holds an adapter, for people: in an "in use" message they can act
on. Nothing in the protocol depends on it. A claim belongs to a
connection and ends when the connection closes, so it cannot go stale. A
client that hangs with its connection open is the case where the user
needs it, to know which program to end.

Every key is optional. A client must expect any of them to be missing.
The keys fall into two groups:

- **Seen**: the server found these out itself, and they can be trusted.
- **Declared**: copied from the holder's hello (5.1). The holder chose
  them, so they are information only.

```plaintext
| Key        | Group    | Type   | Description
|:-----------|:---------|:-------|:------------
| kind       | seen     | int    | 0 a client of this server (state 2); 1 a program on the server's machine that opened the adapter directly (state 3)
| since      | seen     | int    | When the claim was made: seconds since 1970-01-01 UTC
| address    | seen     | string | kind 0: the client's address and port as the server sees them, e.g. 192.168.1.20:51234
| pid        | seen     | int    | Process ID on the server's machine: for kind 0 if the client is on the same machine and the server can find the process that owns the connection (under Wine, the Unix process); for kind 1 if the program published it
| program    | seen     | string | kind 1: the program's file name, if it published it
| name       | declared | string | The holder's hello name
| client_pid | declared | int    | The pid from its hello
| client_program | declared | string | The program from its hello
| user       | declared | string | The user from its hello
| host       | declared | string | The host from its hello
```

**Programs outside the server (kind 1).** On the server's machine, our
own programs (the DLL and the tools) claim an adapter with a named
semaphore per instance ID ([2], section 2). The semaphore does not say
who holds it. So whoever takes it also publishes its process ID, program
file name and claim time:
- on Windows, in a small named shared memory block named after the same
  instance ID;
- on Linux, in a file under /run/user/<uid>/.

The details are T.B.D. Any other program shows as kind 1 with no other
keys: an unknown program.

**How much a remote client sees** is set in the server's configuration
(T.B.D., section 8). Address, pid, user and host say a lot about a
person and their machine.

### 5.3. claim

params: `[instance_id, options]`.

- **instance_id**: the adapter to claim, or an empty string, in which case
  the server chooses a free one by the hardware ID rule.
- **options**: a map:
  - **force_firmware** (bool): load the extension even on a stock firmware
    that is not a known build ([2], section 2).

result: `{instance_id}`, the adapter claimed.

Like KP_OPEN in the shim ([2], section 5.8), claim checks the stock
firmware and loads the extension, unless the same one is already there.
It does not enter USB2LT48_MODE.

Errors: BAD_STATE (an adapter is already claimed), NO_ADAPTER, IN_USE,
FIRMWARE_UNKNOWN, FIRMWARE_MODIFIED, EXTENSION_FAILED. The text of an
IN_USE error names the holder (5.2.1), as far as the client may see it,
so the shim can show it to the user as it is.

### 5.4. release

params: `[]`. result: nil. Leaves USB2LT48_MODE if the session is in it,
then gives up the adapter. Closing the connection does the same.

### 5.5. enter

params: `[options]`. Enters USB2LT48_MODE with RECOVERY_RESYNC and
CHECK_EXTENSION ([2], section 4.4.1). options is a map:

```plaintext
| Key                   | Type | Description
|:----------------------|:-----|:------------
| loopback              | bool | Loopback mode, no pins ([2], 4.4.1). Otherwise DRIVER_POWER.
| reset_lt48            | bool | Also hard-reset the LT48. Not with loopback.
| busy_duration_timeout | int  | In the application's units, as in TT 0F/2B ([1], 4.1.2). Absent: 20000.
```

result: `{return_code}`, the FX2's ReturnCode ([2], section 4.6):
SUCCESS, NO_DRIVER_BOARD, LT48_UNPOWERED, LT48_RESET_FAILED and so on.

As in the shim ([2], 5.8), a return_code other than SUCCESS does not end
the session. The client tells the user, and the next transfer tries to
enter the mode again. After EXTENSION_CORRUPT the server reloads the
extension itself; if that fails, the error is FIRMWARE_MODIFIED or
EXTENSION_FAILED.

### 5.6. leave

params: `[]`. result: nil. Leaves USB2LT48_MODE.

### 5.7. reset_lt48

params: `[]`. result: `{return_code}`, as for enter (SUCCESS or
LT48_RESET_FAILED, and so on).

Hard-resets the LT48, which must be in the mode with DRIVER_POWER ([2],
5.7). It takes about 0.6 s. The shim sends it when the application
asserts nReset through the control register.

### 5.8. transfer

Runs one TransferType, as KP_CALL does ([1], 3.5 and 4).

- **Taken:** the hardware transfer types (those the shim's core handles),
  and 0F/2B (timeout), which sets BusyDurationTimeout for the transfers
  that follow.
- **Not taken:** 0E/2A (base address) and 13/2F (plug-in version). They
  concern the client's view of the port and are answered by the client.
- An undefined TransferType gives dw_result 1000h, as on the old driver.

params: `[transfer_type, fields, out_data]`.

- **transfer_type** (int): WD_KERNEL_PLUGIN_CALL.dwMessage, of the first
  or second generation.
- **fields** (map): the LtTransfer_t fields the transfer reads, as the
  application set them, under their names in [1], section 4. A client may
  leave out the fields its transfer type does not use; they count as 0.
  Fields that are only results (ReturnData, CheckBitsActual) are not sent.
  - ResumeData: the resume transfer types of test vectors (3F, 41) only;
    the server uses only its low WORD
  - PaddingByte, OpcodeByte, ParamByte_1, ParamByte_2, ParamByte_3:
    0..255. As on the old driver, which uses only the low byte of these
    DWORDs ([1], section 4), the server uses only the low byte of a larger
    value.
  - TestVecSize, RequestSize
  - CheckFailed, CheckBitsIgnore
  - ConfigTimeout: 0F/2B only

  Two LtTransfer_t fields of [1] hold two values each, depending on the
  transfer type. Here each value has its own key:
  - ReturnData_ResumeData is ReturnData (the byte a fixed-length transfer
    type returns: a result only) or ResumeData (the position in a vector).
  - ConfigTimeout_BaseAddr is ConfigTimeout or BaseAddr. BaseAddr is not
    sent: 0E/2A is answered by the client.

  The shim maps between the two forms by transfer type.
- **out_data** (bin): for the transfer types that read the buffer, the
  bytes from BufferPtr over the transfer's extent: the most it can touch,
  worked out from its fields before the call (the shim's
  `u48_buffer_extent`). Empty for the other transfer types.

The pointers in LtTransfer_t (BufferPtr, VersionInfoPtr) are not sent.
The server works out the extent the same way and answers BAD_MESSAGE if
out_data's length differs. A request that would exceed the server's
max_message is sliced by the client (5.8.1).

result: a map.

```plaintext
| Key             | Type | Description
|:----------------|:-----|:------------
| dw_result       | int  | WD_KERNEL_PLUGIN_CALL.dwResult, as from the old driver
| fields          | map  | The result fields the transfer wrote, each present only if it wrote it: ReturnData (one byte, 0..255), ResumeData (one WORD, 0..65535), RequestSize, CheckFailed, CheckBitsActual. The client leaves the others as they are.
| buffer_advance  | int  | How far BufferPtr moved (may be negative, T.B.C.). The client adds it to BufferPtr.
| in_offset       | int  | Where in_data starts, relative to BufferPtr before the call
| in_data         | bin  | The bytes the transfer wrote into the buffer: one contiguous range. Empty for the transfer types that only read it.
| adapter_lost    | bool | The adapter disappeared during the transfer, and the transfer could not carry on (5.8.2)
| strobes         | int  | For diagnosis: the strobes this transfer made
| fx2_return_code | int  | For diagnosis: the last FX2 ReturnCode other than SUCCESS in this transfer, or 0
```

The client then:
1. writes the returned fields into the application's LtTransfer_t:
   ReturnData into the low byte of ReturnData_ResumeData only ([1],
   section 4: only that byte is used for ReturnData), ResumeData into the
   low WORD only (only that WORD is used for ResumeData); the rest of the
   field is left as it was (owner, 2026-12-06: results carry only what the
   transfer wrote, nothing the client sent is echoed);
2. copies in_data to BufferPtr + in_offset;
3. adds buffer_advance to BufferPtr;
4. returns dw_result.

#### 5.8.1. Slicing large test-vector transfers

A test-vector transfer can carry up to RequestSize times TestVecSize
bytes: close to 2 GB. Every other transfer type carries at most 65535
bytes, and fits in any max_message.

If a test-vector transfer would not fit in one message, the client cuts
it at vector boundaries into **slices** and sends each as a transfer of
its own. This does not change what the application sees:

- At a vector boundary the old driver has finished the vector and its
  test; the next vector starts with a strobe. A slice starts with a wait
  for not busy (timeout code 2) and a mode select ([1], 4.3.2, 4.3.4).
  The wait passes at once, because the previous slice ended with Busy
  confirmed low, and the mode is the one already selected.
- The pause between slices is like the pause between two calls of the
  application. The LT48 waits for strobes and has no timeout of its own.
- Each vector's tests are made within its own slice: after the vector for
  2D/3F, after every byte for 34/41.

Rules for the client:

1. Choose N, the vectors per slice, so that a slice fits in max_message.
   One vector always fits (max_message, 5.1).
2. The first slice is the transfer type the application asked for. A
   resume (3F, 41) keeps its ResumeData, and its first vector is the one
   in progress. Every later slice is the start type of the same
   generation: 2D or 34 (11 or 18 for the first generation), with
   RequestSize N or what is left, and out_data the next bytes of the
   buffer.
3. After each slice, the client writes its results into its own copy of
   the fields, as for an ordinary transfer, and moves BufferPtr on by
   buffer_advance. A key a slice does not return keeps the value from
   before it (CheckBitsActual after a slice that made no test, for
   example).
4. The client stops after a slice that did not succeed: dw_result is not
   1, or CheckFailed is 1. RequestSize then becomes the slice's
   RequestSize plus the vectors of the slices not sent. After the last
   slice it is 0xFFFF, as the slice returned it.
5. dw_result, ResumeData, CheckFailed and CheckBitsActual are those of the
   last slice sent.

Proof: test_shim compares the shim with the reference model of the old
driver. Running it with a small max_message forces slicing on every
test-vector transfer (T.B.D.).

#### 5.8.2. Errors in a transfer

These follow the shim ([2], 5.8). The client sees what an application on
the old driver would see.

- BUSY_TIMEOUT and ASSERT_FAILED come back as the old driver returns them.
- Every other FX2 failure (a lost reply, a ReturnCode other than these)
  comes back as a timeout at the wait where the transfer stopped, as a
  pulled parallel cable would look. So does an unrecoverable USB
  disconnect (shim spec 5.8, "Errors"). The server enters the mode again
  before the next transfer.
- **Unplugged before the transfer:** error NO_ADAPTER, and nothing was
  done. The client may ask the user (Retry / Ignore) and send the
  transfer again.
- **Dropped out during the transfer and back with its FX2 still
  running** (no power loss): the server carries on with the transfer
  (shim spec 5.8, "Dropouts"), which ends as it would have without the
  dropout, with adapter_lost false. The server waits for the adapter up
  to 3 s (TENTATIVE) within the transfer.
- **Unplugged during the transfer** (otherwise): no error, the timeout
  result, and adapter_lost true. The client may ask the user to plug the
  adapter in again before it returns to the application.

### 5.9. abort

params: `[msgid]`, the msgid of the request to end. result: nil, sent at
once. Error NOT_FOUND if no request with that msgid is running or queued.

- **A queued request** is dropped. Its response is a transfer that timed
  out at its first wait (for a transfer), or its usual result (for any
  other request; T.B.D.).
- **A running transfer** ends at its next unconfirmed wait, after the
  packets already sent, as after a USB fault (5.8.2). Its response
  reports that timeout.

TENTATIVE: what a client may use abort for. The vendor application never
cancels a transfer.

### 5.10. status

params: `[]`. result: a map.

```plaintext
| Key               | Type | Description
|:------------------|:-----|:------------
| claimed           | bool | This connection holds an adapter
| connected         | bool | The claimed adapter is plugged in
| in_mode           | bool | USB2LT48_MODE is entered
| running           | bool | A request is being carried out
| last_return_code  | int  | The last FX2 ReturnCode other than SUCCESS in this session, or -1
| high_speed        | bool |
| extension_version | int  | Of the extension in the FX2, 0 if none
| transfers         | int  | Transfers run in this session
| errors            | int  | Of those, the ones ended by an error other than BUSY_TIMEOUT or ASSERT_FAILED
```

## 6. Notifications

The server sends these to the client holding the adapter.

```plaintext
| Method       | params        | Meaning
|:-------------|:--------------|:---------
| adapter_gone | [instance_id] | The claimed adapter was unplugged while no transfer ran (the shim's idle watcher, now in the server)
| adapter_back | [instance_id] | It is back: the extension is loaded again, and the next transfer enters the mode again
```

A client may ignore any notification, including names it does not know.

## 7. Protecting the hardware

The server protects the hardware where it can (owner, 2026-12-05). It
can do this better than any client: it is the only path to the adapter,
and it sees every byte sent to the LT48, in order, from the LT48's reset
onwards. There are two levels.

### 7.1. The adapter: always, completely

The USB2LPT adapter's hardware cautions hold whatever a client sends.
The protocol has no way to express a breach:

- no method writes the boot EEPROM or the feature register;
- none sends raw USB2LPT or USB2LT48 packets;
- none writes FX2 RAM other than the extension the server loads itself;
- none aborts an arbitrary pipe.

The Driver Board is powered only after the detection checks, by the
extension itself ([2], 4.4.1).

### 7.2. The LT48 and the part in its socket: by policy, where possible

Transfers carry LT48 commands ([5], sections 7 and 8). The server can
follow the command interpreter through the stream it sends and refuse a
transfer by policy, for example a DAC set above a limit, or a programming
rail routed to a socket pin. A refused transfer gets error REFUSED, and
none of it is sent.

What the server cannot police:

- **Code run by the LT48.** LABTOOL_OP_39 writes any external memory, and
  LABTOOL_OP_3B, 3C, 3D and the soft opcodes 70h..77h run code ([5],
  9.1). Code can do anything the LT48 can. Soft opcodes also define their
  own parameters, so after one runs the server can no longer tell
  commands from parameters.
- **The FPGA image.** LABTOOL_OP_38 loads a logic-map, which changes
  what every FPGA byte does ([5], sections 6 and 10).

So a policy that has to hold must refuse these too, apart from code and
images the server knows: its own soft opcodes, with known parameter
counts, and known logic-maps. That is a **restricted** client. An
unrestricted client may send anything, as the vendor application did
through the old driver.

T.B.D.:
- the policies and their limits;
- which policy each client gets: set in the server's configuration, by
  where the client connects from, perhaps unrestricted for clients on the
  server's machine;
- what follows a refusal in the middle of a command whose first bytes an
  earlier transfer already sent (the LT48 waits for the rest: reset it?).

## 8. Open points

- Whether a failed transfer should drop the requests queued behind it
  (pipelining clients).
- Detecting a dead link, and how long the server keeps the LT48 powered
  for a client that does not come back.
- Authentication when listening beyond 127.0.0.1: TLS, a shared key, or
  SSH forwarding only.
- Which holder keys (5.2.1) a remote client may see. A likely default:
  all of them for clients on the server's machine; only kind and since
  for the others.
- How our programs publish themselves as holders outside the server
  (5.2.1): names, layout, and cleanup after a crash.
- The LT48 policies (7.2).
- Capture: how the client and the server record this protocol in pcapng,
  beside the driver interface records. Wireshark has no MessagePack-RPC
  dissector of its own (T.B.C.); our Lua dissector could decode it.
- The shim's C client is written (our own MessagePack codec, Winsock
  functions XP has); how it chooses between a server and local USB is in
  `shim/README.md` for now.
