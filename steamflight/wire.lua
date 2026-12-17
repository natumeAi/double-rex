-- Packet layout shared with native/protocol.h. No game pointers cross this interface.
local M = { size = 300, inbox_size = 332 }
local format = "<c8I4I4I4I4I8I8I8I4I4I4dddddddc128c32I4c16"
assert(string.packsize(format) == M.size-4)
function M.crc(bytes)
    local crc = 0xffffffff
    for index = 1, #bytes do
        crc = crc ~ bytes:byte(index)
        for _ = 1, 8 do crc = (crc >> 1) ~ ((-(crc & 1)) & 0xedb88320) end
    end
    return (~crc) & 0xffffffff
end
local function finite(value) return type(value)=="number" and value==value and math.abs(value)<=1e12 end
function M.encode(packet)
    if packet.active then
        for _,key in ipairs({"game_time","x","y","z","pitch","yaw","roll"}) do assert(finite(packet[key]),"missing/non-finite "..key) end
        assert(packet.generation and packet.generation>0,"missing generation")
    end
    local world=packet.world or ""
    assert(#world<128 and not world:find("%z"), "invalid world path")
    local zone=packet.zone or 0
    assert(zone==0 or (packet.active and (zone==1 or zone==2)), "invalid return zone")
    local call=packet.callsign or ""
    assert(#call<=12 and not call:find("[^A-Za-z]"),"invalid callsign")
    local bytes=string.pack(format,"AC8FLY1\0",3,M.size,packet.app or 0,packet.active and 1 or 0,
        packet.nonce or 0,packet.sequence or 0,packet.sent_ms or 0,packet.generation or 0,
        packet.ack_generation or 0,packet.aircraft or 0,packet.game_time or 0,
        packet.x or 0,packet.y or 0,packet.z or 0,packet.pitch or 0,packet.yaw or 0,packet.roll or 0,
        world,packet.build or string.rep("\0",32),zone,call)
    return bytes..string.pack("<I4",M.crc(bytes))
end
function M.decode(bytes)
    if #bytes~=M.size or string.unpack("<I4",bytes,-4)~=M.crc(bytes:sub(1,-5)) then return nil end
    local magic,version,size,app,active,nonce,sequence,sent,generation,ack,aircraft,time,x,y,z,pitch,yaw,roll,world,build,zone,call=string.unpack(format,bytes)
    if magic~="AC8FLY1\0" or version~=3 or size~=M.size or active>1 or nonce<0 or sequence<0 then return nil end
    call=call:gsub("%z+$","")
    if #call>12 or call:find("[^A-Za-z]") then return nil end
    if zone>2 or (active==0 and zone~=0) then return nil end
    for _,value in ipairs({time,x,y,z,pitch,yaw,roll}) do if not finite(value) then return nil end end
    if not world:match("%z+$") then return nil end
    world=world:gsub("%z+$","")
    local prefix="/Game/Maps/Ingame/Mission"
    if world:find("[^ -~]") or (active==1 and (generation==0 or world:sub(1,#prefix)~=prefix)) then return nil end
    return {app=app,active=active==1,nonce=nonce,sequence=sequence,sent_ms=sent,generation=generation,zone=zone,callsign=call,
        ack_generation=ack,aircraft=aircraft,game_time=time,x=x,y=y,z=z,pitch=pitch,yaw=yaw,roll=roll,world=world,build=build}
end
function M.inbox(bytes)
    if #bytes~=M.inbox_size or string.unpack("<I4",bytes,-4)~=M.crc(bytes:sub(1,-5)) then return nil end
    local now,status,localSequence,role,supply,offset=string.unpack("<I8I4I8I4I4",bytes)
    if role>2 or supply>4 or (supply==4 and role~=1) then return nil end
    local packet=M.decode(bytes:sub(offset,-5))
    if not packet then return nil end
    return {now_ms=now,status=status,local_sequence=localSequence,role=role,supply=supply,packet=packet}
end
function M.uiRequest(sequence)
    local bytes=string.pack("<c4I4","ACUI",sequence)
    return bytes..string.pack("<I4",M.crc(bytes))
end
return M
