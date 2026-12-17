import json
from pathlib import Path
import subprocess
import sys
import unittest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/".devtools"))
from lupa.lua54 import LuaRuntime
from test_flight_lab import ENGINE


class WireTests(unittest.TestCase):
    def setUp(self):
        self.lua=LuaRuntime(unpack_returned_tuples=True,encoding=None)
        self.wire=self.lua.execute((ROOT/"steamflight/wire.lua").read_text(encoding="utf-8"))

    def test_native_encoder_lua_decoder(self):
        path=ROOT/"native/build/wire-native.bin"
        subprocess.run([str(ROOT/"native/build/protocol_test.exe"),"--emit",str(path)],check=True,capture_output=True)
        packet=self.wire.decode(path.read_bytes())
        self.assertEqual(packet.x,2000000.125)
        self.assertEqual(packet.pitch,-4.25)
        self.assertEqual(packet.callsign,b"BlueAngel")
        self.assertEqual(packet.zone,2)
        self.assertEqual(packet.world,b"/Game/Maps/Ingame/Mission030.PL_Mission030")

    def test_lua_encoder_native_decoder(self):
        packet=self.lua.table_from({b"active":True,b"generation":3,b"sequence":8,b"world":b"/Game/Maps/Ingame/Mission030.PL_Mission030",
            b"game_time":1.2,b"x":-123.125,b"y":2000000,b"z":50000,b"pitch":-15,b"yaw":179,b"roll":90})
        packet.zone=2
        data=self.wire.encode(packet);self.assertEqual(len(data),300)
        path=ROOT/"native/build/wire-lua.bin";path.write_bytes(data)
        subprocess.run([str(ROOT/"native/build/protocol_test.exe"),"--validate",str(path)],check=True,capture_output=True)

    def test_callsign_validation(self):
        for value in (b"", b"X", b"NightFalcOnZ"):
            data=self.wire.encode(self.lua.table_from({b"callsign":value}))
            self.assertEqual(self.wire.decode(data).callsign,value)
        for bad in (b"12",b"X X",b"X"*13,b"a\0b",b"@", "呼号".encode()):
            with self.assertRaises(Exception):self.wire.encode(self.lua.table_from({b"callsign":bad}))

    def test_truncated_corrupted_and_missing_pose_rejected(self):
        data=self.wire.encode(self.lua.table())
        self.assertIsNone(self.wire.decode(data[:-1]))
        self.assertIsNone(self.wire.decode(data[:80]+bytes([data[80]^1])+data[81:]))
        with self.assertRaises(Exception):self.wire.encode(self.lua.table_from({b"active":True}))
        self.assertEqual(self.wire.crc(b"123456789"),0xcbf43926)
        with self.assertRaises(Exception):self.wire.encode(self.lua.table_from({b"zone":2}))


class SteamFlightLifecycleTests(unittest.TestCase):
    def setUp(self):
        self.lua=LuaRuntime(unpack_returned_tuples=True)
        self.lua.execute(ENGINE)
        for key,path in (("wireSource",ROOT/"steamflight/wire.lua"),
                         ("sortieSource",ROOT/"steamflight/sortie.lua"),
                         ("hangarSource",ROOT/"steamflight/hangar.lua"),
                         ("hudSource",ROOT/"steamflight/hud.lua"),
                         ("coopSource",ROOT/"steamflight/coop.lua"),
                         ("historySource",ROOT/"ue4ss/AC8CoopFlightLab/Scripts/history.lua"),
                         ("proxySource",ROOT/"ue4ss/AC8CoopFlightLab/Scripts/proxy.lua")):
            self.lua.globals()[key]=path.read_text(encoding="utf-8")
        self.lua.execute(r'''
        wire=assert(load(wireSource))();files={};remoteSequence=0
        dofile=function(path)
            if path:match('wire.lua$')then return wire end
            if path:match('sortie.lua$')then return assert(load(sortieSource))()end
            if path:match('hangar.lua$')then return assert(load(hangarSource))()end
            if path:match('hud.lua$')then return assert(load(hudSource))()end
            if path:match('coop.lua$')then return assert(load(coopSource))()end
            if path:match('history.lua$')then return assert(load(historySource))()end
            if path:match('proxy.lua$')then return assert(load(proxySource))()end
            error(path)
        end
        io.open=function(path,mode)
            if mode=='rb'and not files[path]then return nil end
            if mode~='rb'then files[path]=mode=='a'and(files[path]or'')or'' end
            return{
                write=function(self,bytes)files[path]=files[path]..bytes;return self end,
                read=function(self,count)return files[path]:sub(1,count)end,
                close=function()return true end,flush=function()return true end,
            }
        end
        package.loadlib=function(path,name)assert(name=='Ac8SteamStart');return function()end end
        Key.F6=117;RegisterKeyBind=function(key,fn)assert(key==117);roomKey=fn end
        source.PlaneTypeID=21
        types['/Script/Engine.Default__GameplayStatics'].GetRealTimeSeconds=function()return gameTime end
        ''')

    def start(self):
        script=(ROOT/"steamflight/main.lua").read_text(encoding="utf-8")
        self.lua.execute(script,name="@/mod/Scripts/main.lua")
        self.lua.execute(r'''
        function inject(status,ack,worldOverride)
            local p=assert(wire.decode(files['/mod/Scripts/../local.state']))
            remoteSequence=remoteSequence+1
            local now=100000+math.floor(gameTime*1000)
            local remote={active=true,nonce=99,sequence=remoteSequence,generation=4,aircraft=21,
                sent_ms=now,game_time=gameTime,world=worldOverride or'/Game/Maps/Ingame/Mission030.PL_Mission030',
                x=gameTime*40000,y=15000,z=100000,pitch=3,yaw=0,roll=5}
            local bytes=string.pack('<I8I4I8I4I4',now,status,ack or p.sequence,roomRole or 1,supply or 0)..wire.encode(remote)
            files['/mod/Scripts/../remote.state']=bytes..string.pack('<I4',wire.crc(bytes))
        end
        function exchange(frames,status,ack)
            for i=1,frames do fly(1);if i%3==0 then inject(status or 8,ack)end end
        end
        ''')

    def test_no_peer_never_creates_echo(self):
        self.start();self.lua.execute("fly(60)")
        self.assertEqual(self.lua.globals().created,0)

    def test_hangar_state_reaches_native_ipc_and_cannot_create_a_plane(self):
        self.start()
        self.lua.execute("""
        function world:GetFullName()return 'World /Game/Maps/Hangar/PL_Hangar003.PL_Hangar003' end
        local pc=makeSource()
        pc.Pawn=nil
        local original=FindAllOf
        FindAllOf=function(kind)
            if kind=='LivePlayerController' then return {pc} end
            return original(kind)
        end
        local gp=types['/Script/Engine.Default__GameplayStatics']
        function gp:GetGameInstance()
            return {MissionConfig={MissionID=25},HangarManager_={PlayerPlane={PlaneID=21010}}}
        end
        exchange(45,0)
        hangar=assert(wire.decode(files['/mod/Scripts/../local.state']))
        """)
        self.assertTrue(self.lua.globals().hangar.world.startswith("AC8H1:H:25:"))
        self.assertEqual(self.lua.globals().hangar.aircraft,21010)
        self.assertFalse(self.lua.globals().hangar.active)
        self.assertEqual(self.lua.globals().created,0)

    def test_connected_stream_renders_then_stale_bridge_clears(self):
        self.start();self.lua.execute("exchange(90)")
        self.assertEqual(self.lua.globals().created,1)
        self.lua.execute("fly(60)")
        self.assertEqual(self.lua.globals().destroyed,1)

    def test_local_generation_fence_blocks_old_stream(self):
        self.start();self.lua.execute("exchange(60,8,0)")
        self.assertEqual(self.lua.globals().created,0)

    def test_guest_zone_and_markers_from_live_objects_only(self):
        self.start()
        self.lua.execute("""
        roomRole=2; supply=3; source.Faction=1
        local ctl={IsValid=function()return true end}
        function ctl:ProjectWorldLocationToScreen(pos,out,relative)
            assert(relative==false)
            if pos.Z<0 then return false end
            out.X=pos.Y/100;out.Y=pos.Z/100;return true
        end
        function source:GetController()return ctl end
        local function ai(id,team,z)
            local obj=makeSource();obj.Faction=team;obj.bShowHUDBox=true
            function obj:K2_GetActorLocation()return {X=1,Y=id*100,Z=z} end
            return obj
        end
        friendly=ai(420,1,60000)
        local hostile=ai(73,2,20000)
        local hidden=ai(75,1,20000);hidden.bHidden=true
        local behind=ai(81,1,-100)
        local offworld=ai(90,1,10000)
        function offworld:GetWorld()return world.AuthorityGameMode end
        local volume=makeSource();volume.bEnableCollision=true;volume.bTestPlayer=true
        inside=true
        volume.InsideGameObjects={source,GetArrayNum=function()return inside and 1 or 0 end}
        function source:IsOverlappingActor()return false end
        local original=FindAllOf
        FindAllOf=function(kind)
            if kind=='LiveReturnVolume' then return {volume} end
            if kind=='LiveAIWingmanPlane' then return {friendly} end
            if kind=='LiveAIPlane' then return {offworld,hostile,hidden,behind,friendly} end
            return original(kind)
        end
        function zone()return wire.decode(files['/mod/Scripts/../local.state']).zone end
        function points()
            local bytes=files['/mod/Scripts/../markers.state']
            assert(#bytes==160 and string.unpack('<I4',bytes,-4)==wire.crc(bytes:sub(1,-5)))
            return string.unpack('<I8I8I4i4i4i4i4i4i4',bytes)
        end
        exchange(60)
        """)
        self.assertEqual(self.lua.eval("zone()"),2)
        self.assertEqual(self.lua.eval("points()")[:-1],(20,99,4,150,1000,-1,-1,-1,-1))
        log=self.lua.eval("files['/mod/Scripts/../steamflight-test.log']")
        self.assertIn("room_role guest",log)
        self.assertIn("supply_preview together",log)
        self.assertIn("alive=1 policy=guest_no_personal_wingmen",log)
        self.lua.execute("inside=false;friendly.valid=false;exchange(3)")
        self.assertEqual(self.lua.eval("zone()"),1)
        self.assertEqual(self.lua.eval("points()")[5:7],(-1,-1))
        self.lua.execute("exchange(12,6)")
        self.assertEqual(self.lua.eval("zone()"),0)
        self.assertEqual(self.lua.globals().destroyed,1)

    def test_mission024_replay_filters_return_sequence_and_recovers(self):
        capture=ROOT/"reports/runtime-v4-probe-20261216-204608.jsonl"
        rows=[json.loads(line) for line in capture.read_text(encoding="utf-8").splitlines()]
        volumes={r["wall_time"]:r for r in rows if r.get("kind")=="LiveReturnVolume" and r["event"]=="coop_actor"}
        self.start()
        self.lua.execute("""
        volume=makeSource()
        local original=FindAllOf
        FindAllOf=function(kind)
            if kind=='LiveReturnVolume' then return {volume} end
            return original(kind)
        end
        function replay(movement,enabled,testing,inside,overlap)
            source.bEnableMovmentInput=movement
            volume.bEnableCollision=enabled;volume.bTestPlayer=testing
            volume.InsideGameObjects={source,GetArrayNum=function()return inside and 1 or 0 end}
            function source:IsOverlappingActor()return overlap end
            exchange(21)
            local packet=wire.decode(files['/mod/Scripts/../local.state'])
            return packet.active,packet.zone
        end
        """)
        actual=[]
        for row in rows:
            if row["event"]!="sample":continue
            v=volumes.get(row["wall_time"],{})
            actual.append(self.lua.globals().replay(row["movement"],v.get("enabled"),v.get("tests_player"),
                                                   v.get("player_inside"),v.get("overlap")))
        # The first controllable sample still awaits the new local generation's ack.
        self.assertEqual(actual,[(False,0)]*5+[(True,0)]+[(True,1)]*61+[(True,2)]+[(False,0)]*23+[(True,1)]*16)
        self.assertEqual(self.lua.globals().created,2)
        log=self.lua.eval("files['/mod/Scripts/../steamflight-test.log']")
        self.assertIn("local_return return_sequence",log)

    def test_invalid_disabled_or_predicted_volume_cannot_make_player_ready(self):
        self.lua.execute("""
        local system=types['/Script/Engine.Default__KismetSystemLibrary']
        c=assert(load(coopSource))().new(system,logger,wire)
        volume=makeSource();volume.bEnableCollision=true;volume.bTestPlayer=true
        local other=makeSource()
        other.GameObjectId=18;source.GameObjectId=18
        local function array(obj)return {obj,GetArrayNum=function()return 1 end} end
        volume.InsideFutureGameObjects=array(source);volume.InsideGameObjects=array(other)
        function source:IsOverlappingActor()return true end
        FindAllOf=function()return {volume} end
        """)
        self.assertEqual(self.lua.eval("c:zone(source,1)"),1)
        self.lua.execute("volume.InsideGameObjects[1].valid=false")
        self.assertEqual(self.lua.eval("c:zone(source,1)"),0)
        self.lua.execute("volume.InsideGameObjects[1]=source;volume.bEnableCollision=false")
        self.assertEqual(self.lua.eval("c:zone(source,1)"),0)

    def test_only_peer_is_projected_even_with_visible_wingmen(self):
        self.lua.execute("""
        local c=assert(load(coopSource))().new(types['/Script/Engine.Default__KismetSystemLibrary'],logger,wire)
        local ctl={IsValid=function()return true end}
        function source:GetController()return ctl end
        function ctl:ProjectWorldLocationToScreen(pos,out)out.X=pos.X;out.Y=pos.Y;return true end
        source.Faction=1
        local all,wings={},{}
        for i=1,25 do
            local ai=makeSource()
            ai.GameObjectId=18;ai.Faction=1;ai.bShowHUDBox=true;ai.bIsAnimationPlane=i==22
            function ai:K2_GetActorLocation()return {X=i,Y=8,Z=2} end
            if i>=22 then wings[#wings+1]=ai end
            table.insert(all,ai)
        end
        aiScans=0
        FindAllOf=function(kind)aiScans=aiScans+1;return kind=='LiveAIWingmanPlane' and wings or all end
        local bytes=c:markers(source,pose,1,5,{nonce=8,generation=3})
        ids={}
        for i=1,16 do ids[i]=string.unpack('<i4',bytes,29+(i-1)*8) end
        """)
        self.assertEqual(list(self.lua.globals().ids.values()),[-1]*16)
        self.assertEqual(self.lua.globals().aiScans,0)

    def test_unavailable_optional_apis_do_not_stop_flight(self):
        self.start()
        self.lua.execute("""
        local fallback=FindAllOf
        FindAllOf=function(kind)
            if kind=='LiveReturnVolume' then error('not available') end
            return fallback(kind)
        end
        exchange(90)
        """)
        log=self.lua.eval("files['/mod/Scripts/../steamflight-test.log']")
        self.assertEqual(log.count("projection_error"),1)
        self.assertEqual(log.count("return_volume_error"),1)
        self.assertEqual(self.lua.globals().created,1)
        self.assertEqual(self.lua.globals().destroyed,0)

    def test_wrong_mission_hides_remote(self):
        self.start();self.lua.execute("exchange(60);inject(8,nil,'/Game/Maps/Ingame/Mission021.PL_Mission021');fly(3)")
        self.assertEqual(self.lua.globals().destroyed,1)

    def pause_fixture(self):
        self.start()
        self.lua.execute("""
        gameplay=types['/Script/Engine.Default__GameplayStatics']
        paused=true;unpauses=0;menu=makeSource();menuName='WBP_InGame_Pause_000_C'
        function menu:GetFullName()return menuName..' /Test.Pause_1' end
        function menu:GetOwningPlayerPawn()return owner or source end
        function menu:IsVisible()return not hidden end
        function menu:IsInViewport()return not detached end
        function gameplay:IsGamePaused(pawn)assert(pawn==source);return paused end
        function gameplay:SetGamePaused(pawn,value)
            assert(pawn==source and value==false)
            unpauses=unpauses+1
            if denied then return false end
            paused=false;return true
        end
        local original=FindAllOf
        FindAllOf=function(kind)
            if kind=='UserWidget' then return {menu} end
            return original(kind)
        end
        """)

    def test_pause_menu_resumes_only_game_clock_and_can_reopen(self):
        self.pause_fixture()
        self.lua.execute("exchange(60)")
        self.assertEqual(self.lua.globals().unpauses,1)
        self.assertTrue(self.lua.eval("menu:IsVisible() and not paused"))
        self.lua.execute("roomRole=2;paused=true;exchange(45)")
        self.assertEqual(self.lua.globals().unpauses,2)
        self.assertIn("pause_clock advanced",self.lua.eval("files['/mod/Scripts/../steamflight-test.log']"))

    def test_nonflight_and_unrelated_pauses_are_untouched(self):
        for setup in ("roomRole=0","hidden=true","detached=true","owner=makeSource()",
                      "menuName='WBP_CinematicsPause_C'","source.bIsReplayMode=true",
                      "source.bEnableMovmentInput=false","exchange(24,6);paused=false",
                      "paused=false;exchange(30);paused=true;fly(12);paused=false"):
            with self.subTest(setup=setup):
                self.pause_fixture()
                self.lua.execute(setup+";exchange(60)")
                self.assertEqual(self.lua.globals().unpauses,0)

    def test_denied_pause_request_is_not_repeated_or_fatal(self):
        self.pause_fixture()
        self.lua.execute("denied=true;exchange(90)")
        self.assertEqual(self.lua.globals().unpauses,1)
        self.assertIn("pause_menu rejected",self.lua.eval("files['/mod/Scripts/../steamflight-test.log']"))

    def test_pose_stream_survives_missing_pause_api_and_reports_a_frozen_clock(self):
        self.pause_fixture()
        self.lua.execute("function gameplay:GetTimeSeconds()return 1 end;exchange(60)")
        self.assertIn("pause_clock still_frozen",self.lua.eval("files['/mod/Scripts/../steamflight-test.log']"))
        self.lua.execute("gameplay.IsGamePaused=nil;exchange(60)")
        log=self.lua.eval("files['/mod/Scripts/../steamflight-test.log']")
        self.assertEqual(log.count("pause_api_error"),1)
        self.assertEqual(self.lua.globals().destroyed,0)
        self.assertEqual(self.lua.globals().created,1)

    def test_deferred_leave_does_not_disable_next_connection(self):
        self.start();self.lua.execute("exchange(60);deferDestroy=true;inject(6);fly(3);flushDestroy();exchange(60)")
        self.assertEqual(self.lua.globals().created,2)

    def test_guest_disconnect_finishes_deferred_cleanup_without_rejoining(self):
        self.start()
        self.lua.execute("""
        roomRole=2;exchange(60)
        deferDestroy=true;inject(6);fly(3)
        roomRole=0;inject(1);flushDestroy();fly(60)
        """)
        log=self.lua.eval("files['/mod/Scripts/../steamflight-test.log']")
        self.assertEqual(log.count("destroy_requested"),1)
        self.assertEqual(log.count("cleared "),1)
        self.assertEqual(self.lua.globals().created,1)

    def test_render_diagnostics_distinguish_unavailable_false_and_true(self):
        self.start()
        self.lua.execute("""
        exchange(60)
        actors[1].WasRecentlyRendered=function()return false end
        exchange(30)
        actors[1].WasRecentlyRendered=function(self,tolerance)return tolerance==.25 end
        exchange(30)
        """)
        log=self.lua.eval("files['/mod/Scripts/../steamflight-test.log']")
        for value in ("unknown","false","true"):
            self.assertIn("recent_render="+value,log)
        self.assertIn("range_m=",log)
        self.assertEqual(self.lua.globals().destroyed,0)

    def test_room_key_writes_crc_protected_request(self):
        self.start()
        self.assertTrue(self.lua.execute("roomKey();local s=files['/mod/Scripts/../ui.request'];return #s==12 and string.unpack('<I4',s,9)==wire.crc(s:sub(1,8))"))


if __name__=="__main__":unittest.main()
