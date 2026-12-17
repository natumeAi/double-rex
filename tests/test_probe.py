"""Offline contract checks, not a substitute for running under the game's UE4SS."""

import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / ".devtools"))
from lupa.lua54 import LuaRuntime


FIXTURE = r'''
clock = 100
os.time = function() return clock end
os.date = function() return "test" end
lines, closed = {}, false
io.open = function()
    return {
        write = function(self, line) assert(not closed); lines[#lines + 1] = line; return self end,
        flush = function() assert(not closed); return true end,
        close = function() closed = true end,
    }
end
print = function() end
absent = {IsValid = function() return false end}
-- UE4SS e3ba1016's get_bool consumes its value. ForEach* then discards it
-- again on false, corrupting the stack before the second callback.
local function engineForEach(fn, names)
    for index, memberName in ipairs(names) do
        local result = fn({GetFullName = function() return memberName end})
        if result == true then return end
        if result == false and index < #names then
            error("[Lua::call_function] lua_pcall returned LUA_ERRRUN => attempt to call a nil value")
        end
    end
end
class = {
    IsValid = function() return true end,
    GetFullName = function() return "Class /Script/Live.LivePlayerPlane" end,
    GetSuperStruct = function() return absent end,
    ForEachProperty = function(self, fn)
        engineForEach(fn, {"ObjectProperty LivePlayerPlane.Component", "FloatProperty LivePlayerPlane.Health"})
    end,
    ForEachFunction = function(self, fn)
        engineForEach(fn, {"Function LivePlayerPlane.IsAlive", "Function LivePlayerPlane.GetHealth"})
    end,
}
world = {
    IsValid = function() return true end,
    GetFullName = function() return [[World /Game/Maps/"test"\Map]] end,
    NetDriver = absent, AuthorityGameMode = absent, GameState = absent,
}
local_controlled, pawn_valid, plane_type = true, true, true
pawn = {
    IsValid = function() return pawn_valid end,
    GetFullName = function() return "LivePlayerPlane /Game/Test.Plane" end,
    GetClass = function() return class end,
    IsA = function() return plane_type end,
    IsLocallyControlled = function() return local_controlled end,
    IsPlayerControlled = function() return true end,
    K2_GetActorLocation = function() return {X = 120, Y = 250, Z = 900} end,
    K2_GetActorRotation = function() return {pitch = 5, Yaw = 6, Roll = 7} end,
    GetVelocity = function() return {X = 80, Y = 90, Z = 100} end,
    IsAlive = function() return true end,
}
controller = {
    IsValid = function() return true end,
    GetFullName = function() return "LivePlayerController /Game/Test.Controller" end,
    GetClass = function() return class end,
    GetWorld = function() return world end,
    Pawn = pawn,
}
statics = {IsValid = function() return true end, GetTimeSeconds = function() return clock / 10 end}
StaticFindObject = function(path)
    if path == "/Script/Engine.Default__GameplayStatics" then return statics end
    if path == "/Script/Live.LivePlayerPlane" then return class end
    return absent
end
FindAllOf = function(kind) return kind == "LivePlayerController" and {controller} or {} end
LoopInGameThreadAfterFrames = function(frames, fn) assert(frames == 1); tick = fn end
'''


class ProbeTests(unittest.TestCase):
    def setUp(self):
        self.lua = LuaRuntime(unpack_returned_tuples=True)
        self.lua.execute(FIXTURE)
        # Explicit source name exercises the deployed script's relative log path.
        self.lua.execute((ROOT / "ue4ss/AC8CoopProbe/Scripts/main.lua").read_text(encoding="utf-8"),
                         name="@/probe/Scripts/main.lua")

    def events(self, kind):
        return [event for line in self.lua.globals().lines.values()
                if (event := json.loads(line))["event"] == kind]

    def test_local_sample_and_reflection(self):
        self.lua.execute("tick()")
        sample, = self.events("sample")
        self.assertEqual(sample["position_X"], 120)
        self.assertEqual(sample["rotation_Roll"], 7)
        self.assertEqual(sample["rotation_Pitch"], 5)
        self.assertEqual(sample["game_time"], 10)
        self.assertEqual(self.events("context")[0]["world"], 'World /Game/Maps/"test"\\Map')
        self.assertEqual(len(self.events("property")), 2)
        self.assertEqual(len(self.events("function")), 2)
        self.assertEqual(self.events("read_error"), [])

    def test_all_members_enumerated_with_native_callback_contract(self):
        self.lua.execute("tick()")
        self.assertEqual(self.events("read_error"), [])
        self.assertEqual(len(self.events("property")), 2)
        self.assertEqual(len(self.events("function")), 2)

    def test_coop_observations_are_world_scoped_and_preserve_false(self):
        self.lua.execute("""
        world.GetFullName=function() return 'World /Game/Maps/Ingame/Mission030.Test' end
        local base=StaticFindObject
        StaticFindObject=function(path)
            if path:match('LiveReturnVolume$') or path:match('LiveAIWingmanPlane$') then return class end
            return base(path)
        end
        local other=setmetatable({GetWorld=function() return absent end},{__index=controller})
        local actor=setmetatable({IsActorBeingDestroyed=function()return false end,
            K2_GetActorLocation=pawn.K2_GetActorLocation,
            InsideGameObjects={GetArrayNum=function()return 0 end},
            IsA=function()return true end,GetOwner=function()return pawn end,Faction=2,bShowHUDBox=false},
            {__index=controller})
        controller.ProjectWorldLocationToScreen=function(_,pos,out)out.X=pos.X;out.Y=pos.Y;return true end
        local find=FindAllOf
        FindAllOf=function(kind)
            if kind=='LiveReturnVolume' or kind=='LiveAIWingmanPlane' then return {other,actor} end
            return find(kind)
        end
        pawn.IsOverlappingActor=function()return clock>100 end
        tick();clock=101;tick()
        """)
        actors = self.events("coop_actor")
        self.assertEqual([r["overlap"] for r in actors if r["kind"]=="LiveReturnVolume"], [False, True])
        self.assertTrue(actors[1]["wingman"])
        self.assertFalse(actors[1]["hud_box"])
        self.assertEqual(actors[1]["faction"], 2)
        self.assertEqual(actors[1]["screen_x"],120)
        self.assertEqual(self.events("read_error"), [])

    def test_extended_idle_does_not_consume_flight_budget(self):
        self.lua.execute("""
        controller.Pawn=nil
        for i=1,1200 do tick();clock=clock+1 end
        assert(not closed)
        controller.Pawn=pawn;tick();clock=clock+1
        controller.Pawn=nil;tick();clock=clock+1
        controller.Pawn=pawn;tick()
        """)
        self.assertEqual([r["flying"] for r in self.events("flight_state")],[True,False,True])
        self.assertEqual(len(self.events("sample")),2)
        self.assertLess(len(self.events("context")),30)
        self.assertEqual(self.events("end"),[])

    def test_plane_search_ignores_stale_menu_and_no_duplicate_when_controller_recovers(self):
        self.lua.execute("""
        local mission=setmetatable({GetFullName=function()return "World /Game/Maps/Ingame/Mission021.Test" end},{__index=world})
        pawn.GetWorld=function()return mission end
        pawn.GetController=function()return controller end
        pawn.IsActorBeingDestroyed=function()return false end
        local original=FindAllOf
        FindAllOf=function(kind)if kind=="LivePlayerPlane" then return {pawn} end;return original(kind) end
        controller.Pawn=nil;tick()
        mission.NetDriver=controller;clock=101;tick()
        mission.NetDriver=absent;local_controlled=false;clock=102;tick()
        local_controlled=true;controller.Pawn=pawn;controller.GetWorld=pawn.GetWorld;clock=103;tick()
        """)
        self.assertEqual([s["source"] for s in self.events("sample")],["plane_search","controller"])

    def test_membership_is_distinct_from_overlap_and_animation(self):
        self.lua.execute("""
        world.GetFullName=function()return "World /Game/Maps/Ingame/Mission030.Test" end
        local base=StaticFindObject
        StaticFindObject=function(path)
            if path:match('LiveReturnVolume$') or path:match('LiveAIWingmanPlane$') then return class end
            return base(path)
        end
        function pawn:GetAddress()return 7 end
        function pawn:IsOverlappingActor()return false end
        function controller:ProjectWorldLocationToScreen()return false end
        local function array(value)return {value,GetArrayNum=function()return 1 end}end
        local actor=setmetatable({IsActorBeingDestroyed=function()return false end,
            GetOwner=function()return pawn end,IsA=function()return true end,RoleCategory=3,
            bIsAnimationPlane=false,K2_GetActorLocation=pawn.K2_GetActorLocation,
            InsideGameObjects=array(pawn)}, {__index=controller})
        local manager=setmetatable({GetOuter=function()return world end,WingmanPlaneList=array(actor)}, {__index=controller})
        local original=FindAllOf
        FindAllOf=function(kind)
            if kind=="LiveWingmanManager" then return {manager} end
            if kind=="LiveReturnVolume" or kind=="LiveAIWingmanPlane" then return {actor} end
            return original(kind)
        end
        tick();clock=101;actor.InsideGameObjects=array(absent);tick()
        """)
        volume,wing,invalid,_=self.events("coop_actor")
        self.assertTrue(volume["player_inside"])
        self.assertFalse(volume["overlap"])
        self.assertNotIn("player_inside",invalid)
        self.assertEqual(self.events("read_error")[0]["field"],"return.members")
        self.assertEqual(wing["role"],3)
        self.assertFalse(wing["animation_plane"])
        self.assertEqual(self.events("wingman_slot")[0]["plane"],wing["name"])

    def test_briefing_camera_is_not_a_plane_sample(self):
        self.lua.execute("plane_type = false; tick()")
        self.assertEqual(self.events("sample"), [])
        self.assertEqual(len(self.events("context")), 1)

    def test_unresolved_slot_does_not_hide_remaining_weak_and_direct_entries(self):
        self.lua.execute("""
        world.GetFullName=function()return "World /Game/Maps/Ingame/Mission024.Test" end
        local slots={{},{Get=function()return pawn end},{get=function()return pawn end},pawn,
                     GetArrayNum=function()return 4 end}
        local manager=setmetatable({GetOuter=function()return world end,WingmanPlaneList=slots},{__index=controller})
        local original=FindAllOf
        FindAllOf=function(kind)
            if kind=="LiveWingmanManager" then return {manager} end
            return original(kind)
        end
        tick()
        """)
        self.assertEqual(self.events("wingman_list")[0]["count"],4)
        self.assertEqual(self.events("wingman_list")[0]["resolved"],3)
        self.assertNotIn("plane",self.events("wingman_slot")[0])
        self.assertEqual(self.events("read_error"),[])

    def test_canonical_pitch_also_supported(self):
        self.lua.execute("pawn.K2_GetActorRotation = function() return {Pitch = -12, Yaw = 6, Roll = 7} end; tick()")
        self.assertEqual(self.events("sample")[0]["rotation_Pitch"], -12)

    def test_missing_axis_is_reported_instead_of_silent_zero(self):
        self.lua.execute("pawn.K2_GetActorRotation = function() return {Yaw = 6, Roll = 7} end; tick()")
        self.assertEqual(self.events("read_error")[0]["field"], "rotation")
        self.assertNotIn("rotation_Pitch", self.events("sample")[0])

    def test_schema_summaries_distinguish_empty_from_failure(self):
        self.lua.execute("class.ForEachProperty = function() end; tick()")
        summary = next(record for record in self.events("schema_summary") if record["kind"] == "property")
        self.assertEqual(summary["count"], 0)
        self.assertTrue(summary["complete"])

    def test_does_not_sample_remote_or_destroyed_pawn(self):
        self.lua.execute("local_controlled = false; tick(); clock = clock + 1; local_controlled = true; pawn_valid = false; tick()")
        self.assertEqual(self.events("sample"), [])
        self.assertEqual(len(self.events("context")), 2)

    def test_rate_limit_and_capture_end(self):
        self.lua.execute("for i = 1, 50 do tick() end")
        self.assertEqual(len(self.events("sample")), 1)
        self.lua.execute("for i = 1, 599 do clock = clock + 1; tick() end; tick()")
        self.assertEqual(len(self.events("sample")), 600)
        self.assertEqual(len(self.events("end")), 1)
        self.assertTrue(self.lua.globals().closed)

    def test_unavailable_getter_is_logged_once(self):
        self.lua.execute("pawn.GetVelocity = function() error('not exposed') end; tick(); clock = clock + 1; tick()")
        self.assertEqual(len(self.events("read_error")), 1)
        self.assertEqual(len(self.events("sample")), 2)
        self.assertNotIn("velocity_X", self.events("sample")[0])

    def test_core_failure_stops_collection(self):
        self.lua.execute("FindAllOf = function() error('engine unavailable') end; tick(); tick()")
        self.assertEqual(len(self.events("fatal")), 1)
        self.assertTrue(self.lua.globals().closed)


if __name__ == "__main__":
    unittest.main()
