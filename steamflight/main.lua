-- Steam two-player visual-flight preview. F6 opens the room window; no manual Steam IDs.
local directory=assert(debug.getinfo(1,"S").source:match("^@(.*[/\\])"))
local wire=dofile(directory.."wire.lua")
local coopModule=dofile(directory.."coop.lua")
local sortieModule=dofile(directory.."sortie.lua")
local historyModule=dofile(directory.."history.lua")
local proxyModule=dofile(directory.."proxy.lua")
local root=directory.."../"
local report=assert(io.open(root.."steamflight-"..os.date("%Y%m%d-%H%M%S")..".log","a"))
local bytesLogged=0
local function log(event,message)
    local line=os.date("[%H:%M:%S] ")..event.." "..tostring(message or "").."\n"
    if bytesLogged<1024*1024 then report:write(line);report:flush();bytesLogged=bytesLogged+#line end
    if event~="pose" then print("[AC8SteamFlight] "..event.." "..tostring(message or "").."\n") end
end
local function write(name,bytes)
    local file=assert(io.open(root..name,"wb"));local ok,err=file:write(bytes);file:close();assert(ok,err)
end
local function readInbox()
    local file=io.open(root.."remote.state","rb");if not file then return nil end
    local bytes=file:read(wire.inbox_size+1);file:close()
    return bytes and wire.inbox(bytes) or nil
end
local function valid(object)return object~=nil and object:IsValid()end
local function static(path)local object=StaticFindObject(path);assert(valid(object),path);return object end
local ok,errorMessage=pcall(function()
    write("local.state",wire.encode({}));write("ui.request",wire.uiRequest(0))
    local start,loadError=package.loadlib(directory.."AC8SteamBridge.dll","Ac8SteamStart")
    assert(start,loadError);start()
    local system=static("/Script/Engine.Default__KismetSystemLibrary")
    local gameplay=static("/Script/Engine.Default__GameplayStatics")
    local planeClass=static("/Script/Live.LivePlayerPlane")
    local modeClass=static("/Script/Live.LiveGameMode")
    local proxy=proxyModule.new(log)
    local hud=dofile(directory.."hud.lua").new(system,log)
    local coop=coopModule.new(system,log,wire)
    local sortie=sortieModule.new(gameplay,log,dofile(directory.."hangar.lua"),system)
    local history=historyModule.new(.12,0,0)
    local sequence,generation,fence,uiSequence,frame=0,1,1,0,0
    local saved,flightKey,remoteKey,lastPose,inbox,lastGameTime=nil,nil,nil,nil,nil,nil
    local lastDiscovery,lastLog,lastStatus=0,0,nil
    local nativeTime,nativeChangedAt,lastRemoteSequence=0,0,0
    local failed=false
    local lastCleanup=0
    local lastRole,lastSupply,lastWingCheck,markerError=nil,nil,0,false
    local lastZone=nil
    local function id(object)return object:GetFullName()..":"..tostring(object:GetAddress())end
    local function clearRemote(reason)
        hud:reset()
        proxy:clear(reason);history:reset();remoteKey,lastPose,lastRemoteSequence=nil,nil,0
        coop:reset();lastWingCheck=0
    end
    local function eligible(pawn)
        if not valid(pawn) or not pawn:IsA(planeClass) or pawn:IsActorBeingDestroyed() then return false end
        if not pawn:IsLocallyControlled() or not pawn:IsPlayerControlled() or not pawn:IsAlive() then return false end
        if pawn.bIsReplayMode or pawn.bHidden or not pawn.bEnableMovmentInput then return false end
        local world=pawn:GetWorld()
        return valid(world) and world:GetFullName():find("/Game/Maps/Ingame/Mission",1,true)
            and not valid(world.NetDriver) and valid(world.AuthorityGameMode) and world.AuthorityGameMode:IsA(modeClass)
    end
    local function resolve()
        if not saved then return nil end
        local pawn=system:Conv_SoftObjectReferenceToObject(saved.soft)
        return valid(pawn) and id(pawn)==saved.id and pawn or nil
    end
    local function discover()
        for _,controller in ipairs(FindAllOf("LivePlayerController") or {}) do
            if valid(controller) and not controller:GetFullName():find("Default__",1,true) then
                local pawn=controller.Pawn
                if eligible(pawn) then
                    saved={soft=system:Conv_ObjectToSoftObjectReference(pawn),id=id(pawn)};return pawn
                end
            end
        end
    end
    RegisterKeyBind(Key.F6,function()
        uiSequence=uiSequence+1
        local success,err=pcall(write,"ui.request",wire.uiRequest(uiSequence))
        if not success then log("room_window_error",err) end
    end)
    LoopInGameThreadAfterFrames(1,function()
        if failed then
            if os.time()~=lastCleanup then
                lastCleanup=os.time()
                local cleaned,cleanupError=pcall(clearRemote,"cleanup retry")
                pcall(sortie.reset,sortie,"script stopped")
                if not cleaned then log("cleanup_error",cleanupError) end
            end
            return false
        end
        local success,err=pcall(function()
            frame=frame+1
            local pawn=resolve();local wall=os.time()
            -- A disconnected guest may stay in solo flight indefinitely without
            -- another call to show(). Only revisit our hidden retiring Actor.
            if not remoteKey and wall~=lastCleanup then
                lastCleanup=wall;proxy:finishRetirement()
            end
            if not pawn and wall~=lastDiscovery then lastDiscovery=wall;pawn=discover() end
            local active=pawn and eligible(pawn) or false
            local lobby,pick=sortie:tick(inbox,active,wall)
            if lobby then active=false end
            local zone=0
            if active and lastRole and lastRole~=0 then
                zone=coop:zone(pawn,wall)
                -- In Mission024 movement briefly re-enabled while still in the
                -- hangar. Keep that pose out of the normal flight stream.
                if zone==coopModule.RETURN_SEQUENCE then active=false end
            end
            if zone~=lastZone then
                lastZone=zone
                log("local_return",({[-1]="return_sequence",[0]="unknown","outside","inside"})[zone])
            end
            if not active and flightKey then
                clearRemote("left controllable flight");saved,flightKey=nil,nil;generation=generation+1
                inbox=nil;nativeTime=0;lastGameTime=nil
            end
            local world,aircraft,time,realTime="",0,0,0
            if active then
                world=pawn:GetWorld():GetFullName():match("^World (.+)$")
                assert(world,"world path unavailable")
                aircraft=pawn.PlaneTypeID
                assert(type(aircraft)=="number" and aircraft>=0 and aircraft%1==0,"aircraft ID unavailable")
                time=gameplay:GetTimeSeconds(pawn);realTime=gameplay:GetRealTimeSeconds(pawn)
                local key=id(pawn).."|"..id(pawn:GetWorld()).."|"..aircraft
                if key~=flightKey then
                    clearRemote("new local flight");generation=generation+1;flightKey=key;fence=sequence+1
                    inbox=nil;nativeTime=0;lastGameTime=nil;log("flight",world.." aircraft="..aircraft)
                end
                if lastGameTime and time<lastGameTime then
                    clearRemote("local clock reset");generation=generation+1;fence=sequence+1;inbox=nil;nativeTime=0
                end
                lastGameTime=time
            end
            local advanced=false
            if frame%3==0 then
                sequence=sequence+1
                local packet={active=active,generation=generation,sequence=sequence,world=world,aircraft=aircraft,game_time=time}
                if lobby then packet.world=lobby;packet.aircraft=pick end
                if active then
                    local p,r=pawn:K2_GetActorLocation(),pawn:K2_GetActorRotation()
                    packet.x,packet.y,packet.z=p.X,p.Y,p.Z
                    packet.pitch,packet.yaw,packet.roll=r.pitch or r.Pitch,r.Yaw,r.Roll
                    if inbox and inbox.status==8 and inbox.local_sequence>=fence and realTime-nativeChangedAt<.35 then
                        packet.zone=zone
                    end
                end
                write("local.state",wire.encode(packet))
                local fresh=readInbox()
                if fresh then
                    inbox=fresh
                    if fresh.now_ms~=nativeTime then
                        nativeTime=fresh.now_ms;nativeChangedAt=realTime;advanced=true
                    end
                    if fresh.status~=lastStatus then lastStatus=fresh.status;log("transport_status",fresh.status) end
                    if fresh.role~=lastRole then
                        lastRole=fresh.role;log("room_role",({"solo","host","guest"})[lastRole+1])
                    end
                    if fresh.supply~=lastSupply then
                        lastSupply=fresh.supply
                        log("supply_preview",({"unknown","outside","waiting","together","host_ready"})[lastSupply+1])
                    end
                end
            end
            if not active or not inbox then return end
            local remote=inbox.packet
            if inbox.status~=8 or not remote.active or inbox.local_sequence<fence or realTime-nativeChangedAt>2
                or remote.world~=world or remote.aircraft~=aircraft then
                if remoteKey then clearRemote("peer not ready / mismatched / timed out") end
                return
            end
            local key=tostring(remote.nonce)..":"..remote.generation
            if key~=remoteKey then clearRemote("new peer flight");remoteKey=key end
            if remote.sequence>lastRemoteSequence then
                history:push(remote.sent_ms/1000,remote);lastRemoteSequence=remote.sequence
            end
            local now=nativeTime/1000+math.max(0,realTime-nativeChangedAt)
            local pose=history:at(now) or lastPose
            if not pose then return end
            lastPose=pose
            local actual,actor=proxy:show(pawn,pose)
            if not actual then return end
            local call=remote.callsign~="" and remote.callsign or (inbox.role==1 and "Guest" or "Host")
            local drawn,hudError=pcall(hud.tick,hud,pawn,actor,actual,call,wall)
            if not drawn and not markerError then log("hud_error",hudError);markerError=true end
            if frame%3==0 and inbox.role~=0 then
                if wall>=lastWingCheck+5 then
                    lastWingCheck=wall;coop:wingmen(pawn,wall,inbox.role)
                end
                local markers=coop:markers(pawn,actual,wall,sequence,remote)
                if markers then
                    local written,why=pcall(write,"markers.state",markers)
                    if not written and not markerError then log("marker_write_error",why);markerError=true end
                end
            end
            if wall~=lastLog then
                lastLog=wall
                local distance=math.sqrt((actual.x-pose.x)^2+(actual.y-pose.y)^2+(actual.z-pose.z)^2)
                local function angle(a,b)return math.abs((a-b+180)%360-180)end
                local rotationError=math.max(angle(actual.pitch,pose.pitch),angle(actual.yaw,pose.yaw),angle(actual.roll,pose.roll))
                local here=pawn:K2_GetActorLocation()
                local range=math.sqrt((here.X-actual.x)^2+(here.Y-actual.y)^2+(here.Z-actual.z)^2)/100
                log("pose",string.format("peer_seq=%d position_error=%.6f rotation_error=%.6f range_m=%.0f recent_render=%s",
                    remote.sequence,distance,rotationError,range,proxy:recentRender()))
                assert(distance<1 and rotationError<.1,"remote visual transform readback differs")
            end
            -- Last operation on this tick: unpausing may dispatch engine events.
            if advanced and inbox.role~=0 and inbox.now_ms>=remote.sent_ms
                and inbox.now_ms-remote.sent_ms<350 then
                coop:pauseTick(gameplay,pawn,time,realTime)
            end
        end)
        if not success then
            failed=true;log("error",err)
            pcall(sortie.reset,sortie,"flight error")
            local cleaned,cleanupError=pcall(clearRemote,"error")
            if not cleaned then log("cleanup_error",cleanupError) end
            pcall(write,"local.state",wire.encode({sequence=sequence+1,generation=generation+1}))
        end
        return false
    end)
    log("ready","v0.5.0; F6 toggles the Steam co-op panel; markers and return-zone preview")
end)
if not ok then log("startup_error",errorMessage) end
