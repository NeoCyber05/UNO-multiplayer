-- Plugin Wireshark đọc giao thức UNO: 4 byte độ dài (big-endian) + JSON, cổng TCP 9090.
local PORT = 9090
local HEADER_SIZE = 4
local MAX_BODY = 65536

local uno = Proto("uno", "UNO Protocol")
local fLength = ProtoField.uint32("uno.length", "Length", base.DEC)
local fId = ProtoField.int32("uno.id", "Id", base.DEC)
local fType = ProtoField.string("uno.type", "Type")
uno.fields = { fLength, fId, fType }

local json = Dissector.get("json")

local function frameLength(buffer, _, offset)
    return HEADER_SIZE + buffer(offset, HEADER_SIZE):uint()
end

local function dissectFrame(buffer, pinfo, tree)
    local body = buffer(HEADER_SIZE)
    local text = body:string()
    -- id và type luôn đứng trước payload nên lấy lần xuất hiện đầu tiên.
    local id = tonumber(text:match('"id"%s*:%s*(%-?%d+)')) or 0
    local kind = text:match('"type"%s*:%s*"([^"]*)"') or "?"

    local node = tree:add(uno, buffer(), "UNO Protocol, " .. kind .. ", id " .. id)
    node:add(fLength, buffer(0, HEADER_SIZE))
    node:add(fId, body, id)
    node:add(fType, body, kind)
    json:call(body:tvb(), pinfo, node)

    pinfo.cols.protocol = "UNO"
    pinfo.cols.info:append(" [" .. kind .. " id=" .. id .. "]")
    return buffer:len()
end

function uno.dissector(buffer, pinfo, tree)
    -- Độ dài sai thì để Wireshark hiện byte thô, giống cách server từ chối frame.
    if buffer:len() >= HEADER_SIZE then
        local length = buffer(0, HEADER_SIZE):uint()
        if length == 0 or length > MAX_BODY then return 0 end
    end
    pinfo.cols.info = pinfo.src_port .. " -> " .. pinfo.dst_port
    dissect_tcp_pdus(buffer, tree, HEADER_SIZE, frameLength, dissectFrame)
    return buffer:len()
end

DissectorTable.get("tcp.port"):add(PORT, uno)
