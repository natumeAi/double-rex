"""Game-thread HUD regression tests against the reflected UE component API."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / ".devtools"))
from lupa.lua54 import LuaRuntime


class HudTests(unittest.TestCase):
    def setUp(self):
        self.lua=LuaRuntime(unpack_returned_tuples=True)
        self.lua.globals().module=self.lua.execute((ROOT/"steamflight/hud.lua").read_text(encoding="utf8"))
        self.lua.execute("""
        local function stub()end
        objects={};events={};components={};widgets={}
        local function object(fields)
            local o=fields or {}
            o.id=#objects+1;objects[o.id]=o
            function o:IsValid()return true end
            function o:GetAddress()return self.id end
            function o:GetClass()return self.kind end
            function o:IsA(c)return self.kind==c.kind end
            function o:IsVisible()return self.visible~=false end
            function o:SetVisibility(v)self.visible=v end
            function o:K2_GetComponentLocation()return self.pos end
            function o:K2_SetWorldLocationAndRotation(pos)self.pos=pos end
            function o:K2_SetText(t)self.caption=t end
            function o:SetText(t)self.caption=t end
            function o:SetPosition(v)self.pos=v end
            function o:SetBrushFromTexture(v)self.texture=v end
            function o:SetRenderTransformAngle(a)self.heading=a end
            function o:SetRenderOpacity(v)self.opacity=v end
            function o:GetParent()return self.parent end
            function o:RemoveFromParent()self.parent=nil end
            function o:GetLocalSize()return {X=400,Y=400}end
            function o:GetViewportSize()return {X=1920,Y=1080}end
            function o:AddChildToCanvas(child)
                child.parent=self;child.Slot=object();return child.Slot
            end
            for _,k in ipairs({"SetCastShadow","SetMobility","SetCollisionEnabled","SetGenerateOverlapEvents",
                "SetComponentTickEnabled","SetHiddenInGame","GetRelativeTransform","K2_GetComponentRotation",
                "SetXScale","SetYScale","SetWorldScale3D","K2_GetComponentScale","SetTextRenderColor",
                "SetWorldSize","SetFont","SetTextMaterial","SetHorizontalAlignment","SetVerticalAlignment",
                "SetMaterial","GetCachedGeometry","SetSize","SetAlignment","SetZOrder","SetColorAndOpacity",
                "SetAutoSize","SetRenderTransformPivot","SetRenderScale"}) do o[k]=stub end
            return o
        end
        function StaticFindObject(path)return object({kind=path})end
        function StaticConstructObject(cls)
            local widget=object({kind=cls.kind,Font={Size=12}})
            widgets[#widgets+1]=widget
            return widget
        end
        function FText(v)return v end
        system={Conv_ObjectToSoftObjectReference=function(_,o)return o.id end,
                Conv_SoftObjectReferenceToObject=function(_,id)return objects[id]end}
        actor=object()
        function actor:AddComponentByClass(kind)
            local c=object({kind=kind,Elements={GetArrayNum=function(self)return #self end}})
            function c:AddElement(mat)self.Elements[1]={Material=mat}end
            components[#components+1]=c
            return c
        end
        original=object({ContainerBox=object({kind="box",pos={X=500,Y=60,Z=20},
            Elements={{Material=object(),BaseSizeX=45,BaseSizeY=45}}}),
            ObjectCallsignText=object({kind="label",pos={X=500,Y=80,Z=30},caption="TASHA"})})
        wing=object({kind="/Script/Live.LiveAIWingmanPlane"})
        local targets={ForEach=function(_,fn)
            fn({get=function()return wing end},{get=function()return original end})
        end}
        map=object({kind="/Script/Live.LiveMiniMapRadarWidget",MiniMapExtent=10000,bAlignCanvasToPlayer=true,
            IconDrawCanvasPanel=object()})
        layer=object({IconTextureOtherPlayer=object(),MiniMapBattleWidget=map})
        hud=object({TargetContainerManager={TargetContainers=targets},MainMiniMapLayerWidget=layer,
            WorldToScreenDrawCanvas=object()})
        pc={MyHUD=hud,PlayerCameraManager={GetCameraLocation=function()return {X=0,Y=0,Z=0}end,
            GetCameraRotation=function()return {Yaw=0,pitch=0}end}}
        function pc:ProjectWorldLocationToScreen(pos,screen)screen.X=500;screen.Y=400;return pos.X>0 end
        pawn={GetController=function()return pc end,K2_GetActorLocation=function()return {X=0,Y=0,Z=0}end,
            K2_GetActorRotation=function()return {Yaw=0}end}
        pose={x=500000,y=200000,z=100000,yaw=30}
        overlay=module.new(system,function(k,v)events[k]=v end)
        function tick(call)
            overlay:tick(pawn,actor,pose,call or "Fox",50)
            for k,v in pairs(events)do if k:find("error") then error(v)end end
        end
        """)

    def test_native_material_offset_name_change_and_removal(self):
        self.lua.execute("""
        tick()
        assert(events.native_frame=="wingman_material" and #components==2)
        assert(components[1].Elements[1].Material==original.ContainerBox.Elements[1].Material)
        assert(components[1].pos.Y==200 and components[2].pos.Y==220 and components[2].caption=="Fox")
        tick("Ace")
        assert(#components==2 and components[2].caption=="Ace")
        assert(original.ObjectCallsignText.caption=="TASHA" and #widgets==1)
        overlay:reset()
        assert(not components[1].visible and not components[2].visible and not widgets[1].parent)
        """)

    def test_radar_tracks_range_and_heading_behind_camera(self):
        self.lua.execute("""
        tick()
        local icon=widgets[1]
        assert(icon.texture==layer.IconTextureOtherPlayer and icon.parent==map.IconDrawCanvasPanel)
        assert(icon.Slot.pos.X==240 and icon.Slot.pos.Y==100 and icon.heading==30)
        pose.x=-2000000;tick()
        assert(not components[1].visible and icon.Slot.pos.Y>380 and icon.opacity==.65)
        map.visible=false;tick();assert(not icon.parent)
        local x,y,angle=module.radarOffset(0,500,90,180,1000,400,400,12)
        assert(math.abs(x)<.001 and y==-100 and angle==90)
        """)

    def test_no_wingman_uses_same_hud_without_stacking(self):
        self.lua.execute("""
        original.bHidden=true;tick()
        assert(#components==0 and events.hud_fallback=="hud_canvas" and #widgets==10)
        tick("Solo");assert(#widgets==10 and widgets[9].caption=="Solo")
        original.bHidden=false;tick()
        assert(#components==2 and components[1].visible and #widgets==10)
        for i=1,9 do assert(not widgets[i].parent) end
        hud.bShowHUD=false;tick()
        assert(not components[1].visible and not widgets[10].parent)
        """)
