-- The hangar and loaded-world barriers share one round ticket. Only an
-- observed local SORTIE transition may create a ready ticket.
local M={}
local function decode(inbox)
    local p=inbox.packet
    if not p or p.active or not p.nonce or p.nonce==0 or inbox.now_ms<p.sent_ms
        or inbox.now_ms-p.sent_ms>1000 then return end
    local phase,m,t,e=p.world:match("^AC8H1:([HSCLG]):(%d+):(%d+):(%d+)$")
    if not phase or #m>4 or #t>10 or #e>10 or tonumber(t)==0 then return end
    return {phase=phase,mission=tonumber(m),ticket=tonumber(t),echo=tonumber(e),aircraft=p.aircraft}
end
local function compatible(a,b)
    return a.mission>0 and a.mission==b.mission and a.aircraft>0 and a.aircraft==b.aircraft
end
local function try(fn)
    local ok,v=pcall(fn)
    if ok then return v end
end
local function sequence(w)
    return try(function()
        local actor=w.AuthorityGameMode.SequenceOperator.LevelSequenceActor
        if actor:IsValid() then
            local player=actor.SequencePlayer
            if player:IsValid() then return player end
        end
    end)
end
function M.new(gameplay,log,hangar,system)
    local self={}
    local state,held,frozen,lastPage,hangarWorld
    local lastAt,lastWall,lastSelection,lastBriefing=0,0,0,0
    local briefing,source,previous,solo,controllerRef
    local lastInfo,infoAt=nil,0
    local function release(reason)
        if not held and not frozen then return true end
        local pc,w=hangar.context()
        if not pc then return false end
        if held==w:GetAddress() and gameplay:IsGamePaused(pc) and not gameplay:SetGamePaused(pc,false) then
            log("sortie_release_failed",reason);return false
        end
        if frozen and frozen.world==w:GetAddress() then
            local player=sequence(w)
            if player and player:GetAddress()==frozen.id and player:IsPaused() then player:Play() end
        end
        held,frozen=nil,nil
        log("sortie_release",reason);return true
    end
    function self:reset(reason)
        if not release(reason) then return false end
        state,previous,hangarWorld,lastPage,lastSelection,controllerRef=nil,nil,nil,nil,0,nil
        lastInfo,infoAt=nil,0
        return true
    end
    local function phase(p)
        state.phase=p;state.since=nil
        log("sortie_stage",p.." mission="..state.mission.." aircraft="..state.aircraft)
    end
    local function stage(p,m,a)
        state={mission=m or 0,aircraft=a or 0,ticket=math.random(1,2147483647),echo=0}
        phase(p)
    end
    local function hold(pc,w,kind)
        -- A cinematic may use real time even while the world clock is paused.
        -- Only resume the exact hangar player that we paused ourselves.
        if kind=="hangar" and not frozen then
            local player=sequence(w)
            if player and try(function()return player:IsPlaying()end) then
                local id=player:GetAddress()
                if try(function()player:Pause();return player:IsPaused()end) then
                    frozen={world=w:GetAddress(),id=id};log("sortie_sequence","paused")
                end
            end
        end
        if gameplay:IsGamePaused(pc) then return end
        if state.retryAt and lastAt<state.retryAt then return end
        state.retryAt=lastAt+250
        if gameplay:SetGamePaused(pc,true) then
            held=w:GetAddress();log("sortie_hold",state.phase)
        elseif not state.rejected then
            state.rejected=true;log("sortie_hold_failed",state.phase)
        end
    end
    local function observe(pc,w,now)
        if not state or hangarWorld~=w:GetAddress() or state.phase=="L" or state.phase=="G" then
            stage("H",briefing);hangarWorld=w:GetAddress();lastSelection=0;lastPage=nil
            controllerRef=try(function()return system:Conv_ObjectToSoftObjectReference(pc)end)
        end
        local page,ui=hangar.page(pc,w)
        local changed=page~=lastPage
        if changed then
            lastPage=page;log("hangar_page",page)
        end
        if state.released then return end
        local justPressed=not solo and page=="sortie" and state.phase=="H"
        if justPressed then
            stage("S",state.mission,state.aircraft)
            hold(pc,w,"hangar")
        elseif (page=="standby" or page=="top") and state.phase~="H" then
            if not release("back to standby") then return end
            stage("H",state.mission,state.aircraft)
        end
        if not changed and lastSelection~=0 and now-lastSelection<400 then return end
        lastSelection=now
        local m,ms=hangar.readMission(pc,w,gameplay,ui)
        local a,as=hangar.readPlane(pc,w,gameplay,ui)
        if briefing and (not m or ms=="world-map" or ms=="next-mission") then m,ms=briefing,source end
        if state.phase~="H" then
            m=m or state.mission;a=a or state.aircraft
        end
        m,a=m or 0,a or 0
        if (m==0 or a==0 or page=="-") and now>=infoAt then
            infoAt=now+3000
            local info=try(function()return hangar.describe(pc,w)end)
            if info and info~=lastInfo then log("hangar_sources",info);lastInfo=info end
        end
        if m~=state.mission or a~=state.aircraft then
            log("hangar_selection","mission="..m.." via="..(ms or "-").." aircraft="..a.." via="..(as or "-"))
            local p=state.phase
            if not justPressed and p~="H" and ((state.mission>0 and m~=state.mission) or (state.aircraft>0 and a~=state.aircraft)) then p="X" end
            stage(p,m,a)
        end
    end
    local function step(inbox,active,now)
        local offline=inbox.role==0 or inbox.status==9 or inbox.status==11
        if offline~=solo or (state and state.departed and now-state.departed>=1200) then
            if not self:reset(offline and "left room" or "new session") then return end
            solo=offline
        end
        if state and state.departed then return end
        if active and not state then return end
        local pc,w,kind,id=hangar.context()
        if not pc then return end -- preserve the current round across TransitionMap
        if held and held~=w:GetAddress() then held=nil end
        if frozen and frozen.world~=w:GetAddress() then frozen=nil end
        if kind=="menu" then
            if state then self:reset("menu") end
            if not w:GetFullName():find("/Briefing/",1,true) then
                briefing,source,lastBriefing=nil,nil,0
            elseif now-lastBriefing>=350 then
                lastBriefing=now
                local m,ms=hangar.readMission(pc,w,gameplay)
                if m and m~=briefing then
                    briefing,source=m,ms;log("briefing_selection",m.." via="..ms)
                end
            end
            return
        end
        if kind=="hangar" then
            observe(pc,w,now)
            if solo or state.phase=="H" or state.released then return end
        elseif kind=="mission" then
            briefing,source=nil,nil
            if solo or not state or not id then self:reset("no shared sortie");return end
            local actual=hangar.plane(pc.Pawn)
            if state.phase~="X" and (not state.released or state.mission~=id or (actual and actual~=state.aircraft)) then
                log("sortie_bypass","unconfirmed or mismatched map "..id)
                stage("X",id,actual or state.aircraft)
            elseif state.phase=="C" then
                phase("L");state.retryAt=nil
            end
        end
        hold(pc,w,kind)
        if state.phase=="X" then return end
        local peer=inbox.status==0 and decode(inbox) or nil
        local packet=inbox.packet
        if not peer or peer.phase=="H" or not compatible(state,peer) then
            state.since=nil
            if state.phase=="G" and packet and packet.nonce==state.partner
                and tonumber(packet.world:match("^/Game/Maps/Ingame/Mission(%d+)/"))==state.mission
                and packet.aircraft==state.aircraft and now>=packet.sent_ms and now-packet.sent_ms<=1000 then
                self:reset("partner flying")
            elseif state.phase=="S" or state.phase=="C" then
                if state.phase=="C" then phase("S") end
                state.echo=0;state.partner=nil
            end
            return
        end
        if state.phase=="S" then
            if peer.phase~="S" and peer.phase~="C" then return end
            if state.echo~=peer.ticket or state.partner~=packet.nonce then
                state.echo=peer.ticket;state.partner=packet.nonce;state.since=nil
            end
        elseif state.echo~=peer.ticket or state.partner~=packet.nonce then
            if state.phase=="C" then phase("S");state.echo=0 end
            state.since=nil;return
        end
        if peer.echo~=state.ticket then state.since=nil;return end
        if state.ackAt==packet.sent_ms then return end
        state.ackAt=packet.sent_ms
        if state.phase=="S" then
            phase("C") -- both actual button presses, each echoed in this round
        elseif state.phase=="C" then
            if peer.phase=="S" then state.since=nil;return end
            state.since=state.since or now
            if now-state.since>=300 and release("both selected SORTIE") then
                state.released=true;log("sortie_authorized","hangar")
            end
        elseif peer.phase=="L" or peer.phase=="G" then
            if state.phase=="L" then phase("G") end
            if peer.phase=="G" then
                state.since=state.since or now
                if now-state.since>=600 and release("both loaded") then state.departed=now end
            end
        end
    end
    function self:tick(inbox,active,wall)
        if not inbox then return end
        local now=inbox.now_ms
        -- Catch a short-lived native Sortie page on the first engine frame,
        -- even between two 20 Hz bridge samples. Never cache a UObject wrapper.
        local pressed=not solo and controllerRef and state and state.phase=="H" and try(function()
            local pc=system:Conv_SoftObjectReferenceToObject(controllerRef)
            return pc:IsValid() and pc:GetWorld():GetAddress()==hangarWorld and hangar.currentPage(pc)=="sortie"
        end)
        if pressed or (now~=lastAt and (now-lastAt>=50 or now<lastAt)) then
            lastAt=now;lastWall=wall
            local ok,err=pcall(step,inbox,active,now)
            if not ok then
                if not previous then log("sortie_error",err);previous=true end
                if state then state.since=nil;state.echo=0 end
            end
        elseif wall-lastWall>3 and (held or frozen) then self:reset("bridge stopped") end
        if not state then return end
        return string.format("AC8H1:%s:%d:%d:%d",state.phase,state.mission,state.ticket,state.echo),state.aircraft
    end
    return self
end
return M
