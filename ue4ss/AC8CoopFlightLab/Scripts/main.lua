-- Local visual-flight milestone. F8 toggles one delayed copy of your aircraft body.
local directory = assert(debug.getinfo(1, "S").source:match("^@(.*[/\\])"))
local historyModule = dofile(directory .. "history.lua")
local proxyModule = dofile(directory .. "proxy.lua")
local report = assert(io.open(directory .. "../flightlab-" .. os.date("%Y%m%d-%H%M%S") .. ".log", "a"))
local logBytes = 0
local function log(event, message)
    local line = os.date("[%H:%M:%S] ") .. event .. " " .. tostring(message or "") .. "\n"
    if logBytes < 1024 * 1024 then report:write(line); report:flush(); logBytes = logBytes + #line end
    if event ~= "pose" then print("[AC8CoopFlightLab] " .. event .. " " .. tostring(message or "") .. "\n") end
end
local function valid(object) return object ~= nil and object:IsValid() end
local function static(path)
    local object = StaticFindObject(path)
    assert(valid(object), "engine object unavailable: " .. path)
    return object
end
local ok, err = pcall(function()
    local system = static("/Script/Engine.Default__KismetSystemLibrary")
    local gameplay = static("/Script/Engine.Default__GameplayStatics")
    local planeClass = static("/Script/Live.LivePlayerPlane")
    local modeClass = static("/Script/Live.LiveGameMode")
    local proxy = proxyModule.new(log)
    local history = historyModule.new(0.25, 60000, 15000)
    local enabled, pendingCleanup = false, false
    local saved, generation, lastPush, lastDiscovery, lastLog = nil, nil, nil, 0, 0
    local function id(object) return object:GetFullName() .. ":" .. tostring(object:GetAddress()) end
    local function eligible(pawn)
        if not valid(pawn) or not pawn:IsA(planeClass) or pawn:IsActorBeingDestroyed() then return false end
        if not pawn:IsLocallyControlled() or not pawn:IsPlayerControlled() or not pawn:IsAlive() then return false end
        if pawn.bIsReplayMode or pawn.bHidden or not pawn.bEnableMovmentInput then return false end
        local world = pawn:GetWorld()
        if not valid(world) or not world:GetFullName():find("/Game/Maps/Ingame/Mission", 1, true) then return false end
        if valid(world.NetDriver) then return false end
        return valid(world.AuthorityGameMode) and world.AuthorityGameMode:IsA(modeClass)
    end
    local function forget(reason)
        proxy:clear(reason)
        history:reset()
        saved, generation, lastPush = nil, nil, nil
    end
    local function resolve()
        if not saved then return nil end
        local pawn = system:Conv_SoftObjectReferenceToObject(saved.soft)
        if valid(pawn) and id(pawn) == saved.id then return pawn end
    end
    local function discover()
        for _, controller in ipairs(FindAllOf("LivePlayerController") or {}) do
            if valid(controller) and not controller:GetFullName():find("Default__", 1, true) then
                local pawn = controller.Pawn
                if eligible(pawn) then
                    saved = { soft = system:Conv_ObjectToSoftObjectReference(pawn), id = id(pawn) }
                    return pawn
                end
            end
        end
    end
    RegisterKeyBind(Key.F8, function()
        ExecuteInGameThread(function()
            enabled = not enabled
            local cleaned, cleanupError = pcall(forget, "F8 toggle")
            pendingCleanup = not cleaned
            if not cleaned then enabled = false; log("cleanup_error", cleanupError) end
            log("toggle", enabled and "ON; waiting for controllable single-player flight" or "OFF")
        end)
    end)
    LoopInGameThreadAfterFrames(1, function()
        local success, errorMessage = pcall(function()
            if pendingCleanup then forget("cleanup retry"); pendingCleanup = false end
            if not enabled then return end
            local pawn = resolve()
            local wall = os.time()
            if not pawn and wall ~= lastDiscovery then lastDiscovery = wall; pawn = discover() end
            if not pawn or not eligible(pawn) then
                if generation then forget("left controllable flight") end
                return
            end
            local currentGeneration = id(pawn) .. "|" .. id(pawn:GetWorld())
            if generation ~= currentGeneration then
                proxy:clear("new flight")
                history:reset()
                generation, lastPush = currentGeneration, nil
                log("flight", currentGeneration)
            end
            local now = gameplay:GetTimeSeconds(pawn)
            if lastPush and now < lastPush then history:reset(); proxy:clear("game clock reset"); lastPush = nil end
            if not lastPush or now - lastPush >= 0.045 then
                local position, rotation = pawn:K2_GetActorLocation(), pawn:K2_GetActorRotation()
                history:push(now, { x = position.X, y = position.Y, z = position.Z,
                    pitch = rotation.pitch or rotation.Pitch, yaw = rotation.Yaw, roll = rotation.Roll })
                lastPush = now
            end
            local pose = history:at(now)
            if not pose then proxy:clear("waiting for continuous samples"); return end
            local actual = proxy:show(pawn, pose)
            if not actual then return end
            if wall ~= lastLog then
                lastLog = wall
                local distance = math.sqrt((actual.x - pose.x)^2 + (actual.y - pose.y)^2 + (actual.z - pose.z)^2)
                local function delta(a, b) return math.abs((a - b + 180) % 360 - 180) end
                local rotationError = math.max(delta(actual.pitch, pose.pitch), delta(actual.yaw, pose.yaw), delta(actual.roll, pose.roll))
                log("pose", string.format("position_error=%.6f rotation_error=%.6f world=(%.3f,%.3f,%.3f)",
                    distance, rotationError, actual.x, actual.y, actual.z))
                assert(distance < 1 and rotationError < 0.1, "visual transform readback differs from requested pose")
            end
        end)
        if not success then
            enabled = false
            log("error", errorMessage)
            local cleaned, cleanupError = pcall(forget, "error")
            pendingCleanup = not cleaned
            if not cleaned then log("cleanup_error", cleanupError) end
        end
        return false
    end)
    log("ready", "v0.1; F8=toggle visual echo; no network/AI/weapons; delay=0.25s offset=(60000,15000) UE units")
end)
if not ok then log("startup_error", err) end
