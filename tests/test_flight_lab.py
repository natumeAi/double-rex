"""Game-thread contracts for the flight lab; native rendering still needs an in-game run."""
import json
import math
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / ".devtools"))
from lupa.lua54 import LuaRuntime

SCRIPTS = ROOT / "ue4ss/AC8CoopFlightLab/Scripts"


class HistoryTests(unittest.TestCase):
    def setUp(self):
        self.lua = LuaRuntime(unpack_returned_tuples=True)
        self.lua.globals().History = self.lua.execute((SCRIPTS / "history.lua").read_text(encoding="utf-8"))

    def test_shortest_rotation_and_large_world_coordinates(self):
        self.lua.execute("""
        h=History.new(.25,0,0)
        h:push(1,{x=2000000,y=-3000000,z=800000,pitch=10,yaw=179,roll=0})
        h:push(1.5,{x=2000100,y=-3000200,z=800050,pitch=20,yaw=-179,roll=0})
        p=h:at(1.5)
        """)
        pose = self.lua.globals().p
        self.assertEqual(pose.x, 2000050)
        self.assertEqual(pose.y, -3000100)
        self.assertEqual(abs(pose.yaw), 180)
        self.assertEqual(pose.pitch, 15)

    def test_restart_and_long_gap_require_new_history(self):
        self.assertTrue(self.lua.execute("""
        local h=History.new(.25,0,0); local p={x=0,y=0,z=0,pitch=0,yaw=0,roll=0}
        h:push(10,p);h:push(10.5,p);assert(h:at(10.5))
        h:push(1,p);assert(h:at(1)==nil)
        h:push(1.5,p);assert(h:at(1.5));h:push(20,p)
        return h:at(20)==nil
        """))

    def test_paused_samples_do_not_divide_by_zero(self):
        self.assertTrue(self.lua.execute("""
        local h=History.new(.25,0,0); local p={x=0,y=0,z=0,pitch=0,yaw=0,roll=0}
        h:push(1,p);h:push(1.5,p)
        for i=1,200 do assert(not h:push(1.5,p)) end
        return h:at(1.5).x==0
        """))

    def test_horizontal_formation_offset(self):
        self.lua.execute("""
        h=History.new(.25,60000,15000);local p={x=0,y=0,z=100,pitch=0,yaw=90,roll=45}
        h:push(1,p);h:push(1.5,p);result=h:at(1.5)
        """)
        pose = self.lua.globals().result
        self.assertAlmostEqual(pose.x, -15000)
        self.assertAlmostEqual(pose.y, 60000)
        self.assertEqual(pose.z, 100)

    def test_captured_flight_data_remains_finite(self):
        capture = ROOT / "reports/runtime-probe-v2.jsonl"
        self.lua.execute("h=History.new(.25,60000,15000)")
        history = self.lua.globals().h
        outputs = 0
        for line in capture.read_text(encoding="utf-8").splitlines():
            sample = json.loads(line)
            if sample["event"] != "sample":
                continue
            pose = self.lua.table_from(dict(zip(("x", "y", "z", "pitch", "yaw", "roll"),
                (sample[key] for key in ("position_X", "position_Y", "position_Z", "rotation_Pitch", "rotation_Yaw", "rotation_Roll")))))
            history.push(history, sample["game_time"], pose)
            value = history.at(history, sample["game_time"])
            if value is not None:
                outputs += 1
                self.assertTrue(all(math.isfinite(axis) for axis in value.values()))
        self.assertGreater(outputs, 10)


ENGINE = r'''
serial, created, destroyed = 0, 0, 0
clock, gameTime, failMesh, failDestroy, missingSetter, deferDestroy = 100, 1, false, false, false, false
logs, actors, types = {}, {}, {}
local function object(kind)
    serial=serial+1
    local o={valid=true,kind=kind,address=serial}
    function o:IsValid() return self.valid end
    function o:GetAddress() return self.address end
    function o:GetFullName() return self.kind.." /Test.Object_"..self.address end
    function o:IsActorBeingDestroyed() return self.destroyed or false end
    function o:IsA(class) return self.type==class end
    return o
end
local function component(kind)
    local c=object(kind)
    function c:GetRelativeTransform() return {} end
    function c:K2_GetComponentToWorld() return {} end
    function c:SetMobility(value) self.mobility=value end
    function c:SetComponentTickEnabled(value) self.tick=value end
    function c:SetCollisionEnabled(value) self.collision=value end
    function c:SetGenerateOverlapEvents(value) self.overlaps=value end
    function c:SetSimulatePhysics(value) self.physics=value end
    function c:SetCastShadow(value) self.shadow=value end
    function c:SetOnlyOwnerSee(value) self.ownerOnly=value end
    function c:SetOwnerNoSee(value) self.ownerHidden=value end
    function c:SetSkeletalMeshAsset(value)
        assert(not failMesh,'mesh binding failed');self.mesh=value
        if resetPhysics then self.collision=3;self.overlaps=true;self.physics=true end
    end
    function c:SetMaterial(slot,value) end
    function c:K2_SetWorldTransform(...) end
    function c:K2_AttachToComponent(root,...) self.parent=root;return true end
    function c:SetHiddenInGame(value) self.hidden=value end
    function c:SetVisibility(value) self.visible=value end
    return c
end
function StaticFindObject(path)
    if missingSetter and path:find('SetSkeletalMeshAsset',1,true) then return {IsValid=function()return false end} end
    if not types[path] then types[path]=object(path) end
    return types[path]
end
local system=StaticFindObject('/Script/Engine.Default__KismetSystemLibrary')
function system:Conv_ObjectToSoftObjectReference(o) return {value=o} end
function system:Conv_SoftObjectReferenceToObject(r) return r.value end
local gameplay=StaticFindObject('/Script/Engine.Default__GameplayStatics')
function gameplay:GetTimeSeconds() return gameTime end
function gameplay:BeginDeferredActorSpawnFromClass(...)
    local a=object('Actor');a.components={};created=created+1;actors[#actors+1]=a
    function a:SetActorEnableCollision(value) self.collision=value end
    function a:SetActorTickEnabled(value) self.tick=value end
    function a:SetActorHiddenInGame(value) self.hidden=value end
    function a:AddComponentByClass(class,...) local c=component(class.kind);self.components[#self.components+1]=c;return c end
    function a:K2_SetActorTransform(...) end
    function a:K2_SetActorLocationAndRotation(position,rotation,...)
        assert(rotation.pitch~=nil,'native pitch must use lowercase')
        self.position=position;self.rotation=rotation
    end
    function a:K2_GetActorLocation() return self.position end
    function a:K2_GetActorRotation() return self.rotation end
    function a:K2_DestroyActor()
        if failDestroy then return end
        if deferDestroy then self.destroyRequested=true;return end
        destroyed=destroyed+1;self.destroyed=true;self.valid=false
        for _,c in ipairs(self.components)do c.valid=false end
    end
    return a
end
function flushDestroy()
    for _,a in ipairs(actors) do
        if a.destroyRequested and a.valid then
            destroyed=destroyed+1;a.destroyed=true;a.valid=false
            for _,c in ipairs(a.components)do c.valid=false end
        end
    end
end
function gameplay:FinishSpawningActor(actor,...) return actor end
world=object('World')
function world:GetFullName() return 'World /Game/Maps/Ingame/Mission030.PL_Mission030' end
world.NetDriver={IsValid=function()return false end}
world.AuthorityGameMode=object('BP_LiveGameMode_C')
world.AuthorityGameMode.type=StaticFindObject('/Script/Live.LiveGameMode')
function makeSource()
    local a=object('LivePlayerPlane');a.type=StaticFindObject('/Script/Live.LivePlayerPlane')
    a.bEnableMovmentInput=true;a.bIsReplayMode=false;a.bHidden=false
    a.RootComponent=component('SourceRoot')
    -- Source body exposes only getters: accidental mutations fail the tests.
    local body=object('OriginalBody');body.SkeletalMesh=object('SkeletalMesh')
    function body:GetRelativeTransform()return {}end
    function body:K2_GetComponentToWorld()return {}end
    function body:GetNumMaterials()return 2 end
    function body:GetMaterial(slot)return 'material'..slot end
    a.PlaneBodyMesh=body
    function a:GetWorld() return world end
    function a:GetTransform() return {} end
    function a:IsLocallyControlled()return true end
    function a:IsPlayerControlled()return true end
    function a:IsAlive()return true end
    function a:K2_GetActorLocation()return {X=gameTime*50000,Y=0,Z=100000}end
    function a:K2_GetActorRotation()return {pitch=3,Yaw=0,Roll=5}end
    return a
end
source=makeSource()
pose={x=100,y=200,z=300,pitch=5,yaw=7,roll=9}
function logger(event,message)logs[#logs+1]={event=event,message=message}end
FName=function(name)return name end
Key={F8=119}
function RegisterKeyBind(key,fn)assert(key==119);toggle=fn end
function ExecuteInGameThread(fn)fn()end
function LoopInGameThreadAfterFrames(frames,fn)assert(frames==1);tick=fn end
function FindAllOf(kind)
    if kind=='LivePlayerController' then
        local c=object('LivePlayerController');c.Pawn=source;return {c}
    end
    return {}
end
os.time=function()return clock end
os.date=function()return 'test' end
print=function()end
io.open=function()return {write=function(_,line)logs[#logs+1]=line;return true end,flush=function()return true end}end
function fly(frames)for i=1,frames do gameTime=gameTime+.05;clock=100+math.floor(gameTime);tick() end end
'''


class ProxyTests(unittest.TestCase):
    def setUp(self):
        self.lua = LuaRuntime(unpack_returned_tuples=True)
        self.lua.execute(ENGINE)
        self.lua.globals().Proxy = self.lua.execute((SCRIPTS / "proxy.lua").read_text(encoding="utf-8"))
        self.lua.execute("proxy=Proxy.new(logger)")

    def test_visual_has_separate_owner_and_no_collision(self):
        self.lua.execute("actual=proxy:show(source,pose);proxy:show(source,pose)")
        values = self.lua.globals()
        self.assertEqual(values.created, 1)
        self.assertFalse(values.actors[1].collision)
        self.assertFalse(values.actors[1].tick)
        mesh = values.actors[1].components[2]
        self.assertEqual(mesh.collision, 0)
        self.assertFalse(mesh.physics)
        self.assertFalse(mesh.overlaps)
        self.assertEqual(values.actual.pitch, 5)

    def test_source_change_destroys_old_visual(self):
        self.lua.execute("proxy:show(source,pose);source=makeSource();proxy:show(source,pose)")
        self.assertEqual(self.lua.globals().created, 2)
        self.assertEqual(self.lua.globals().destroyed, 1)

    def test_coincident_player_models_remain_nonblocking_after_asset_binding(self):
        self.lua.execute("""
        resetPhysics=true
        function source:SetActorEnableCollision()error("local collision changed")end
        local loc=source:K2_GetActorLocation()
        pose.x,pose.y,pose.z=loc.X,loc.Y,loc.Z
        for _,delta in ipairs({-100,0,100}) do
            pose.x=loc.X+delta
            local result=proxy:show(source,pose)
            assert(result.x==pose.x)
            local mesh=actors[1].components[2]
            assert(actors[1].collision==false and mesh.collision==0 and not mesh.physics and not mesh.overlaps)
        end
        """)
        self.assertEqual(self.lua.globals().created,1)

    def test_partial_creation_failure_is_cleaned(self):
        self.lua.execute("failMesh=true;ok=pcall(function()proxy:show(source,pose)end)")
        self.assertFalse(self.lua.globals().ok)
        self.assertEqual(self.lua.globals().destroyed, 1)
        self.lua.execute("failMesh=false;proxy:show(source,pose)")
        self.assertEqual(self.lua.globals().created, 2)

    def test_destroy_failure_retains_identity_for_retry(self):
        self.lua.execute("proxy:show(source,pose);failDestroy=true;complete=proxy:clear('test');result=proxy:show(source,pose)")
        self.assertFalse(self.lua.globals().complete)
        self.assertIsNone(self.lua.globals().result)
        self.assertEqual(self.lua.globals().created,1)
        self.lua.execute("failDestroy=false;proxy:clear('retry');proxy:clear('already cleared')")
        self.assertEqual(self.lua.globals().destroyed, 1)

    def test_engine_deferred_destroy_is_not_an_error(self):
        self.lua.execute("proxy:show(source,pose);deferDestroy=true;pending=proxy:clear('peer left')")
        self.assertFalse(self.lua.globals().pending)
        self.assertTrue(self.lua.globals().actors[1].hidden)
        self.lua.execute("flushDestroy();complete=proxy:clear('next frame')")
        self.assertTrue(self.lua.globals().complete)


class FlightLifecycleTests(unittest.TestCase):
    def setUp(self):
        self.lua = LuaRuntime(unpack_returned_tuples=True)
        self.lua.execute(ENGINE)
        script = SCRIPTS / "main.lua"
        self.lua.execute(script.read_text(encoding="utf-8"), name="@" + script.as_posix())

    def test_disabled_until_f8_then_cleanup_on_toggle(self):
        self.lua.execute("fly(20)")
        self.assertEqual(self.lua.globals().created, 0)
        self.lua.execute("toggle();fly(30)")
        self.assertEqual(self.lua.globals().created, 1)
        self.lua.execute("toggle();fly(20)")
        self.assertEqual(self.lua.globals().destroyed, 1)
        self.assertEqual(self.lua.globals().created, 1)

    def test_replay_and_menu_transition_clear_visual(self):
        self.lua.execute("toggle();fly(30);source.bIsReplayMode=true;fly(1)")
        self.assertEqual(self.lua.globals().destroyed, 1)
        self.lua.execute("source.bIsReplayMode=false;fly(40)")
        self.assertEqual(self.lua.globals().created, 2)
        self.lua.execute("world.GetFullName=function()return 'World /Game/Maps/Menu/PL_MainMenu' end;fly(1)")
        self.assertEqual(self.lua.globals().destroyed, 2)

    def test_netdriver_world_is_not_modified(self):
        self.lua.execute("world.NetDriver=StaticFindObject('/Test/NetDriver');toggle();fly(30)")
        self.assertEqual(self.lua.globals().created, 0)


if __name__ == "__main__":
    unittest.main()
