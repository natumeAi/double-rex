-- Mission observations and connected-flight pause-menu handling.
local M = {}
-- Local only. Never encode the return sequence as an entry request.
M.RETURN_SEQUENCE = -1
local function valid(o) return o ~= nil and o:IsValid() end
local function inWorld(actor, world)
    return valid(actor) and not actor:GetFullName():find("Default__",1,true)
        and not actor:IsActorBeingDestroyed() and valid(actor:GetWorld())
        and actor:GetWorld():GetAddress()==world:GetAddress()
end

-- Controller output is local screen space. Never put this or AI locations on the network.
local function project(controller, position)
    local screen={}
    if not controller:ProjectWorldLocationToScreen(position,screen,false) then return end
    local x,y=screen.X,screen.Y
    assert(type(x)=="number" and type(y)=="number","screen coordinates unavailable")
    if x>=0 and x<32768 and y>=0 and y<32768 then
        return string.pack("<i4i4",math.floor(x+.5),math.floor(y+.5))
    end
end

-- Match the mission pause root, never a generic "pause" string (cinematics,
-- music player, respawn etc.). Do not change GameMode defaults or UI focus.
local function pauseMenu(pawn)
    for _,ui in ipairs(FindAllOf("UserWidget") or {}) do
        if valid(ui) then
            local name=ui:GetFullName()
            local class=name:match("^%S+")
            if (class=="WBP_InGame_Pause_000_C" or class=="LiveNUIInGamePauseWidget")
                and not name:find("Default__",1,true) and ui:IsInViewport() and ui:IsVisible() then
                local owner=ui:GetOwningPlayerPawn()
                if valid(owner) and owner:GetAddress()==pawn:GetAddress() then return class end
            end
        end
    end
end

function M.new(system,log,wire)
    local cache,warnings={},{}
    local function attempt(label,fn)
        local ok,value=pcall(fn)
        if ok then return value end
        if not warnings[label] then log(label.."_error",value);warnings[label]=true end
    end
    local function each(kind,pawn,now,fn)
        local world=pawn:GetWorld()
        local entry=cache[kind]
        if not entry or now~=entry.time or world:GetAddress()~=entry.world then
            entry={time=now,world=world:GetAddress(),items={}}
            assert(valid(StaticFindObject("/Script/Live."..kind)),kind.." class unavailable")
            for _,actor in ipairs(FindAllOf(kind) or {}) do
                if inWorld(actor,world) then
                    table.insert(entry.items,{soft=system:Conv_ObjectToSoftObjectReference(actor),
                        address=actor:GetAddress(),name=actor:GetFullName()})
                end
            end
            cache[kind]=entry
        end
        for _,saved in ipairs(entry.items) do
            local actor=system:Conv_SoftObjectReferenceToObject(saved.soft)
            if inWorld(actor,world) and actor:GetAddress()==saved.address and actor:GetFullName()==saved.name then
                if fn(actor) then break end
            end
        end
    end
    local self={}
    local scans,nextScan,requestedAt,before,clockAt,lastTime,stalled=0,0
    function self:reset()
        cache={}
        scans,nextScan,requestedAt,before,clockAt,lastTime,stalled=0,0
    end
    function self:pauseTick(gameplay,pawn,time,realTime)
        if warnings.pause_api then return end
        attempt("pause_api",function()
            local paused=gameplay:IsGamePaused(pawn)
            if requestedAt and (time>before or realTime-requestedAt>=1) then
                log("pause_clock",time>before and "advanced" or "still_frozen")
                requestedAt=nil
            end
            if not paused then
                scans,nextScan=0,0
                if time~=lastTime then
                    lastTime,clockAt,stalled=time,realTime,false
                elseif not stalled and realTime-clockAt>=1 then
                    stalled=true
                    log("pause_clock","stalled_without_engine_pause")
                end
                return
            end
            -- Allow time for the menu animation. Bound UI scans and never fight
            -- another system if it keeps the world paused.
            if scans>=3 or realTime<nextScan then return end
            scans=scans+1;nextScan=realTime+.25
            local class=pauseMenu(pawn)
            if not class then
                if scans==3 then log("pause_menu","no_visible_local_menu") end
                return
            end
            scans=3
            if gameplay:SetGamePaused(pawn,false) then
                requestedAt,before=realTime,time
                log("pause_menu","resume_requested "..class)
            else log("pause_menu","rejected "..class) end
        end)
    end
    function self:zone(pawn,now)
        return attempt("return_volume",function()
            local available,inside=false,false
            local returning=false
            each("LiveReturnVolume",pawn,now,function(volume)
                if volume.bEnableCollision~=true then return end
                -- Mission024 never reported a physics overlap, even during return.
                -- Only the current object list counts. Predictions are not arrivals.
                local members=volume.InsideGameObjects
                local count=members:GetArrayNum()
                assert(count>=0 and count<=256,"unexpected return volume count")
                local testing=volume.bTestPlayer
                assert(type(testing)=="boolean","missing return volume flags")
                if testing then available=true end
                for i=1,count do
                    local member=members[i]
                    assert(valid(member),"unresolved return volume member")
                    if member:GetAddress()==pawn:GetAddress() then
                        if testing then inside=true else returning=true end
                        break
                    end
                end
            end)
            if returning then return M.RETURN_SEQUENCE end
            return inside and 2 or (available and 1 or 0)
        end) or 0
    end
    function self:wingmen(pawn,now,role)
        return attempt("wingman",function()
            local count,roles=0,{}
            each("LiveAIWingmanPlane",pawn,now,function(actor)
                if actor:IsAlive() and not actor.bIsAnimationPlane then
                    count=count+1
                    roles[#roles+1]=tostring(actor.RoleCategory).."@"..actor:GetFullName():match("^%S+")
                end
            end)
            table.sort(roles)
            log("wingmen","alive="..count.." policy="..(role==2 and "guest_no_personal_wingmen" or "host_keep")
                .." observed="..table.concat(roles,","))
            return count
        end)
    end
    function self:markers(pawn,pose,_,sequence,peer)
        return attempt("projection",function()
            local controller=pawn:GetController()
            if not valid(controller) then return end
            local hidden=string.pack("<i4i4",-1,-1)
            local point=project(controller,{X=pose.x,Y=pose.y,Z=pose.z}) or hidden
            -- AI already has native ALLY frames. Reserve the old slots for IPC compatibility.
            local bytes=string.pack("<I8I8I4",sequence,peer.nonce,peer.generation)
                ..point..hidden:rep(16)
            return bytes..string.pack("<I4",wire.crc(bytes))
        end)
    end
    return self
end
return M
