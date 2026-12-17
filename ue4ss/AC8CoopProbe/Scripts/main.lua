-- AC8 adaptation reconnaissance: reflected metadata and local telemetry only.
-- No actor writes, spawning, hooks on gameplay functions, or network operations.
local PREFIX = "[AC8CoopProbe] "
local source = debug.getinfo(1, "S").source
local directory = assert(source:match("^@(.*[/\\])"), "Cannot resolve mod directory")
local path = directory .. "../probe-" .. os.date("%Y%m%d-%H%M%S") .. ".jsonl"
local output = assert(io.open(path, "a"))
local stopped, bytes, samples, lastTick = false, 0, 0, 0
local MAX_BYTES, MAX_SAMPLES = 8 * 1024 * 1024, 600
local polls, lastContext, wasFlying = 0, nil, false
local classes, classCount, errors = {}, 0, {}

local function quote(value)
    return '"' .. value:gsub('[%z\1-\31\\"]', function(character)
        return string.format("\\u%04x", string.byte(character))
    end) .. '"'
end

local function stop(reason)
    if stopped then return end
    stopped = true
    output:flush()
    output:close()
    print(PREFIX .. "Stopped: " .. reason .. "; report: " .. path .. "\n")
end

local function emit(event, fields)
    if stopped then return end
    local parts = { '"event":' .. quote(event), '"wall_time":' .. tostring(os.time()) }
    for key, value in pairs(fields or {}) do
        local kind = type(value)
        local encoded
        if kind == "string" then encoded = quote(value)
        elseif kind == "boolean" then encoded = tostring(value)
        elseif kind == "number" and value == value and math.abs(value) < math.huge then
            encoded = string.format("%.17g", value)
        else encoded = "null" end
        parts[#parts + 1] = quote(key) .. ":" .. encoded
    end
    local line = "{" .. table.concat(parts, ",") .. "}\n"
    if bytes + #line > MAX_BYTES then stop("report size limit"); return end
    local ok, err = output:write(line)
    if not ok then stop("write error: " .. tostring(err)); return end
    bytes = bytes + #line
end

local function read(label, callback)
    local ok, value = pcall(callback)
    if ok then return value end
    if not errors[label] then
        errors[label] = true
        emit("read_error", { field = label, message = tostring(value) })
    end
    return nil
end

local function valid(object)
    return object ~= nil and object:IsValid()
end

local function name(object)
    return valid(object) and object:GetFullName() or "<none>"
end

local function schema(class)
    for _ = 1, 12 do
        if not valid(class) or stopped then return end
        local className = class:GetFullName()
        if classes[className] or classCount >= 96 then return end
        classes[className], classCount = true, classCount + 1
        local parent = class:GetSuperStruct()
        emit("class", { name = className, parent = name(parent) })
        for _, memberType in ipairs({ "property", "function" }) do
            local total = read(className .. ":" .. memberType, function()
                local count = 0
                local function member(value)
                    count = count + 1
                    emit(memberType, { owner = className, name = value:GetFullName() })
                    if count >= 512 then
                        emit("schema_truncated", { owner = className, kind = memberType })
                    end
                    -- UE4SS e3ba1016 consumes a boolean return twice on false.
                    -- Return nil to continue; only true is safe for an early stop.
                    if stopped or count >= 512 then return true end
                end
                if memberType == "property" then class:ForEachProperty(member)
                else class:ForEachFunction(member) end
                return count
            end)
            emit("schema_summary", { owner = className, kind = memberType,
                count = total, complete = total ~= nil and total < 512 and not stopped })
        end
        class = parent
    end
end

-- These are string candidates observed in the inspected executable, not verified APIs.
local candidates = {
    "LivePlayerPlane", "LivePlayerController", "LivePlayerCameraManager", "LiveAIPlane",
    "LiveNetworkPlayerPlane", "LiveNetworkAIPlane", "LiveNetworkDummyController",
    "LiveNetworkCoopGameMode", "LiveNetworkCompetitiveCoopGameMode", "LiveNetworkGameMode",
    "LiveNetworkManager", "LiveNetworkP2P", "LiveNetworkGameObject", "LiveNetworkUnit",
    "LiveGameMode", "LiveGameState", "LiveWorldData", "LivePlayerWeaponActivator",
    "LiveAIWingmanPlane", "LiveWingmanManager", "LiveSpawnWingmanExecution",
    "LiveWingmanJoinOrLeaveExecution", "LiveAIWingmanSystemComponent",
    "LiveHUD", "LiveOffscreenLocatorWidget", "LiveReturnVolume", "LiveReturnLandingPoint",
    "LiveApproachedReturnVolumeEventTrigger", "LiveSystemObjectHangarMinigame",
    "LiveSystemObjectLandingMinigame", "LiveSystemObjectLaunchMinigame",
}
local candidateIndex = 1

-- Compare reflected object references, not the predicted overlap list. An unreadable
-- element must not be interpreted as evidence that the player is outside.
local function listObject(object)
    if object and type(object.IsValid)=="function" then return object end
    -- A weak reference can expose Get/get instead of UObject methods.
    if object and type(object.Get)=="function" then return object:Get() end
    if object and type(object.get)=="function" then return object:get() end
end

local function inspectList(array, onObject)
    local total = array:GetArrayNum()
    assert(total >= 0 and total <= 256, "unexpected array length")
    for i = 1, total do
        local object = listObject(array[i])
        assert(valid(object), "unresolved object at index "..i)
        onObject(object, i)
    end
    return total
end

local function wingmanList(world)
    for _, manager in ipairs(FindAllOf("LiveWingmanManager") or {}) do
        if valid(manager) and not name(manager):find("Default__", 1, true)
            and name(manager:GetOuter()) == name(world) then
            local slots = manager.WingmanPlaneList
            local count = slots:GetArrayNum()
            assert(count>=0 and count<=256,"unexpected wingman list length")
            local resolved=0
            for index=1,count do
                local slot = {world=name(world), manager=name(manager), slot=index}
                read("wingman.slot",function()
                    local entry=slots[index]
                    slot.entry_type=type(entry)
                    local wing=listObject(entry)
                    if wing and type(wing.IsValid)=="function" and valid(wing) then
                        slot.plane=name(wing)
                        resolved=resolved+1
                    end
                end)
                emit("wingman_slot",slot)
            end
            emit("wingman_list", {world=name(world), manager=name(manager), count=count, resolved=resolved})
        end
    end
end

local function coopContext(controller, pawn, world)
    local worldName = name(world)
    if not worldName:find("/Game/Maps/Ingame/Mission", 1, true) then return end
    local wingman = StaticFindObject("/Script/Live.LiveAIWingmanPlane")
    read("wingman.list", function() wingmanList(world) end)
    for _, kind in ipairs({"LiveReturnVolume", "LiveReturnLandingPoint", "LiveAIWingmanPlane", "LiveAIPlane"}) do
        if kind ~= "LiveAIPlane" or samples % 5 == 0 then
            read("coop:" .. kind, function()
                if not valid(StaticFindObject("/Script/Live." .. kind)) then return end
                local count = 0
                for _, actor in ipairs(FindAllOf(kind) or {}) do
                    if valid(actor) and not name(actor):find("Default__", 1, true)
                        and name(actor:GetWorld()) == worldName and not actor:IsActorBeingDestroyed() then
                        count = count + 1
                        local item = {kind=kind, world=worldName, name=name(actor), class=name(actor:GetClass())}
                        if kind == "LiveReturnVolume" then
                            item.overlap = read("return.overlap", function() return pawn:IsOverlappingActor(actor) end)
                            read("return.flags",function()
                                item.enabled, item.tests_player = actor.bEnableCollision, actor.bTestPlayer
                                item.tests_future = actor.bTestFutureLocation
                            end)
                            read("return.members",function()
                                local inside = false
                                item.inside_count = inspectList(actor.InsideGameObjects, function(member)
                                    if member:GetAddress() == pawn:GetAddress() then inside = true end
                                end)
                                item.player_inside = inside
                            end)
                        elseif kind == "LiveAIPlane" or kind == "LiveAIWingmanPlane" then
                            if valid(wingman) then item.wingman = actor:IsA(wingman) end
                            if item.wingman then
                                read("wingman.role",function()
                                    item.role, item.animation_plane = actor.RoleCategory, actor.bIsAnimationPlane
                                end)
                            end
                            item.faction = actor.Faction
                            item.object_id = actor.GameObjectId
                            item.hud_box = actor.bShowHUDBox
                            item.owner = read("ai.owner", function() return name(actor:GetOwner()) end)
                            if valid(controller) and (item.wingman or count<=3) then
                                read("ai.projection",function()
                                    local screen={}
                                    item.projected=controller:ProjectWorldLocationToScreen(actor:K2_GetActorLocation(),screen,false)
                                    if item.projected then
                                        assert(type(screen.X)=="number" and type(screen.Y)=="number","screen coordinates missing")
                                        item.screen_x,item.screen_y=screen.X,screen.Y
                                    end
                                end)
                            end
                        end
                        if kind ~= "LiveAIPlane" then schema(actor:GetClass()) end
                        emit("coop_actor", item)
                        if count >= 64 then break end
                    end
                end
                emit("coop_inventory", {kind=kind, world=worldName, count=count, capped=count >= 64})
            end)
        end
    end
end

local function capturePlane(controller, pawn, world, sourceKind)
    if not valid(pawn) then return end
    schema(pawn:GetClass())
    local planeClass = StaticFindObject("/Script/Live.LivePlayerPlane")
    if not valid(planeClass) or not pawn:IsA(planeClass) then return end
    local localPlayer = read("pawn.IsLocallyControlled", function() return pawn:IsLocallyControlled() end)
    local playerControlled = read("pawn.IsPlayerControlled", function() return pawn:IsPlayerControlled() end)
    if localPlayer ~= true or playerControlled ~= true then return end
    local fields = { pawn = name(pawn), class = name(pawn:GetClass()), world = name(world),
        is_player_plane = true, source = sourceKind }
    local function vector(field, callback, axes)
        read(field, function()
            local value = callback()
            local components = {}
            for _, axis in ipairs(axes) do
                local component = value[axis]
                if component == nil and axis == "Pitch" then component = value.pitch end
                assert(type(component) == "number" and component == component and math.abs(component) < math.huge,
                    "Missing or non-finite " .. field .. "." .. axis)
                components[axis] = component
            end
            for axis, component in pairs(components) do fields[field .. "_" .. axis] = component end
        end)
    end
    vector("position", function() return pawn:K2_GetActorLocation() end, { "X", "Y", "Z" })
    vector("rotation", function() return pawn:K2_GetActorRotation() end, { "Pitch", "Yaw", "Roll" })
    vector("velocity", function() return pawn:GetVelocity() end, { "X", "Y", "Z" })
    fields.alive = read("pawn.IsAlive", function() return pawn:IsAlive() end)
    read("flight.fields", function()
        fields.faction, fields.object_id = pawn.Faction, pawn.GameObjectId
        fields.aircraft, fields.movement = pawn.PlaneTypeID, pawn.bEnableMovmentInput
        fields.hidden, fields.replay = pawn.bHidden, pawn.bIsReplayMode
        fields.body_mesh = valid(pawn.PlaneBodyMesh) and valid(pawn.PlaneBodyMesh.SkeletalMesh)
    end)
    fields.game_time = read("GameplayStatics.GetTimeSeconds", function()
        local statics = StaticFindObject("/Script/Engine.Default__GameplayStatics")
        return valid(statics) and statics:GetTimeSeconds(pawn) or nil
    end)
    emit("sample", fields)
    read("coop.context", function() coopContext(controller, pawn, world) end)
    return true
end

local function capture(controller)
    if not valid(controller) then return end
    local controllerName = controller:GetFullName()
    if controllerName:find("Default__", 1, true) then return end
    local world = controller:GetWorld()
    if not valid(world) then return end
    schema(controller:GetClass())
    local pawn = controller.Pawn
    local state = {
        controller = controllerName, world = name(world), pawn = name(pawn),
        -- Observation only. A null NetDriver is not proof that a mode is offline.
        net_driver = read("world.NetDriver", function() return name(world.NetDriver) end),
        game_mode = read("world.AuthorityGameMode", function() return name(world.AuthorityGameMode) end),
        game_state = read("world.GameState", function() return name(world.GameState) end),
    }
    local contextKey = table.concat({state.world, state.controller, state.pawn}, "|")
    if contextKey ~= lastContext or polls % 60 == 0 then
        emit("context", state)
        lastContext = contextKey
    end
    read("controller.MyHUD", function()
        if valid(controller.MyHUD) then schema(controller.MyHUD:GetClass()) end
    end)
    return capturePlane(controller, pawn, world, "controller")
end

local function findLocalPlane()
    for _, plane in ipairs(FindAllOf("LivePlayerPlane") or {}) do
        if valid(plane) and not name(plane):find("Default__",1,true) and not plane:IsActorBeingDestroyed() then
            local world = plane:GetWorld()
            if name(world):find("/Game/Maps/Ingame/Mission",1,true) and not valid(world.NetDriver)
                and capturePlane(plane:GetController(), plane, world, "plane_search") then return true end
        end
    end
    return false
end

-- Record object ownership without calling unverified native network methods.
local function networkContext()
    for _, kind in ipairs({ "LiveNetworkManager", "LiveNetworkPlayerPlane", "LiveNetworkAIPlane",
        "LiveNetworkCoopGameMode", "LiveNetworkGameMode", "LiveNetworkP2P" }) do
        read("inventory:" .. kind, function()
            local count = 0
            for _, object in ipairs(FindAllOf(kind) or {}) do
                if valid(object) and not object:GetFullName():find("Default__", 1, true) then
                    count = count + 1
                    local fields = { kind = kind, name = name(object), class = name(object:GetClass()),
                        outer = name(object:GetOuter()) }
                    if kind == "LiveNetworkManager" then
                        fields.network_object = read("LiveNetworkManager.NetworkObject", function()
                            return name(object.NetworkObject)
                        end)
                    end
                    emit("network_instance", fields)
                    if count >= 64 then break end
                end
            end
            emit("network_inventory", { kind = kind, count = count, capped = count >= 64 })
        end)
    end
end

emit("begin", { probe_version = 4, revision = 1, mode = "read-only", max_samples = MAX_SAMPLES,
    note = "Discovery data only. No multiplayer is implemented by this probe." })
output:flush()
if type(LoopInGameThreadAfterFrames) ~= "function" then
    emit("fatal", { message = "This UE4SS build lacks LoopInGameThreadAfterFrames" })
    stop("required scheduler unavailable")
    return
end

LoopInGameThreadAfterFrames(1, function()
    if stopped then return true end
    local now = os.time()
    if now == lastTick then return false end
    lastTick = now
    local ok, err = pcall(function()
        -- Resolve wrappers afresh on the game thread; retain no actor wrappers across frames.
        local candidate = candidates[candidateIndex]
        if candidate then
            candidateIndex = candidateIndex + 1
            local class = StaticFindObject("/Script/Live." .. candidate)
            if valid(class) then schema(class)
            else emit("missing_class", { name = candidate }) end
        end
        local controllers = FindAllOf("LivePlayerController") or {}
        local flying = false
        for _, controller in ipairs(controllers) do
            if capture(controller) then flying = true; break end
        end
        if not flying then flying = read("fallback.plane", findLocalPlane) == true end
        if flying then samples = samples + 1 end
        if flying or wasFlying or polls % 60 == 0 then
            emit("poll", { controllers = #controllers, index = polls, samples = samples, flying = flying })
        end
        if flying ~= wasFlying then
            emit("flight_state", { flying=flying, samples=samples })
            print(PREFIX .. (flying and "Local plane found" or "Waiting for local plane") .. "\n")
        end
        if flying ~= wasFlying or (flying and samples % 10 == 0) or polls == 0 then networkContext() end
        wasFlying = flying
        polls = polls + 1
        if samples >= MAX_SAMPLES then
            emit("end", { polls = polls, samples = samples, reason = "flight sample limit" })
            stop("capture limit")
        elseif not stopped then
            assert(output:flush())
        end
    end)
    if not ok then
        -- A Lua error stops collection. pcall cannot guard native access violations.
        emit("fatal", { message = tostring(err) })
        stop("capture error")
    end
    return stopped
end)
print(PREFIX .. "Ready; waiting for local plane, 600 plane samples maximum: " .. path .. "\n")
