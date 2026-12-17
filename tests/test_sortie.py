"""Two Lua runtimes, separate worlds and clocks, connected by real encoded packets."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / ".devtools"))
from lupa.lua54 import LuaRuntime


class Client:
    def __init__(self, role):
        self.lua = LuaRuntime(unpack_returned_tuples=True, encoding=None)
        self.g = self.lua.globals()
        self.g.role = role
        self.g.wire = self.lua.execute((ROOT/"steamflight/wire.lua").read_bytes())
        self.g.module = self.lua.execute((ROOT/"steamflight/sortie.lua").read_bytes())
        self.g.hangar = self.lua.execute((ROOT/"steamflight/hangar.lua").read_bytes())
        self.lua.execute(b"""
        mission=25;plane=21010;phase="H";paused=false;changes=0;now=role*50000;seq=0
        local function object(id)
            return {IsValid=function()return true end,GetAddress=function()return id end,
                GetFullName=function()return "Widget /Game/Local" end}
        end
        pc=object(3)
        function pc:IsActorBeingDestroyed()return false end
        world=object(4)
        function world:GetFullName()
            if phase=="L" then return "World /Game/Maps/Ingame/Mission0"..mission.."/PL_Mission" end
            if phase=="M" then return "World /Game/Maps/Menu/PL_MainMenu" end
            return "World /Game/Maps/Hangar/PL_Hangar003.PL_Hangar003"
        end
        function pc:GetWorld()return world end
        local function widget(phaseName)
            local ui=object(5)
            function ui:GetOwningPlayer()return pc end
            function ui:IsVisible()return phase==phaseName end
            function ui:IsInViewport()return true end
            return ui
        end
        function FindAllOf(name)
            if name=="LivePlayerController" then return {pc} end
            if name=="LiveMenuHangarStandbyWidget" then return {widget("H")} end
            if name=="LiveMenuHangarSortieWidget" then return {widget("S")} end
            return {}
        end
        gameplay={}
        function gameplay:GetGameInstance()return {MissionConfig={MissionID=mission},HangarManager_={PlayerPlane={PlaneID=plane}}} end
        function gameplay:IsGamePaused()return paused end
        function gameplay:SetGamePaused(controller,value)
            assert(controller==pc);changes=changes+1;paused=value;return true
        end
        local system={Conv_ObjectToSoftObjectReference=function(_,o)return o end,
            Conv_SoftObjectReferenceToObject=function(_,o)return o end}
        gate=module.new(gameplay,function(k,v)if k=="sortie_error" then error(v) end end,hangar,system)
        function step(other,age)
            now=now+150;seq=seq+1
            local peer=other and assert(wire.decode(other)) or {}
            peer.sent_ms=now-age
            local world,aircraft=gate:tick({role=role,status=status or 0,now_ms=now,packet=peer},false,math.floor(now/1000))
            return wire.encode({world=world,aircraft=aircraft,sequence=seq,nonce=role+30})
        end
        """)
        self.packet = None

    def tick(self, other, age=0):
        self.packet = self.g.step(other,age)

    def state(self):
        return self.g.wire.decode(self.packet).world


class SortieTests(unittest.TestCase):
    def setUp(self):
        self.a,self.b=Client(1),Client(2)
        self.exchange(5)

    def exchange(self,count,age=0):
        for _ in range(count):
            a,b=self.a.packet,self.b.packet
            self.a.tick(b,age)
            self.b.tick(a,age)

    def test_real_menu_stack_and_player_slot_before_next_network_sample(self):
        self.a.lua.execute(b"""
        local function array(values)
            values.GetArrayNum=function()return #values end
            return values
        end
        local function group(planeId)
            return {IsValid=function()return true end,GetFullName=function()return "LiveHangarDisplayGroup /Game/" end,
                GetPlaneID=function()return planeId end}
        end
        player={running=true,GetAddress=function()return 333 end,IsValid=function()return true end,
            IsPlaying=function(self)return self.running end,IsPaused=function(self)return not self.running end,
            Pause=function(self)self.running=false end,Play=function(self)self.running=true end}
        world.AuthorityGameMode={GroupSlotList=array({{GroupActor=group(21010)},{GroupActor=group(37010)}}),
            SequenceOperator={LevelSequenceActor={IsValid=function()return true end,SequencePlayer=player}}}
        function gameplay:GetGameInstance()return {} end
        local function menu(page)
            return {Menu={IsValid=function()return true end,
                GetFullName=function()return 'WBP_Menu_Hangar_'..page..'_C /Game/Menu' end}}
        end
        local stack=array({menu("Top"),menu("Standby")})
        local title={IsValid=function()return true end,GetFullName=function()return "Title" end,
            MissionNumberTextBlock={GetText=function()return {ToString=function()return "MISSION 20" end}end}}
        function StaticFindObject()
            return {IsValid=function()return true end,GetWorldSubsystem=function()return {MenuStack={StackMenus=stack},MissionTitlePlayer={TitleWidget=title}} end}
        end
        step(nil,0)
        assert(not paused)
        stack[3]=menu("Sortie")
        local data,selected=gate:tick({role=1,status=0,now_ms=now,packet={}},false,math.floor(now/1000))
        assert(selected==21010 and data:find("^AC8H1:S:21:") and paused and not player.running)
        """)
        self.a.g.role=0
        self.exchange(2)
        self.assertFalse(self.a.g.paused)
        self.assertTrue(self.a.g.player.running)

    def test_scenario_requires_unique_sublevel(self):
        self.a.lua.execute(b"""
        function list(path)
            return {{AssetPath={PackageName={ToString=function()return path end}}}, GetArrayNum=function()return 1 end}
        end
        local path="/Game/Maps/Hangar/Lighting_20"
        world.AuthorityGameMode={HangarLevelData={ScenarioSubLevelList=list(path)}}
        local map={}
        function map:ForEach(fn)
            fn({get=function()return 21 end},{get=function()return {HangarSubLevelList=list(path)} end})
            fn(22,{HangarSubLevelList=list(other)})
        end
        function gameplay:GetGameInstance()return {InformationManager_={MissionDataMap_=map}} end
        other="/Game/Maps/Hangar/Lighting_21"
        assert(hangar.readMission(pc,world,gameplay)==21)
        other=path
        assert(hangar.readMission(pc,world,gameplay)==nil)
        """)

    def test_caption_is_display_number_not_internal_number(self):
        self.a.lua.execute("""
        function gameplay:GetGameInstance()return {} end
        local old=FindAllOf
        function FindAllOf(name)
            if name~="TextBlock" then return old(name) end
            return {{IsValid=function()return true end,GetFullName=function()return "TextBlock Hangar.MissionNumberTextBlock" end,
                IsVisible=function()return true end,GetOwningPlayer=function()return pc end,
                GetText=function()return {ToString=function()return title end} end}}
        end
        for name,id in pairs({["Prologue"]=1,["01"]=2,["MISSION 20"]=21,["序章"]=1}) do
            title=name;assert(hangar.readMission(pc,world,gameplay)==id)
        end
        title="PL_Hangar003";assert(hangar.readMission(pc,world,gameplay)==nil)
        """.encode())

    def test_unknown_plane_blocks_until_both_have_made_a_selection(self):
        self.a.g.plane=self.b.g.plane=0
        self.exchange(6)
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(15)
        self.assertTrue(self.a.g.paused and self.b.g.paused)

    def test_load_mismatch_after_mutual_confirmation_blocks_both(self):
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(12)
        self.a.g.phase=self.b.g.phase=b"L"
        self.b.g.mission=21
        self.exchange(12)
        self.assertTrue(self.a.g.paused and self.b.g.paused)
        self.assertTrue(self.b.state().startswith(b"AC8H1:X:21:"))

    def test_two_presses_then_both_loaded(self):
        self.assertTrue(self.a.state().startswith(b"AC8H1:H:25:"))
        self.a.g.phase=b"S"
        self.exchange(20)
        self.assertTrue(self.a.g.paused)
        self.assertFalse(self.b.g.paused)
        self.b.g.phase=b"S"
        self.exchange(10)
        self.assertFalse(self.a.g.paused or self.b.g.paused)
        self.a.g.phase=b"L"
        self.exchange(20)
        self.assertTrue(self.a.g.paused)
        self.b.g.phase=b"L"
        self.exchange(12)
        self.assertFalse(self.a.g.paused or self.b.g.paused)
        self.assertEqual((self.a.g.changes,self.b.g.changes),(4,4))

    def test_different_mission_blocks_both_even_if_aircraft_matches(self):
        self.b.g.mission=24
        self.exchange(6)
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(60)
        self.assertTrue(self.a.g.paused and self.b.g.paused)
        self.assertTrue(self.b.state().startswith(b"AC8H1:S:24:"))

    def test_unknown_never_matches_unknown(self):
        self.a.g.mission=self.b.g.mission=0
        self.exchange(6)
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(20)
        self.assertTrue(self.a.g.paused and self.b.g.paused)

    def test_return_to_standby_invalidates_old_ready(self):
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(3)
        old=self.b.packet
        self.a.g.phase=b"H"
        self.exchange(3)
        self.assertFalse(self.a.g.paused)
        self.a.g.phase=b"S"
        for _ in range(15):self.a.tick(old)
        self.assertTrue(self.a.g.paused)

    def test_map_fallback_rechecks_actual_mission(self):
        self.a.g.phase=self.b.g.phase=b"L"
        self.b.g.mission=24
        self.exchange(20)
        self.assertTrue(self.a.g.paused and self.b.g.paused)
        self.a.g.role=0
        self.exchange(3)
        self.assertFalse(self.a.g.paused)

    def test_changing_to_matching_mission_requires_another_press(self):
        self.b.g.mission=24
        self.exchange(5)
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(6)
        self.b.g.mission=25
        self.exchange(12)
        self.assertTrue(self.a.g.paused and self.b.g.paused)
        self.assertTrue(self.b.state().startswith(b"AC8H1:X:25:"))
        self.b.g.phase=b"H"
        self.exchange(6)
        self.b.g.phase=b"S"
        self.exchange(12)
        self.assertFalse(self.a.g.paused or self.b.g.paused)

    def test_confirmation_requires_fresh_packets(self):
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(3)
        for age in range(150,2100,150):
            self.a.tick(self.b.packet,age)
        self.assertTrue(self.a.g.paused)

    def test_map_load_cannot_substitute_for_sortie(self):
        self.a.g.phase=b"S"
        self.exchange(5)
        self.b.g.phase=b"L"
        self.exchange(10)
        self.assertTrue(self.a.g.paused)
        self.assertTrue(self.b.g.paused)
        self.assertTrue(self.b.state().startswith(b"AC8H1:X:"))
        self.a.g.phase=b"L"
        self.exchange(15)
        self.assertTrue(self.a.g.paused and self.b.g.paused)

    def test_no_release_for_stale_data_or_wrong_plane(self):
        self.b.g.plane=37010
        self.exchange(6)
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(20)
        self.assertTrue(self.a.g.paused and self.b.g.paused)
        self.a.g.phase=self.b.g.phase=b"H"
        self.b.g.plane=21010
        self.exchange(6)
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(3)
        self.exchange(20,age=1501)
        self.assertTrue(self.a.g.paused and self.b.g.paused)

    def test_never_unpauses_an_external_pause_or_touches_solo(self):
        self.a.g.paused=True
        self.b.g.role=0
        self.a.g.phase=self.b.g.phase=b"S"
        self.exchange(10)
        self.a.g.role=0
        self.exchange(4)
        self.assertTrue(self.a.g.paused)
        self.assertEqual((self.a.g.changes,self.b.g.changes),(0,0))
