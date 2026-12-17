-- Two rendezvous points: the game's sortie page, then the loaded mission.
-- Only an inactive packet carries AC8H1:phase:mission:ticket:echo. No replicated UI actions.
local M={}
local function try(fn)
    local ok,value=pcall(fn)
    if ok then return value end
end
local function valid(o)return o~=nil and o:IsValid()end
local function objects(name)return try(function()return FindAllOf(name)end) or {} end
local function number(n,limit)
    if type(n)=="number" and n>0 and n<=limit and n%1==0 then return math.tointeger(n) end
end
local function field(obj,key)
    if obj then return try(function()return obj[key]end) end
end
local function pick(obj,keys,limit)
    for _,key in ipairs(keys) do
        local n=number(field(obj,key),limit)
        if n then return n end
    end
end
local function unique(items,read)
    local result
    for _,obj in ipairs(items) do
        if valid(obj) and not obj:GetFullName():find("Default__",1,true) then
            local n=try(function()return read(obj)end)
            if n and result and n~=result then return nil end
            result=n or result
        end
    end
    return result
end
local function visible(kind,controller)
    for _,ui in ipairs(objects(kind)) do
        if try(function()
            if not valid(ui) or not ui:IsVisible() or ui:GetFullName():find("Default__",1,true) then return false end
            local owner=ui:GetOwningPlayer()
            if not valid(owner) or owner:GetAddress()~=controller:GetAddress() then return false end
            local node=ui
            for _=1,12 do
                if not valid(node) or not node:IsVisible() then return false end
                if node:IsInViewport() then return true end
                node=node:GetParent()
            end
        end) then return ui end
    end
end
local function context()
    for _,pc in ipairs(objects("LivePlayerController")) do
        if valid(pc) and not pc:GetFullName():find("Default__",1,true) and not pc:IsActorBeingDestroyed() then
            local w=pc:GetWorld()
            if valid(w) and not valid(w.NetDriver) then
                local path=w:GetFullName()
                if path:find("/Game/Maps/Hangar/PL_Hangar",1,true) then return pc,w,"hangar" end
                local m=path:match("/Game/Maps/Ingame/Mission(%d+)/")
                if m then return pc,w,"mission",number(tonumber(m),9999) end
                if path:find("/Game/Maps/Menu/",1,true) then return pc,w,"menu" end
            end
        end
    end
end
local function mission(obj)return pick(obj,{"MissionID","MissionNum","CurrentMissionID"},9999)end
local function plane(obj)return pick(obj,{"PlaneTypeID","PlaneID","AircraftID"},9999999)end
-- Record only relevant reflected member names, never widget text or account details.
-- This lets a real hangar run identify missing bindings without a second probe mod.
local function bindings(log)
    local seen={}
    return function(obj)
        try(function()
            if not valid(obj) then return end
            local class=obj:GetClass()
            for _=1,4 do
                if not valid(class) then return end
                local key=class:GetFullName():match("([^./ ]+)$")
                if not key or seen[key] then return end
                seen[key]=true
                local fields={}
                local function collect(item)
                    local name=item:GetFullName():match(":([%w_]+)$")
                    if not name then return end
                    local lower=name:lower()
                    for _,part in ipairs({"mission","plane","aircraft","sortie","hangar","standby","travel","confirm"}) do
                        if lower:find(part,1,true) then fields[#fields+1]=name;break end
                    end
                    if #fields>=48 then return true end
                end
                class:ForEachProperty(collect)
                class:ForEachFunction(collect)
                log("hangar_bindings",key.." "..table.concat(fields,","))
                class=class:GetSuperStruct()
            end
        end)
    end
end
local function selection(pc,w,gameplay,ui,inspect)
    local instance=try(function()return gameplay:GetGameInstance(pc)end)
    local manager=field(instance,"HangarManager_")
    local config=field(instance,"MissionConfig")
    inspect(instance);inspect(manager);inspect(config);inspect(w.AuthorityGameMode);inspect(ui)
    inspect(field(instance,"MapChangeManager_"))
    local m=mission(config) or mission(manager) or mission(ui) or mission(w.AuthorityGameMode)
        or unique(objects("LiveCampaignMissionConfig"),function(obj)inspect(obj);return mission(obj)end)
    if not m then
        m=unique(objects("TextBlock"),function(block)
            local name=block:GetFullName()
            if (name:find("MissionNumberTextBlock",1,true) or name:find("LabelMissionNumber",1,true))
                and block:IsVisible() and block:GetOwningPlayer():GetAddress()==pc:GetAddress() then
                local value=block:GetText():ToString():upper():gsub("%s+","")
                return number(tonumber(value:match("^MISSION(%d+)$") or value:match("^(%d+)$")),9999)
            end
        end)
    end
    local a=plane(field(manager,"PlayerPlane")) or plane(field(config,"PlayerPlane"))
        or plane(field(ui,"AircraftSetting")) or plane(ui) or plane(manager)
    if not a then
        a=unique(objects("LiveHangarPlayerPlane"),function(actor)
            inspect(actor)
            if actor:GetWorld():GetAddress()~=w:GetAddress() or actor.bHidden or actor.bIsPlaneVisible==false then return end
            local id=plane(actor)
            if not id and valid(StaticFindObject("/Script/Live.LiveHangarPlayerPlane:GetPlaneID")) then
                id=number(actor:GetPlaneID(),9999999)
            end
            return id
        end)
    end
    return m or 0,a or 0
end

local function decode(inbox)
    local p=inbox.packet
    if not p or p.active or not p.nonce or p.nonce==0 or inbox.now_ms<p.sent_ms
        or inbox.now_ms-p.sent_ms>1000 then return end
    local phase,m,t,e=p.world:match("^AC8H1:([HSLG]):(%d+):(%d+):(%d+)$")
    if not phase or #m>4 or #t>10 or #e>10 or tonumber(t)==0 then return end
    return {phase=phase,mission=tonumber(m),ticket=tonumber(t),echo=tonumber(e),aircraft=p.aircraft}
end
local function compatible(a,b)
    return a.mission>0 and a.mission==b.mission
        and (a.aircraft==0 or b.aircraft==0 or a.aircraft==b.aircraft)
end
function M.new(gameplay,log)
    local self={}
    local state,held,previous,lastAt,lastWall,lastSelection=nil,nil,nil,0,0,0
    local inspect=bindings(log)
    local hangarWorld,lastPage
    local function release(reason)
        if not held then return true end
        local pc,w=context()
        if pc and w:GetAddress()==held then
            if gameplay:IsGamePaused(pc) and not gameplay:SetGamePaused(pc,false) then
                log("sortie_release_failed",reason);return false
            end
        elseif not pc then return false end
        held=nil;log("sortie_release",reason);return true
    end
    function self:reset(reason)
        if release(reason) then state=nil;previous=nil;hangarWorld=nil;lastPage=nil;lastSelection=0 end
    end
    local function stage(phase,m,a)
        state={phase=phase,mission=m or 0,aircraft=a or 0,ticket=math.random(1,2147483647),echo=0}
        log("sortie_stage",phase.." mission="..state.mission.." aircraft="..state.aircraft)
    end
    local function hold(pc,w)
        if held==w:GetAddress() and gameplay:IsGamePaused(pc) then return end
        if gameplay:IsGamePaused(pc) then return end -- never take ownership of an existing pause
        if state.retryAt and lastAt<state.retryAt then return end
        state.retryAt=lastAt+500
        if gameplay:SetGamePaused(pc,true) then
            held=w:GetAddress();log("sortie_hold",state.phase)
        elseif not state.rejected then
            state.rejected=true;log("sortie_hold_failed",state.phase)
        end
    end
    local function step(inbox,active,now)
        if inbox.role==0 or inbox.status==9 or inbox.status==11 then self:reset("left room");return end
        local paired=inbox.status~=1
        if state and state.departed then
            if now-state.departed>=1200 or not paired then self:reset("sortie complete") end
            return
        end
        if not paired and state and state.phase~="H" then
            state.echo=0;state.since=nil;state.partner=nil
        end
        if active and not state then return end
        local pc,w,kind,id=context()
        if not pc then return end -- preserve the ready ticket across TransitionMap
        if held and held~=w:GetAddress() then held=nil end
        if kind=="menu" then self:reset("menu");return end
        if kind=="hangar" then
            if not state or hangarWorld~=w:GetAddress() or state.phase=="L" or state.phase=="G" then
                stage("H");hangarWorld=w:GetAddress();lastSelection=0
            end
            local standby=visible("LiveMenuHangarStandbyWidget",pc)
            local sortie=visible("LiveMenuHangarSortieWidget",pc)
            local page=(standby and "standby" or "-").."/"..(sortie and "sortie" or "-")
            if page~=lastPage then
                lastPage=page;log("hangar_page",page);inspect(standby);inspect(sortie)
            end
            if state.phase=="H" then
                if lastSelection==0 or now-lastSelection>=500 or (sortie and state.standby) then
                    lastSelection=now
                    local m,a=selection(pc,w,gameplay,standby or sortie,inspect)
                    local seen=state.standby
                    if seen and sortie and not standby then
                        if m==0 then m=state.mission end
                        if a==0 then a=state.aircraft end
                    end
                    if m~=state.mission or a~=state.aircraft then stage("H",m,a);state.standby=seen end
                end
                if standby and not sortie then state.standby=true end
                if not state.standby or standby or not sortie then return end
                stage("S",state.mission,state.aircraft)
            elseif standby and not sortie then
                if release("back to standby") then stage("H") end
                return
            end
        elseif kind=="mission" then
            if not state or not id then self:reset("no shared sortie");return end
            if state.phase=="X" then hold(pc,w);return end
            if (state.phase~="L" and state.phase~="G") or state.mission~=id then
                stage("L",id,plane(pc.Pawn) or state.aircraft)
            end
        end
        if not state or state.phase=="H" or state.released then return end
        hold(pc,w)
        if not paired then return end
        if state.phase=="X" then return end
        if state.phase=="S" and now-lastSelection>=500 then
            lastSelection=now
            local m,a=selection(pc,w,gameplay,visible("LiveMenuHangarSortieWidget",pc),inspect)
            if (m>0 and state.mission>0 and m~=state.mission)
                or (a>0 and state.aircraft>0 and a~=state.aircraft) then
                -- A new selection must have its own press. Never carry the old one over.
                stage("X",m,a);return
            elseif (m>0 and state.mission==0) or (a>0 and state.aircraft==0) then
                stage("S",m>0 and m or state.mission,a>0 and a or state.aircraft)
            end
        end
        local peer=decode(inbox)
        if not peer or peer.phase=="H" or not compatible(state,peer) then
            state.echo=0;state.since=nil
            -- A partner can finish its short release grace period before we do.
            if state.phase=="G" and inbox.packet and inbox.packet.nonce==state.partner
                and tonumber(inbox.packet.world:match("^/Game/Maps/Ingame/Mission(%d+)/"))==state.mission
                and inbox.now_ms>=inbox.packet.sent_ms and inbox.now_ms-inbox.packet.sent_ms<=1000 then
                self:reset("partner flying")
            elseif state.phase=="G" then state.phase="L" end
            return
        end
        if state.echo~=peer.ticket or state.partner~=inbox.packet.nonce then
            state.echo=peer.ticket;state.partner=inbox.packet.nonce;state.since=nil
        end
        if peer.echo~=state.ticket then state.since=nil;return end
        -- A single cached acknowledgment cannot run down either countdown.
        if state.ackAt==inbox.packet.sent_ms then return end
        state.ackAt=inbox.packet.sent_ms
        if state.phase=="S" then
            state.since=state.since or now
            if now-state.since>=400 and release("both selected SORTIE") then state.released=true end
        elseif peer.phase=="L" or peer.phase=="G" then
            if state.phase=="L" then
                state.phase="G";log("sortie_stage","G mission="..state.mission)
            end
            if peer.phase=="G" then
                state.since=state.since or now
                if now-state.since>=600 and release("both loaded") then
                    -- A slower tick must still see the final matching echo, even
                    -- if this side immediately enters a non-controllable cutscene.
                    state.departed=now
                end
            end
        end
    end
    function self:tick(inbox,active,wall)
        if not inbox then return end
        local now=inbox.now_ms
        if now~=lastAt and (now-lastAt>=100 or now<lastAt) then
            lastAt=now;lastWall=wall
            local ok,err=pcall(step,inbox,active,now)
            if not ok then
                if not previous then log("sortie_error",err);previous=true end
                if state then state.since=nil;state.echo=0 end
            end
        elseif wall-lastWall>3 and held then self:reset("bridge stopped") end
        if not state then return end
        return string.format("AC8H1:%s:%d:%d:%d",state.phase,state.mission,state.ticket,state.echo),state.aircraft
    end
    return self
end
return M
