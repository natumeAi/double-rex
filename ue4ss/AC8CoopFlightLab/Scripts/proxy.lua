-- Owns one collision-free visual Actor. No gameplay plane, AI or weapon is created.
-- All entry points must run on the game thread. Actor/component wrappers are not cached.
local M = {}
local function valid(object) return object ~= nil and object:IsValid() end

function M.new(log)
    local types = {}
    for key, path in pairs({
        system = "/Script/Engine.Default__KismetSystemLibrary",
        gameplay = "/Script/Engine.Default__GameplayStatics",
        actor = "/Script/Engine.Actor", scene = "/Script/Engine.SceneComponent",
        skeletal = "/Script/Engine.SkeletalMeshComponent",
    }) do
        types[key] = StaticFindObject(path)
        assert(valid(types[key]), "required engine class unavailable: " .. path)
    end
    -- Validate the reflected setter before spawning anything.
    local setter = StaticFindObject("/Script/Engine.SkeletalMeshComponent:SetSkeletalMeshAsset")
    assert(valid(setter), "SkeletalMeshComponent:SetSkeletalMeshAsset is not reflected")
    local state
    local proxy = {}
    local function identity(object)
        return object:GetFullName() .. ":" .. tostring(object:GetAddress())
    end
    local function remember(object)
        return { soft = types.system:Conv_ObjectToSoftObjectReference(object), id = identity(object) }
    end
    local function resolve(saved)
        if not saved then return nil end
        local object = types.system:Conv_SoftObjectReferenceToObject(saved.soft)
        if valid(object) and identity(object) == saved.id then return object end
    end

    function proxy:clear(reason)
        if not state then return true end
        local actor = resolve(state.actor)
        if actor and not actor:IsActorBeingDestroyed() then
            actor:SetActorHiddenInGame(true)
            actor:K2_DestroyActor()
            if not state.retiring then log("destroy_requested", reason or "requested") end
            state.retiring = true
            -- Destruction may finish on the next engine tick. Keep ownership and hide it
            -- while pending; a later show/clear retries, without allocating a second Actor.
            if valid(actor) and not actor:IsActorBeingDestroyed() then return false end
        end
        state = nil
        log("cleared", reason or "requested")
        return true
    end

    function proxy:finishRetirement()
        if state and state.retiring then self:clear("complete deferred destruction") end
    end

    -- A recent render is useful evidence, but cannot prove visibility to the player.
    function proxy:recentRender()
        local ok,value=pcall(function()
            local actor=state and not state.retiring and resolve(state.actor)
            if actor then return actor:WasRecentlyRendered(.25) end
        end)
        if ok and type(value)=="boolean" then return tostring(value) end
        return "unknown"
    end

    local function create(source)
        local body = source.PlaneBodyMesh
        assert(valid(body) and valid(body.SkeletalMesh), "player body mesh is not ready")
        local sourceRef, bodyRef = remember(source), remember(body)
        local sourceWorld = identity(source:GetWorld())
        local transform = source:GetTransform()
        local actor = types.gameplay:BeginDeferredActorSpawnFromClass(source, types.actor, transform, 1, source, 0)
        assert(valid(actor), "visual Actor allocation failed")
        state = { actor = remember(actor), source = sourceRef.id, world = sourceWorld }
        actor = types.gameplay:FinishSpawningActor(actor, transform, 0)
        assert(valid(actor), "visual Actor construction failed")
        state.actor = remember(actor)
        -- Actor creation can dispatch callbacks. Reacquire the source after those calls.
        source, body = resolve(sourceRef), resolve(bodyRef)
        assert(source and body and not source:IsActorBeingDestroyed(), "source changed during spawn")
        assert(identity(source:GetWorld()) == sourceWorld, "world changed during spawn")
        actor:SetActorEnableCollision(false)
        actor:SetActorTickEnabled(false)
        actor:SetActorHiddenInGame(true)
        -- An Actor without a root cannot carry a transform; create the root first.
        local root = actor:AddComponentByClass(types.scene, false, source.RootComponent:GetRelativeTransform(), false)
        assert(valid(root), "visual root creation failed")
        root:SetMobility(2)
        root:SetComponentTickEnabled(false)
        actor:K2_SetActorTransform(source:GetTransform(), false, {}, true)
        local mesh = actor:AddComponentByClass(types.skeletal, true, body:GetRelativeTransform(), false)
        assert(valid(mesh), "visual body creation failed")
        state.mesh = remember(mesh)
        mesh:SetMobility(2)
        mesh:SetCollisionEnabled(0)
        mesh:SetGenerateOverlapEvents(false)
        mesh:SetSimulatePhysics(false)
        mesh:SetComponentTickEnabled(false)
        mesh:SetCastShadow(false)
        mesh:SetOnlyOwnerSee(false)
        mesh:SetOwnerNoSee(false)
        mesh:SetSkeletalMeshAsset(body.SkeletalMesh)
        -- Binding a skeletal asset may recreate physics bodies. Reassert the
        -- visual-only policy after binding, without changing the real pawn.
        mesh:SetCollisionEnabled(0)
        mesh:SetGenerateOverlapEvents(false)
        mesh:SetSimulatePhysics(false)
        for slot = 0, body:GetNumMaterials() - 1 do mesh:SetMaterial(slot, body:GetMaterial(slot)) end
        -- Preserve the body's actual offset/scale instead of guessing aircraft asset axes.
        mesh:K2_SetWorldTransform(body:K2_GetComponentToWorld(), false, {}, true)
        assert(mesh:K2_AttachToComponent(root, FName("None"), 1, 1, 1, false), "visual attachment failed")
        actor:SetActorEnableCollision(false)
        mesh:SetHiddenInGame(false, false)
        mesh:SetVisibility(true, false)
        state.mesh = remember(mesh)
        log("created", identity(actor) .. " mesh=" .. body.SkeletalMesh:GetFullName())
    end

    function proxy:show(source, pose)
        assert(valid(source) and not source:IsActorBeingDestroyed(), "source plane is no longer valid")
        if state and state.retiring and not self:clear("complete deferred destruction") then return nil end
        if state and (state.source ~= identity(source) or state.world ~= identity(source:GetWorld())) then
            if not self:clear("source changed") then return nil end
        end
        if state and (not resolve(state.actor) or not resolve(state.mesh)) then
            if not self:clear("visual expired") then return nil end
        end
        if not state then
            local ok, errorMessage = pcall(create, source)
            if not ok then
                local cleaned, cleanupError = pcall(self.clear, self, "creation failed")
                if not cleaned then log("cleanup_error", tostring(cleanupError)) end
                error(errorMessage, 0)
            end
        end
        local actor = assert(resolve(state.actor), "visual Actor expired")
        actor:K2_SetActorLocationAndRotation({ X = pose.x, Y = pose.y, Z = pose.z },
            { pitch = pose.pitch, Yaw = pose.yaw, Roll = pose.roll }, false, {}, true)
        actor:SetActorHiddenInGame(false)
        -- Return actual readback, so the game log can verify transform application.
        local location, rotation = actor:K2_GetActorLocation(), actor:K2_GetActorRotation()
        return { x = location.X, y = location.Y, z = location.Z,
            pitch = rotation.pitch or rotation.Pitch, yaw = rotation.Yaw, roll = rotation.Roll }, actor
    end
    return proxy
end
return M
