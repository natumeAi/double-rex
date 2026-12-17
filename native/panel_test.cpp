#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include "protocol.h"
#include "room_panel.h"

namespace fs=std::filesystem;
using namespace panel;
void Check(bool ok,const char* msg) {
    if(!ok){std::cerr<<"FAIL "<<msg<<"\n";std::exit(1);}
}
static void Render(const fs::path& file,const View& view,int width) {
    const int height=MulDiv(width,view.folded?Title:Height,Width);
    Layout layout(view,width,height);
    for(const auto& b:layout.controls) {
        auto r=b.box;
        Check(r.left>=0 && r.right<=width && r.top>=0 && r.bottom<=height,"outside client");
        Check(layout.Hit({(r.left+r.right)/2,(r.top+r.bottom)/2})==(b.enabled?b.action:None),"control hit target");
        for(const auto& other:layout.controls) {
            RECT overlap{};
            Check(b.action==other.action || !IntersectRect(&overlap,&r,&other.box),"overlapping controls");
        }
    }
    if(!view.folded) {
        Check(layout.Y(334)<height,"footer contained");
        Check(layout.Hit({width-3,height-3})==Resize,"resize grip");
    }
    HDC dc=CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};auto& info=bi.bmiHeader;
    info.biSize=sizeof(info);info.biWidth=width;info.biHeight=-height;
    info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
    info.biSizeImage=width*height*4;
    void* pixels=nullptr;
    auto bitmap=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&pixels,nullptr,0);
    Check(bitmap && pixels && dc,"DIB");
    auto old=SelectObject(dc,bitmap);
    auto font=Font(layout.X(15),L"Microsoft YaHei UI");
    auto prev=SelectObject(dc,font);
    for(const auto& control:layout.controls) {
        const auto& r=control.box;
        SIZE size{};
        GetTextExtentPoint32W(dc,control.label,lstrlenW(control.label),&size);
        Check(size.cx<=r.right-r.left && size.cy<=r.bottom-r.top,"clipped button label");
    }
    SelectObject(dc,prev);DeleteObject(font);
    Draw(dc,layout,view,None,None,None);
    GdiFlush();
    if(!file.empty()) {
        BITMAPFILEHEADER header{};header.bfType=0x4d42;header.bfOffBits=sizeof(header)+sizeof(info);
        header.bfSize=header.bfOffBits+info.biSizeImage;
        std::ofstream out(file,std::ios::binary);
        out.write(reinterpret_cast<const char*>(&header),sizeof(header));
        out.write(reinterpret_cast<const char*>(&info),sizeof(info));
        out.write(static_cast<const char*>(pixels),info.biSizeImage);
        Check(static_cast<bool>(out),"save preview");
    }
    SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
}
int wmain(int argc,wchar_t** argv) {
    Check(argc==2,"preview directory");
    fs::path root(argv[1]);
    Check(CampaignLabel(0)==L"—" && CampaignLabel(1)==L"Prologue" && CampaignLabel(2)==L"Mission01"
        && CampaignLabel(11)==L"Mission10" && CampaignLabel(21)==L"Mission20" && CampaignLabel(32)==L"ID 32","campaign labels");
    View v;v.call=L"NightFalcon";v.peerCall=L"Wing";v.user=L"Pilot";v.id=Identifier(76561198000001234ULL,false);
    Check(v.id==L"*************1234" && Identifier(76561198000001234ULL,true)==L"76561198000001234","Steam ID masking");
    ac8::Packet local{};
    v.mission=Mission(local);v.session=L"尚未加入房间";
    Render(root/L"panel-solo.bmp",v,Width);
    v.lobbies={1,2};v.names={L"Falcon",L"夜航员 02"};v.pages=2;
    for(int dpi:{96,120,144,168,192,240}) {
        for(int w:{480,800,1280,1920,2560,3840}) {
            const int h=w*9/16;
            const int fit=FitWidth(w,h,MulDiv(Width,dpi,96));
            Check(fit<=w && MulDiv(fit,Height,Width)<=h,"outside game");
            Render({},v,fit);
        }
    }
    Render(root/L"panel-friends.bmp",v,Width*5/4);
    v.folded=true;Render({},v,Width);v.folded=false;
    v.joined=true;v.session=L"房主    双方已在房间";v.peer=L"Falcon";
    ac8::Packet waiting{},ready{};
    strcpy_s(waiting.world,"AC8H1:H:21:15:0");
    strcpy_s(ready.world,"AC8H1:S:21:12:0");
    waiting.aircraft=ready.aircraft=21010;
    Roster(v,ready,&waiting);
    Check(v.self.state==L"已准备" && v.other.state==L"未准备" && v.self.mission==L"Mission20"
        && v.other.aircraft==L"Su-57","hangar picks and readiness");
    Render(root/L"panel-hangar.bmp",v,Width*3/2);
    strcpy_s(waiting.world,"AC8H1:S:24:15:12");
    Roster(v,ready,&waiting);
    Check(v.detail.starts_with(L"任务不同"),"mission mismatch");
    strcpy_s(waiting.world,"AC8H1:S:0:15:12");
    Roster(v,ready,&waiting);
    Check(v.detail.find(L"未知")!=std::wstring::npos,"unknown mission");
    strcpy_s(waiting.world,"AC8H1:S:21:0:0");
    Check(!Selection(&waiting).phase,"empty ticket");
    strcpy_s(waiting.world,"AC8H1:S:21:12:3garbage");
    Check(!Selection(&waiting).phase,"trailing data");
    Roster(v,ready,nullptr);
    Check(v.other.missionId==0 && !v.other.phase,"no stale roster");
    local.active=1;std::memcpy(local.world,"/Game/Maps/Ingame/Mission024/PL_Mission024.PL_Mission024",
        sizeof("/Game/Maps/Ingame/Mission024/PL_Mission024.PL_Mission024"));
    local.aircraft=37010;v.mission=Mission(local);
    Check(v.mission.find(L"Mission23")!=std::wstring::npos,"map label");
    ac8::Inbox inbox{};inbox.status=8;inbox.packet.active=1;inbox.role=ac8::Role::Guest;
    Check(Locator(local,inbox)==L"队友    位置重合","overlap");
    inbox.packet.z=10000;
    Check(Locator(local,inbox)==L"队友    正上方    100 m    高差 +100 m","vertical");
    inbox.packet.z=0;inbox.packet.x=50000;
    for(auto [yaw,hour]:{std::pair{0,12},{90,9},{-90,3},{180,6},{360,12}}) {
        local.yaw=yaw;
        Check(Locator(local,inbox)==L"队友    "+std::to_wstring(hour)+L" 点钟    500 m    高差 0 m","relative bearing");
    }
    inbox.packet.x=-738000;inbox.packet.z=-34200;
    Roster(v,local,&local);
    v.detail=L"已连接    "+Locator(local,inbox);v.supply=SupplyText(ac8::Supply::HostReady);
    Render(root/L"panel-flight.bmp",v,Width*3/2);
    std::cout<<"panel tests passed (36 size/DPI combinations, folding, controls, ID, mission)\n";
}
