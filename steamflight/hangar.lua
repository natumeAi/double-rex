-- All reads run on the game thread. Keep only scalar choices across map changes.
local M={}
local function try(fn)
    local ok,value=pcall(fn)
    if ok then return value end
end
local function valid(o)return o and try(function()return o:IsValid()end)end
local function field(o,key)if o then return try(function()return o[key]end) end end
local function objects(name)return try(function()return FindAllOf(name)end) or {} end
local function number(n,limit)
    if type(n)=="number" and n>0 and n<=limit and n%1==0 then return math.tointeger(n) end
end
local function live(o)
    return valid(o) and not o:GetFullName():find("Default__",1,true)
end
local function unwrap(o)
    return try(function()return o:get()end) or try(function()return o:Get()end) or o
end
local function each(array,fn)
    local count=try(function()return array:GetArrayNum()end)
    if count and count<=256 then
        for i=1,count do try(function()fn(unwrap(array[i]))end) end
    end
end
local function unique(items,read)
    local result
    for _,o in ipairs(items) do
        if live(o) then
            local value=try(function()return read(o)end)
            if value and result and value~=result then return nil end
            result=value or result
        end
    end
    return result
end
local function belongs(o,pc)
    local owner=try(function()return o:GetOwningPlayer()end)
    if valid(owner) then return owner:GetAddress()==pc:GetAddress() end
    local w=try(function()return o:GetWorld()end)
    return valid(w) and w:GetAddress()==pc:GetWorld():GetAddress()
end
local function shown(ui,pc)
    -- Native menus are children of the menu manager's canvas. IsInViewport()
    -- only applies to a top-level UUserWidget, not a canvas or nested widget.
    if not live(ui) or not belongs(ui,pc) then return false end
    for _=1,16 do
        if not ui:IsVisible() then return false end
        local parent=try(function()return ui:GetParent()end)
        if not valid(parent) then return true end
        ui=parent
    end
    return false
end
local function visible(kind,pc)
    for _,ui in ipairs(objects(kind)) do
        if try(function()return shown(ui,pc)end) then return ui end
    end
end
local function top(stack)
    local menus=stack.StackMenus
    local count=menus:GetArrayNum()
    if count>0 and count<=64 then return unwrap(menus[count].Menu) end
    if count==0 then return stack.RootMenu end
end
local function subsystem(pc)
    return try(function()
        local lib=StaticFindObject("/Script/Engine.Default__SubsystemBlueprintLibrary")
        local kind=StaticFindObject("/Script/Live.LiveMenuManager")
        if valid(lib) and valid(kind) then return lib:GetWorldSubsystem(pc,kind) end
    end)
end
local function menuPage(ui)
    local name=ui:GetFullName():match("^%S+"):lower():gsub("_","")
    for _,key in ipairs({"Sortie","Standby","Top"}) do
        if name:find("hangar"..key:lower(),1,true) or try(function()
            local class=StaticFindObject("/Script/Live.LiveMenuHangar"..key.."Widget")
            return valid(class) and ui:IsA(class)
        end) then return key:lower() end
    end
    return name
end
function M.currentPage(pc)
    local item=try(function()return top(subsystem(pc).MenuStack)end)
    if live(item) then return menuPage(item),item end
end
function M.page(pc,w)
    local page,current=M.currentPage(pc)
    if page then return page,current end
    for _,manager in ipairs(objects("LiveMenuManager")) do
        local ui=try(function()
            if not live(manager) then return end
            local world=try(function()return manager:GetWorld()end)
            if valid(world) and world:GetAddress()~=w:GetAddress() then return end
            local item=top(manager.MenuStack)
            if live(item) and (valid(world) or belongs(item,pc)) then return item end
        end)
        if ui then return menuPage(ui),ui end
    end
    local sortie=visible("LiveMenuHangarSortieWidget",pc)
    local standby=visible("LiveMenuHangarStandbyWidget",pc)
    if sortie and not standby then return "sortie",sortie end
    if standby and not sortie then return "standby",standby end
    return "-"
end
function M.context()
    for _,pc in ipairs(objects("LivePlayerController")) do
        if live(pc) and not pc:IsActorBeingDestroyed() then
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
local function pick(obj,keys,limit)
    for _,key in ipairs(keys) do
        local n=number(field(obj,key),limit)
        if n then return n end
    end
end
local function mission(obj)return pick(obj,{"MissionID","MissionNum","CurrentMissionID"},9999)end
function M.plane(obj)return pick(obj,{"PlaneTypeID","PlaneID","AircraftID"},9999999)end

-- A rendered campaign number is one less than the stock map ID. Convert
-- once, at the text boundary. Never treat PL_Hangar003 as Mission003.
local function caption(block,allowDigits)
    local label=block:GetText():ToString():upper():gsub("%s+","")
    if label=="PROLOGUE" or label=="序章" then return 1 end
    local digits=label:match("^MISSION(%d%d?)$") or label:match("^任务(%d%d?)$") or
        (allowDigits and label:match("^(%d%d?)$"))
    local n=number(tonumber(digits),30)
    if n then return n+1 end
end
local function assetPath(ref)
    local path=try(function()return ref.AssetPath.PackageName:ToString()end) or
        try(function()
            local lib=StaticFindObject("/Script/Engine.Default__KismetSystemLibrary")
            return lib:Conv_SoftObjectReferenceToString(ref):ToString()
        end)
    if path and path:sub(1,1)=="/" then return path:match("^[^.]+") end
end
-- Some hangars do not repeat the mission number. Match only a unique
-- scenario sublevel of the selected mission, never a shared hangar level.
local function scenario(instance,w,data)
    local loaded={}
    each(field(data,"ScenarioSubLevelList"),function(ref)
        local path=assetPath(ref)
        if path then loaded[path]=true end
    end)
    each(field(w,"StreamingLevels"),function(level)
        if valid(level) and level:IsLevelVisible() then
            loaded[level:GetWorldAssetPackageFName():ToString()]=true
        end
    end)
    if not next(loaded) then return end
    local matches={}
    instance.InformationManager_.MissionDataMap_:ForEach(function(key,value)
        local row=unwrap(value)
        local id=number(unwrap(key),31)
        if not id then return end
        local map=assetPath(field(row,"MapReference"))
        if map then id=number(tonumber(map:match("/Mission(%d+)/")),31) end
        if not id then return end
        local function compare(ref)
            local path=assetPath(ref)
            if path and loaded[path] then
                if not matches[path] then matches[path]=id
                elseif matches[path]~=id then matches[path]=0 end
            end
        end
        each(field(row,"HangarSubLevelList"),compare)
        each(field(row,"HangarSubLevelForSelectAllAircraftList"),compare)
    end)
    local found
    for _,id in pairs(matches) do
        if id>0 then
            if found and found~=id then return end
            found=id
        end
    end
    return found
end
function M.readMission(pc,w,gameplay,ui)
    local instance=try(function()return gameplay:GetGameInstance(pc)end)
    local config=field(instance,"MissionConfig")
    local manager=field(instance,"HangarManager_")
    local m=mission(config) or mission(manager) or mission(ui) or mission(w.AuthorityGameMode)
    if m then return m,"selection" end
    m=try(function()
        local title=subsystem(pc).MissionTitlePlayer.TitleWidget
        if live(title) then return caption(title.MissionNumberTextBlock,true) end
    end)
    if m then return m,"mission-title" end
    m=unique(objects("LiveMissionTitleSimple"),function(title)
        if shown(title,pc) then return caption(title.MissionNumberTextBlock,true) end
    end)
    if m then return m,"title" end
    m=unique(objects("TextBlock"),function(block)
        local name=block:GetFullName():lower()
        if not (name:find("mission") or name:find("hangar") or name:find("briefing")) then return end
        if shown(block,pc) then
            return caption(block,name:find("missionnumber") or name:find("missionno"))
        end
    end)
    if m then return m,"caption" end
    local data=field(w.AuthorityGameMode,"HangarLevelData")
    local function fromPath(o)
        local path=o:GetFullName()
        return number(tonumber(path:match("[Mm]ission(%d+)[/_.]") or path:match("[/_]M[Ss](%d+)[/_.]")),31)
    end
    m=try(function()return fromPath(data)end)
    if m then return m,"level-data" end
    local found,conflict
    each(field(w,"StreamingLevels"),function(level)
        if not valid(level) or not level:IsLevelVisible() then return end
        local id=fromPath(level:GetLoadedLevel())
        if id and found and id~=found then conflict=true end
        found=id or found
    end)
    if found and not conflict then return found,"sublevel" end
    m=try(function()return scenario(instance,w,data)end)
    if m then return m,"scenario" end
    m=unique(objects("LiveMenuBackGroundChildWorldMapWidget"),function(map)
        if belongs(map,pc) then return number(map.PreMissionID,31) end
    end)
    if m then return m,"world-map" end
    m=unique(objects("LiveMenuMissionTitleWidget"),function(menu)
        if belongs(menu,pc) then
            local value=menu.NextMissionID:ToString()
            return number(tonumber(value:match("^[Mm]ission_?(%d+)$") or value),31)
        end
    end)
    if m then return m,"next-mission" end
end
local function groupPlane(group)
    if not live(group) then return end
    local id=number(try(function()return group:GetPlaneID()end),9999999)
    if id then return id end
    local plane=unwrap(group.HangarAircraft)
    if not live(plane) then return end
    local mesh=try(function()return plane.PlaneBodyMesh.SkeletalMesh:GetFullName()end) or ""
    local asset=mesh:match("PP(%d%d%d%d)_") or plane:GetFullName():match("PP(%d%d%d%d)_")
    if asset then return number(tonumber(asset)*1000+10,9999999) end
end
function M.readPlane(pc,w,gameplay,ui)
    -- Slot 1 in the Lua TArray is the first (player) display group. The
    -- following slots belong to wingmen, even while editing a wingman's loadout.
    local id=try(function()
        local slots=w.AuthorityGameMode.GroupSlotList
        if slots:GetArrayNum()>0 then return groupPlane(unwrap(slots[1].GroupActor)) end
    end)
    if id then return id,"player-slot" end
    id=unique(objects("LiveHangarDisplayGroup"),function(group)
        if group.GroupIndex==0 and group:GetWorld():GetAddress()==w:GetAddress() then return groupPlane(group) end
    end)
    if id then return id,"group-0" end
    local instance=try(function()return gameplay:GetGameInstance(pc)end)
    local manager=field(instance,"HangarManager_")
    id=M.plane(field(manager,"PlayerPlane")) or M.plane(field(field(instance,"MissionConfig"),"PlayerPlane"))
        or M.plane(field(ui,"AircraftSetting")) or M.plane(ui) or M.plane(manager)
    if id then return id,"selection" end
end
-- Only report type and count information for incomplete snapshots. Never
-- log player names, paths containing account details or arbitrary UI text.
function M.describe(pc,w)
    local manager=subsystem(pc)
    local function count(array)return try(function()return array:GetArrayNum()end) or "-" end
    local mode=w.AuthorityGameMode
    local info={
        "stack="..count(field(field(manager,"MenuStack"),"StackMenus")),
        "slots="..count(field(mode,"GroupSlotList")),
        "scenario="..count(field(field(mode,"HangarLevelData"),"ScenarioSubLevelList")),
        "streaming="..count(field(w,"StreamingLevels")),
    }
    for _,name in ipairs({"LiveMenuHangarStandbyWidget","LiveMenuHangarSortieWidget",
        "LiveMissionTitleSimple","LiveMenuBackGroundChildWorldMapWidget","LiveHangarDisplayGroup"}) do
        info[#info+1]=name.."="..#objects(name)
    end
    return table.concat(info," ")
end
return M
