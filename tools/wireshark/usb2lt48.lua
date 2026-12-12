-- usb2lt48.lua - Wireshark dissectors for a USB2LT48 capture (USB2LT48_CAPTURE).
--
-- Install: copy this file into Wireshark's personal plugins folder
-- (Help > About Wireshark > Folders > Personal Lua Plugins), or open
-- Wireshark with  wireshark -X lua_script:usb2lt48.lua capture.pcapng
--
-- Two protocols:
--   u48di    the driver interface records (interface 0, LINKTYPE_USER0):
--            the application's opens, IOCTLs and transfers (TTs), and the
--            shim's log lines. Record format: shim/u48_capture.h.
--   usb2lt48 the USB2LT48 packets inside the USB bulk transfers (interface
--            1, USBPcap layout): requests on EP2 OUT, replies on EP6 IN
--            (shim spec, section 4.7).
-- Display filters: u48di.tt == 0x2c, u48di.kind == 5, usb2lt48.rc != 0, ...
-- tools\u48_capture_dump.py prints the same without Wireshark.

local KINDS = { [1] = "OPEN", [2] = "CLOSE", [3] = "IOCTL_BEGIN", [4] = "IOCTL_END",
                [5] = "TT_BEGIN", [6] = "TT_END", [7] = "NOTE" }
local CLASSES = { [0] = "not defined", [1] = "hardware", [2] = "configuration" }
local WINDRVR_CALLS = { [0x02] = "INOUT_PORT", [0x03] = "INOUT_PORT_MACRO", [0x0F] = "WINDRIVER_VERSION",
                        [0x1A] = "KP_OPEN", [0x1B] = "KP_CLOSE", [0x1C] = "KP_CALL", [0x26] = "SLEEP",
                        [0x2A] = "CARD_UNLOCK_V40", [0x51] = "DO_LICENSE", [0x55] = "CARD_LOCK_V50" }
local RCS = { [0] = "SUCCESS", [1] = "ASSERT_FAILED", [2] = "BAD_OPCODE", [3] = "BAD_PARAMETER",
              [4] = "BAD_PACKING", [5] = "BUSY_TIMEOUT", [6] = "BAD_MODE", [7] = "NO_DRIVER_BOARD",
              [8] = "LT48_UNPOWERED", [9] = "EXTENSION_CORRUPT", [10] = "LT48_RESET_FAILED",
              [11] = "SEQUENCE_ERROR" }
local CONFIG = { [0] = "HighOrderWordForNext", [1] = "ChangeOperatingMode", [2] = "BusyDurationTimeout",
                 [3] = "AssertionCheckIgnoreBits", [4] = "AssertionCheckPeriod", [5] = "AssertionCheckCounter",
                 [6] = "LoopbackBusyDuration", [7] = "(undefined)" }
local SCHEDULES = { [0] = "FinalSkip", [1] = "FinalWait", [2] = "FinalTest", [3] = "FinalRead",
                    [4] = "OverlappedSkip", [5] = "OverlappedWait", [6] = "ArrayTest", [7] = "ArrayRead" }
local CC = { [1] = "Not_Command_Bytes", [2] = "One_Command_Byte", [3] = "All_Command_Bytes" }
local NN = { [0] = "nothing", [1] = "low nibble", [2] = "high nibble", [3] = "byte" }

-- ---- The driver interface --------------------------------------------------------
local di = Proto("u48di", "USB2LT48 shim: driver interface")
local f = {
    kind = ProtoField.uint8("u48di.kind", "Kind", base.DEC, KINDS),
    version = ProtoField.uint8("u48di.version", "Record version"),
    call = ProtoField.uint32("u48di.call", "Call"),
    thread = ProtoField.uint32("u48di.thread", "Thread id"),
    handle = ProtoField.uint32("u48di.handle", "Handle", base.HEX),
    taken = ProtoField.uint32("u48di.taken", "Taken by the shim", base.DEC, { [0] = "no: to Windows", [1] = "yes" }),
    access = ProtoField.uint32("u48di.access", "Access", base.HEX),
    error = ProtoField.uint32("u48di.error", "Win32 error"),
    name = ProtoField.string("u48di.name", "Device name"),
    code = ProtoField.uint32("u48di.code", "IOCTL code", base.HEX),
    windrvr = ProtoField.string("u48di.windrvr", "WinDriver call"),
    in_size = ProtoField.uint32("u48di.in_size", "Input size"),
    out_size = ProtoField.uint32("u48di.out_size", "Output size"),
    ok = ProtoField.uint32("u48di.ok", "Succeeded"),
    returned = ProtoField.uint32("u48di.returned", "Bytes returned"),
    input = ProtoField.bytes("u48di.input", "Input buffer"),
    output = ProtoField.bytes("u48di.output", "Output buffer"),
    hkp = ProtoField.uint32("u48di.hkp", "hKernelPlugIn"),
    tt = ProtoField.uint32("u48di.tt", "TT (dwMessage)", base.HEX),
    class = ProtoField.uint32("u48di.class", "Class", base.DEC, CLASSES),
    result = ProtoField.uint32("u48di.result", "dwResult"),
    peek = ProtoField.bytes("u48di.peek", "At BufferPtr (undefined TT; may never have been set)"),
    extent = ProtoField.uint32("u48di.extent", "Buffer extent (bytes the TT can touch)"),
    before = ProtoField.bytes("u48di.before", "Buffer before"),
    after = ProtoField.bytes("u48di.after", "Buffer after"),
    text = ProtoField.string("u48di.text", "Log line"),
    lt = ProtoField.bytes("u48di.lt", "LtTransfer_t"),
    lt_cfg = ProtoField.uint32("u48di.lt.config", "ConfigTimeout_BaseAddr", base.HEX),
    lt_ver = ProtoField.uint32("u48di.lt.version_ptr", "VersionInfoPtr", base.HEX),
    lt_ret = ProtoField.uint32("u48di.lt.return_data", "ReturnData_ResumeData", base.HEX),
    lt_pad = ProtoField.uint32("u48di.lt.padding", "PaddingByte", base.HEX),
    lt_op = ProtoField.uint32("u48di.lt.opcode", "OpcodeByte", base.HEX),
    lt_p1 = ProtoField.uint32("u48di.lt.param1", "ParamByte_1", base.HEX),
    lt_p2 = ProtoField.uint32("u48di.lt.param2", "ParamByte_2", base.HEX),
    lt_p3 = ProtoField.uint32("u48di.lt.param3", "ParamByte_3", base.HEX),
    lt_buf = ProtoField.uint32("u48di.lt.buffer_ptr", "BufferPtr", base.HEX),
    lt_vs = ProtoField.uint16("u48di.lt.test_vec_size", "TestVecSize"),
    lt_rs = ProtoField.uint16("u48di.lt.request_size", "RequestSize"),
    lt_cf = ProtoField.uint32("u48di.lt.check_failed", "CheckFailed"),
    lt_cba = ProtoField.uint8("u48di.lt.check_bits_actual", "CheckBitsActual", base.HEX),
    lt_cbi = ProtoField.uint8("u48di.lt.check_bits_ignore", "CheckBitsIgnore", base.HEX),
}
di.fields = {}
for _, v in pairs(f) do table.insert(di.fields, v) end

-- plain arithmetic: Wireshark's bit library differs between its Lua versions
local function rshift(v, n) return math.floor(v / 2 ^ n) end
local function low3(v) return v % 8 end

local function windrvr_name(code)
    local fn = rshift(code, 2) % 4096
    if rshift(code, 16) == 0x8000 + 5432 and fn >= 0x901 then
        local n = fn - 0x901
        return string.format("WINDRVR %02X %s", n, WINDRVR_CALLS[n] or "(not known to the shim)")
    end
    return string.format("device %04X function %03X", rshift(code, 16), fn)
end

-- u32 n, then n bytes; returns the new offset
local function sized(tvb, tree, field, at)
    local n = tvb(at, 4):le_uint()
    if n > 0 then tree:add(field, tvb(at + 4, n)) end
    return at + 4 + n
end

local function lt_transfer(tvb, tree, at)
    local n = tvb(at, 4):le_uint()
    at = at + 4
    if n < 52 then
        if n > 0 then tree:add(f.lt, tvb(at, n)) end
        return at + n
    end
    local t = tree:add(f.lt, tvb(at, n))
    local o = { f.lt_cfg, f.lt_ver, f.lt_ret, f.lt_pad, f.lt_op, f.lt_p1, f.lt_p2, f.lt_p3 }
    for i, fld in ipairs(o) do t:add_le(fld, tvb(at + 4 * (i - 1), 4)) end
    t:add_le(f.lt_buf, tvb(at + 36, 4))
    -- 54 bytes: the LabTool-48XP's layout, BufferPtr 64 bits (upper half not used)
    local x = n == 54 and 4 or 0
    if x > 0 then t:append_text(" (48XP layout)") end
    t:add_le(f.lt_vs, tvb(at + 40 + x, 2))
    t:add_le(f.lt_rs, tvb(at + 42 + x, 2))
    t:add_le(f.lt_cf, tvb(at + 44 + x, 4))
    t:add(f.lt_cba, tvb(at + 48 + x, 1))
    t:add(f.lt_cbi, tvb(at + 49 + x, 1))
    return at + n
end

function di.dissector(tvb, pinfo, tree)
    if tvb:len() < 12 then return 0 end
    pinfo.cols.protocol = "U48 driver if"
    local kind = tvb(0, 1):uint()
    local t = tree:add(di, tvb())
    t:add(f.kind, tvb(0, 1))
    t:add(f.version, tvb(1, 1))
    t:add_le(f.call, tvb(4, 4))
    t:add_le(f.thread, tvb(8, 4))
    local call = tvb(4, 4):le_uint()
    local at = 12
    local info = KINDS[kind] or ("kind " .. kind)
    if kind == 7 then
        local text = tvb(at):string():gsub("%s+$", "")    -- the log line's own newline
        t:add(f.text, tvb(at), text)
        info = "NOTE " .. text
    elseif kind == 1 then
        t:add_le(f.handle, tvb(at, 4)); t:add_le(f.taken, tvb(at + 4, 4))
        t:add_le(f.access, tvb(at + 8, 4)); t:add_le(f.error, tvb(at + 12, 4))
        local name = tvb:len() > at + 16 and tvb(at + 16):string() or ""
        t:add(f.name, tvb(at + 16))
        info = string.format("OPEN %s -> %08X%s", name, tvb(at, 4):le_uint(),
                             tvb(at + 4, 4):le_uint() == 1 and " (shim)" or " (to Windows)")
    elseif kind == 2 then
        t:add_le(f.handle, tvb(at, 4)); t:add_le(f.taken, tvb(at + 4, 4))
        info = string.format("CLOSE %08X", tvb(at, 4):le_uint())
    elseif kind == 3 then
        local code = tvb(at + 4, 4):le_uint()
        t:add_le(f.handle, tvb(at, 4)); t:add_le(f.code, tvb(at + 4, 4))
        t:add(f.windrvr, tvb(at + 4, 4), windrvr_name(code))
        t:add_le(f.in_size, tvb(at + 8, 4)); t:add_le(f.out_size, tvb(at + 12, 4))
        t:add_le(f.taken, tvb(at + 16, 4))
        sized(tvb, t, f.input, at + 20)
        info = string.format("#%d IOCTL %s", call, windrvr_name(code))
    elseif kind == 4 then
        local code = tvb(at + 4, 4):le_uint()
        t:add_le(f.handle, tvb(at, 4)); t:add_le(f.code, tvb(at + 4, 4))
        t:add(f.windrvr, tvb(at + 4, 4), windrvr_name(code))
        t:add_le(f.ok, tvb(at + 8, 4)); t:add_le(f.error, tvb(at + 12, 4)); t:add_le(f.returned, tvb(at + 16, 4))
        local o = sized(tvb, t, f.input, at + 20)
        sized(tvb, t, f.output, o)
        info = string.format("#%d IOCTL %s done%s", call, windrvr_name(code),
                             tvb(at + 8, 4):le_uint() == 1 and "" or ", FAILED")
    elseif kind == 5 then
        local tt = tvb(at + 4, 4):le_uint()
        t:add_le(f.hkp, tvb(at, 4)); t:add_le(f.tt, tvb(at + 4, 4)); t:add_le(f.class, tvb(at + 8, 4))
        local o = lt_transfer(tvb, t, at + 12)
        t:add_le(f.extent, tvb(o, 4))
        sized(tvb, t, f.peek, o + 4)
        local op = tvb(at + 12 + 4 + 16, 1):uint()
        info = string.format("#%d TT %02X (%s) op %02X", call, tt, CLASSES[tvb(at + 8, 4):le_uint()] or "?", op)
    elseif kind == 6 then
        local tt = tvb(at, 4):le_uint()
        t:add_le(f.tt, tvb(at, 4)); t:add_le(f.result, tvb(at + 4, 4))
        local o = lt_transfer(tvb, t, at + 8)
        t:add_le(f.extent, tvb(o, 4))
        local n = tvb(o + 4, 4):le_uint()
        if n > 0 then
            t:add(f.before, tvb(o + 8, n))
            t:add(f.after, tvb(o + 8 + n, n))
        end
        info = string.format("#%d TT %02X -> %d", call, tt, tvb(at + 4, 4):le_uint())
    end
    pinfo.cols.info = info
    return tvb:len()
end

local USER0 = (wtap_encaps and wtap_encaps.USER0) or (wtap and wtap.USER0) or 45
DissectorTable.get("wtap_encap"):add(USER0, di)

-- ---- USB2LT48 packets in the USB bulk transfers ---------------------------------------
local u48 = Proto("usb2lt48", "USB2LT48 protocol")
local g = {
    op = ProtoField.uint8("usb2lt48.opcode", "Opcode", base.HEX),
    rc = ProtoField.uint8("usb2lt48.rc", "ReturnCode", base.HEX, RCS),
    seq = ProtoField.uint8("usb2lt48.seq", "SequenceNumber", base.HEX),
    option = ProtoField.uint8("usb2lt48.option", "Configuration option", base.DEC, CONFIG, 0x07),
    a = ProtoField.uint8("usb2lt48.a", "a bit", base.DEC, nil, 0x08),
    value = ProtoField.uint16("usb2lt48.value", "Value", base.HEX),
    cc = ProtoField.uint8("usb2lt48.cc", "Command mode", base.DEC, CC, 0xC0),
    nn = ProtoField.uint8("usb2lt48.nn", "Receive nibbles", base.DEC, NN, 0x30),
    rrr = ProtoField.uint8("usb2lt48.schedule", "Receive schedule", base.DEC, SCHEDULES, 0x07),
    len = ProtoField.uint8("usb2lt48.length", "PacketLength"),
    strobes = ProtoField.uint8("usb2lt48.strobes", "StrobeCount"),
    outb = ProtoField.bytes("usb2lt48.out", "OutBytes"),
    inb = ProtoField.bytes("usb2lt48.in", "InBytes"),
    lpt = ProtoField.bytes("usb2lt48.usb2lpt", "USB2LPT operation"),
}
u48.fields = {}
for _, v in pairs(g) do table.insert(u48.fields, v) end

local dir_field = Field.new("usb.endpoint_address.direction")
local sent = {}         -- SequenceNumber -> "config" / "data", from the requests (first pass)
local reply_kinds = {}  -- frame -> { [offset] = kind }, remembered for later passes

local function request(tvb, tree)
    local at, parts = 0, {}
    while at < tvb:len() do
        local op = tvb(at, 1):uint()
        if op < 0x30 then
            local n = (op >= 0x10 and op < 0x20) and 1 or 2
            if at + n > tvb:len() then n = tvb:len() - at end
            tree:add(g.lpt, tvb(at, n))
            table.insert(parts, string.format("LPT %02X", op))
            at = at + n
        elseif op < 0x40 then
            if at + 4 > tvb:len() then break end
            local s = tree:add(u48, tvb(at, 4), string.format("%s = %04X", CONFIG[low3(op)],
                                                              tvb(at + 2, 2):le_uint()))
            s:add(g.op, tvb(at, 1)); s:add(g.option, tvb(at, 1)); s:add(g.a, tvb(at, 1))
            s:add(g.seq, tvb(at + 1, 1)); s:add_le(g.value, tvb(at + 2, 2))
            sent[tvb(at + 1, 1):uint()] = "config"
            table.insert(parts, string.format("%s %04X", CONFIG[low3(op)], tvb(at + 2, 2):le_uint()))
            at = at + 4
        else
            if at + 4 > tvb:len() then break end
            local ln = tvb(at + 2, 1):uint()
            local n = math.min(3 + ln, tvb:len() - at)
            local s = tree:add(u48, tvb(at, n), string.format("Data %s, %d strobes",
                               SCHEDULES[low3(op)], tvb(at + 3, 1):uint()))
            s:add(g.op, tvb(at, 1)); s:add(g.cc, tvb(at, 1)); s:add(g.nn, tvb(at, 1)); s:add(g.a, tvb(at, 1))
            s:add(g.rrr, tvb(at, 1)); s:add(g.seq, tvb(at + 1, 1)); s:add(g.len, tvb(at + 2, 1))
            s:add(g.strobes, tvb(at + 3, 1))
            if n > 4 then s:add(g.outb, tvb(at + 4, n - 4)) end
            sent[tvb(at + 1, 1):uint()] = "data"
            table.insert(parts, string.format("%s x%d", SCHEDULES[low3(op)], tvb(at + 3, 1):uint()))
            at = at + n
        end
    end
    return table.concat(parts, ", ")
end

local function reply(tvb, pinfo, tree)
    local kinds = reply_kinds[pinfo.number]
    if not kinds then
        kinds = {}
        reply_kinds[pinfo.number] = kinds
    end
    local at, parts = 0, {}
    while at + 2 <= tvb:len() do
        local seq = tvb(at + 1, 1):uint()
        local kind = kinds[at]
        if not kind then
            kind = sent[seq] or (tvb:len() - at == 2 and "config" or "data")
            kinds[at] = kind
        end
        local rc = tvb(at, 1):uint()
        if kind == "data" and at + 4 <= tvb:len() then
            local ln = tvb(at + 2, 1):uint()
            local n = math.min(3 + ln, tvb:len() - at)
            local s = tree:add(u48, tvb(at, n), string.format("Reply %s, %d strobes", RCS[rc] or rc,
                                                              tvb(at + 3, 1):uint()))
            s:add(g.rc, tvb(at, 1)); s:add(g.seq, tvb(at + 1, 1)); s:add(g.len, tvb(at + 2, 1))
            s:add(g.strobes, tvb(at + 3, 1))
            if n > 4 then s:add(g.inb, tvb(at + 4, n - 4)) end
            at = at + n
        else
            local s = tree:add(u48, tvb(at, 2), string.format("Reply %s", RCS[rc] or rc))
            s:add(g.rc, tvb(at, 1)); s:add(g.seq, tvb(at + 1, 1))
            at = at + 2
        end
        table.insert(parts, RCS[rc] or tostring(rc))
    end
    return table.concat(parts, ", ")
end

function u48.dissector(tvb, pinfo, tree)
    if tvb:len() == 0 then return 0 end
    pinfo.cols.protocol = "USB2LT48"
    local d = dir_field()
    local is_in = d and (d.value == 1 or d.value == true)
    local t = tree:add(u48, tvb(), is_in and "USB2LT48 replies" or "USB2LT48 requests")
    if is_in then
        pinfo.cols.info = "Reply: " .. reply(tvb, pinfo, t)
    else
        pinfo.cols.info = "Request: " .. request(tvb, t)
    end
    return tvb:len()
end

function u48.init()
    sent = {}
    reply_kinds = {}
end

-- bulk transfers of an unknown interface class (the capture has no descriptors)
DissectorTable.get("usb.bulk"):add(0xffff, u48)
