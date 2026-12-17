-- Game thread only. Never insert a visual Actor into the game's live target
-- or AI lists. Use the wingman's billboard and text styles on our own actor.
local M={}
local function valid(o)return o and o:IsValid()end
local function get(o)
    local ok,value=pcall(function()return o:get()end)
    if ok then return value end
    return o
end
local function class(name)
    local c=StaticFindObject(name)
    assert(valid(c),name)
    return c
end
local function text(name)
    if FText then return FText(name) end
    return class("/Script/Engine.Default__KismetTextLibrary"):Conv_StringToText(name)
end
local function plus(p,x,y,z)return {X=p.X+x,Y=p.Y+y,Z=p.Z+z}end

-- Place the copy on the same camera-depth plane as the source. This retains
-- the game's perspective, font size, material and the gap beside the W.
function M.place(camera,rot,ref,label,pose)
    local y=math.rad(rot.Yaw)
    local p=math.rad(rot.Pitch or rot.pitch)
    local fx,fy,fz=math.cos(y)*math.cos(p),math.sin(y)*math.cos(p),math.sin(p)
    local dx,dy,dz=pose.x-camera.X,pose.y-camera.Y,pose.z-camera.Z
    local depth=dx*fx+dy*fy+dz*fz
    local plane=(ref.X-camera.X)*fx+(ref.Y-camera.Y)*fy+(ref.Z-camera.Z)*fz
    if depth<=1 or plane<=1 then return end
    local k=plane/depth
    local pos=plus(camera,k*dx,k*dy,k*dz)
    return pos,plus(pos,label.X-ref.X,label.Y-ref.Y,label.Z-ref.Z)
end
function M.radarOffset(dx,dy,yaw,heading,extent,w,h,margin)
    local r=math.rad(yaw)
    local right=dy*math.cos(r)-dx*math.sin(r)
    local up=dx*math.cos(r)+dy*math.sin(r)
    local x,y=right*w/(2*extent),-up*h/(2*extent)
    local scale=math.max(1,math.abs(x)/(w/2-margin),math.abs(y)/(h/2-margin))
    return x/scale,y/scale,heading-yaw,scale>1
end
local function template(hud,wing)
    local result
    hud.TargetContainerManager.TargetContainers:ForEach(function(key,value)
        local unit,src=get(key),get(value)
        if not valid(unit) or not unit:IsA(wing) or not valid(src) or src.bHidden then return end
        local box=src.ContainerBox
        if not valid(box) or not box:IsVisible() or box.bHiddenInGame then return end
        for _,name in ipairs({"ObjectCallsignText","ObjectTypeText","AllianceText"}) do
            local t=src[name]
            if valid(t) and t:IsVisible() and not t.bHiddenInGame then
                result={box=box,label=t};return true
            end
        end
    end)
    return result
end
local function newComponent(actor,prototype)
    local c=actor:AddComponentByClass(prototype:GetClass(),true,prototype:GetRelativeTransform(),false)
    assert(valid(c),"component creation failed")
    c:SetVisibility(false,false)
    c:SetMobility(2);c:SetCollisionEnabled(0);c:SetGenerateOverlapEvents(false)
    c:SetCastShadow(false);c:SetComponentTickEnabled(false)
    c:SetHiddenInGame(false,false)
    return c
end
local function copyBox(box,src)
    local e=get(src.Elements[1])
    assert(e and valid(e.Material),"missing wingman material")
    box.bIsChronicleBillboard=src.bIsChronicleBillboard
    box.bScaleByTransform=src.bScaleByTransform
    box:AddElement(e.Material,e.DistanceToOpacityCurve,e.bSizeIsInScreenSpace,
        e.BaseSizeX,e.BaseSizeY,e.DistanceToSizeCurve)
end
local function copyLabel(label,src)
    label:SetFont(src.Font)
    label:SetTextMaterial(src.TextMaterial)
    label:SetTextRenderColor(src.TextRenderColor)
    label:SetWorldSize(src.WorldSize)
    label:SetXScale(src.XScale);label:SetYScale(src.YScale)
    label:SetHorizontalAlignment(0)
    label:SetVerticalAlignment(src.VerticalAlignment)
end
local function move(component,source,location)
    component:SetWorldScale3D(source:K2_GetComponentScale())
    component:K2_SetWorldLocationAndRotation(location,source:K2_GetComponentRotation(),false,{},true)
    component:SetVisibility(true,false)
end
-- No visible wingman to sample (e.g. solo missions). Keep the W and tag on
-- the game's HUD canvas until the native target material becomes available.
local segments={
    {0,0,1,0},{1,0,1,1},{1,1,0,1},{0,1,0,0},
    {0,0,.25,1},{.25,1,.5,0},{.5,0,.75,1},{.75,1,1,0},
}
local green={R=.32,G=1,B=.29,A=1}
function M.new(system,log)
    local self={}
    local refs,reported,nextAttempt={},{},{}
    local donor,lastCall,canvasId,canvasCall
    local function remember(key,o)
        refs[key]={soft=system:Conv_ObjectToSoftObjectReference(o),id=o:GetAddress()}
        return o
    end
    local function resolve(key)
        local ref=refs[key]
        if not ref then return end
        local obj=system:Conv_SoftObjectReferenceToObject(ref.soft)
        if valid(obj) and obj:GetAddress()==ref.id then return obj end
    end
    local function hide()
        for _,key in ipairs({"box","label"}) do
            local c=resolve(key)
            if c then c:SetVisibility(false,false) end
        end
    end
    local function removeRadar()
        local icon=resolve("icon")
        if icon then icon:RemoveFromParent() end
        refs.icon=nil
    end
    local function clearCanvas()
        if not canvasId then return end
        for i=1,#segments+1 do
            local widget=resolve(i)
            if widget then widget:RemoveFromParent() end
            refs[i]=nil
        end
        canvasId,canvasCall=nil,nil
    end
    local function canvasFrame(pc,hud,pose,call)
        local canvas=hud.WorldToScreenDrawCanvas
        local layout=class("/Script/UMG.Default__WidgetLayoutLibrary")
        local viewport=layout:GetViewportSize(pc)
        local screen={}
        if not valid(canvas) or not pc:ProjectWorldLocationToScreen({X=pose.x,Y=pose.y,Z=pose.z},screen,false)
            or screen.X<0 or screen.Y<0 or screen.X>=viewport.X or screen.Y>=viewport.Y then
            clearCanvas();return "outside"
        end
        local size=class("/Script/UMG.Default__SlateBlueprintLibrary"):GetLocalSize(canvas:GetCachedGeometry())
        if size.X<=0 or size.Y<=0 then clearCanvas();return "hidden" end
        if canvasId~=canvas:GetAddress() then clearCanvas();canvasId=canvas:GetAddress() end
        local d=size.Y/24
        local x,y=screen.X*size.X/viewport.X-d/2,screen.Y*size.Y/viewport.Y-d/2
        for i=1,#segments+1 do
            local widget=resolve(i)
            local line=segments[i]
            if not widget then
                widget=StaticConstructObject(class(line and "/Script/UMG.Image" or "/Script/UMG.TextBlock"),canvas)
                assert(valid(widget),"HUD item creation failed")
                remember(i,widget)
                widget:SetVisibility(3)
                local slot=canvas:AddChildToCanvas(widget)
                if line then
                    widget:SetColorAndOpacity(green);slot:SetAlignment({X=.5,Y=.5})
                    widget:SetRenderTransformAngle(math.deg(math.atan(line[4]-line[2],line[3]-line[1])))
                else
                    widget:SetColorAndOpacity({SpecifiedColor=green,ColorUseRule=0})
                    slot:SetAutoSize(true);slot:SetAlignment({X=0,Y=.5})
                    widget:SetRenderTransformPivot({X=0,Y=.5})
                    canvasCall=nil
                end
            end
            local slot=widget.Slot
            if line then
                slot:SetSize({X=d*math.sqrt((line[3]-line[1])^2+(line[4]-line[2])^2),Y=math.max(1,d*.038)})
                slot:SetPosition({X=x+d*(line[1]+line[3])/2,Y=y+d*(line[2]+line[4])/2})
            else
                if canvasCall~=call then widget:SetText(text(call));canvasCall=call end
                local scale=d/ math.max(1,widget.Font.Size*3)
                widget:SetRenderScale({X=scale,Y=scale})
                slot:SetPosition({X=x+d*1.15,Y=y+d*.5})
            end
        end
        return "hud_canvas"
    end
    function self:reset()
        pcall(hide);pcall(removeRadar);pcall(clearCanvas)
        refs,reported,nextAttempt={},{},{}
        donor,lastCall=nil,nil
    end
    local function frame(pc,hud,actor,pose,call)
        local src=template(hud,class("/Script/Live.LiveAIWingmanPlane"))
        if not src then hide();return "waiting_for_wingman" end
        local camera=pc.PlayerCameraManager
        local pos,tag=M.place(camera:GetCameraLocation(),camera:GetCameraRotation(),
            src.box:K2_GetComponentLocation(),src.label:K2_GetComponentLocation(),pose)
        if not pos then hide();return "outside" end
        local box,label=resolve("box"),resolve("label")
        if not box then
            box=remember("box",newComponent(actor,src.box))
            copyBox(box,src.box)
        end
        if not label then
            label=remember("label",newComponent(actor,src.label))
            lastCall=nil;donor=nil
        end
        if donor~=src.label:GetAddress() then
            if box.Elements:GetArrayNum()==0 then copyBox(box,src.box) end
            box:SetMaterial(0,get(src.box.Elements[1]).Material)
            copyLabel(label,src.label)
            donor=src.label:GetAddress()
        end
        if lastCall~=call then label:K2_SetText(text(call));lastCall=call end
        move(box,src.box,pos);move(label,src.label,tag)
        return "wingman_material"
    end
    local function radar(pawn,hud,pose)
        local layer=hud.MainMiniMapLayerWidget
        if not valid(layer) then removeRadar();return "no_layer" end
        local map
        for _,k in ipairs({"MiniMapBattleWidget","MiniMapSearchWidget","MiniMapEnlargedWidget"}) do
            local candidate=layer[k]
            if valid(candidate) and candidate:IsVisible() and candidate:IsA(class("/Script/Live.LiveMiniMapRadarWidget")) then
                map=candidate;break
            end
        end
        if not map then removeRadar();return "hidden" end
        local canvas=map.IconDrawCanvasPanel
        local slate=class("/Script/UMG.Default__SlateBlueprintLibrary")
        local size=slate:GetLocalSize(canvas:GetCachedGeometry())
        local w,h=size.X,size.Y
        local extent=map.MiniMapExtent
        if not extent or extent<=0 then extent=map.MiniMapZoomedExtentNormal.X end
        if w<20 or h<20 or not extent or extent<=0 then removeRadar();return "no_extent" end
        -- Radar ranges are in metres on the stock HUD. Handle layouts which
        -- already expose the half-extent in UE centimetres.
        if extent<100000 then extent=extent*100 end
        local icon=resolve("icon")
        if icon and (not valid(icon:GetParent()) or icon:GetParent():GetAddress()~=canvas:GetAddress()) then
            removeRadar();icon=nil
        end
        if not icon then
            local texture=layer.IconTextureOtherPlayer
            assert(valid(texture),"IconTextureOtherPlayer unavailable")
            icon=StaticConstructObject(class("/Script/UMG.Image"),canvas)
            assert(valid(icon),"radar image creation failed")
            remember("icon",icon)
            icon:SetBrushFromTexture(texture,false)
            icon:SetColorAndOpacity({R=.3,G=1,B=.32,A=1})
            icon:SetVisibility(3) -- HitTestInvisible
            local slot=canvas:AddChildToCanvas(icon)
            slot:SetAlignment({X=.5,Y=.5});slot:SetZOrder(20)
        end
        local diameter=math.max(6,math.min(w,h)*.0625)
        local here=pawn:K2_GetActorLocation()
        local yaw=map.bAlignCanvasToPlayer and pawn:K2_GetActorRotation().Yaw or 0
        local x,y,heading,edge=M.radarOffset(pose.x-here.X,pose.y-here.Y,yaw,pose.yaw,extent,w,h,diameter/2)
        icon.Slot:SetSize({X=diameter,Y=diameter})
        icon.Slot:SetPosition({X=w/2+x,Y=h/2+y})
        icon:SetRenderTransformAngle(heading);icon:SetRenderOpacity(edge and .65 or 1)
        return "other_player"
    end
    local function update(key,now,clear,fn,...)
        if nextAttempt[key] and now<nextAttempt[key] then return end
        local ok,result=pcall(fn,...)
        if not ok then
            pcall(clear);nextAttempt[key]=now+2
            if not reported[key.."error"] then log(key.."_error",result);reported[key.."error"]=true end
            result="unavailable"
        end
        if result~=reported[key] then log(key,result);reported[key]=result end
        return result
    end
    function self:tick(pawn,actor,pose,call,now)
        local pc=pawn:GetController()
        local hud=pc.MyHUD
        if not valid(hud) or hud.bShowHUD==false then hide();removeRadar();clearCanvas();return end
        local result=update("native_frame",now,hide,frame,pc,hud,actor,pose,call)
        if result=="wingman_material" then clearCanvas()
        else update("hud_fallback",now,clearCanvas,canvasFrame,pc,hud,pose,call) end
        update("native_radar",now,removeRadar,radar,pawn,hud,pose)
    end
    return self
end
return M
