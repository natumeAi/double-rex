// Replay the Mission025 marker path without drawing on the player's desktop.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include "protocol.h"
#include "room_panel.h"

namespace fs=std::filesystem;
using namespace ac8;
static HMODULE g_module=GetModuleHandleW(nullptr);
static MarkerFrame input{};
static bool focused=true,panelFocus=false,placementFails=false;
static int shown=0,boxes=0;
static bool ReadBlob(const fs::path&,void* dest,DWORD size) {
    if(size!=sizeof(input))return false;
    std::memcpy(dest,&input,size);return true;
}
static DWORD GameThread(HWND,DWORD* pid) {
    if(pid)*pid=focused?GetCurrentProcessId():0;
    return GetCurrentThreadId()+(panelFocus?0:1);
}
static BOOL Place(HWND,HWND,int,int,int width,int height,UINT flags) {
    if(placementFails)return FALSE;
    if(flags&SWP_SHOWWINDOW) {
        ++shown;
        if(width==height) {
            if(width!=40)std::exit(1);
            ++boxes;
        }
    }
    return TRUE;
}
#define GetForegroundWindow() GetDesktopWindow()
#define GetWindowThreadProcessId GameThread
#define GetClientRect(hwnd,rect) SetRect(rect,0,0,3840,2160)
#define ClientToScreen(hwnd,point) TRUE
#define IsIconic(hwnd) FALSE
#define SetWindowPos Place
#include "markers.h"

static bool CheckFrame(int size,int thickness) {
    HDC dc=CreateCompatibleDC(nullptr);
    auto bitmap=CreateBitmap(size,size,1,32,nullptr);
    if(!dc || !bitmap)return false;
    auto old=SelectObject(dc,bitmap);
    DrawPeerFrame(dc,{0,0,size,size});
    bool ok=true;
    for(int y=0;y<size;++y)for(int x=0;x<size;++x) {
        const bool edge=x<thickness || y<thickness || x>=size-thickness || y>=size-thickness;
        if(GetPixel(dc,x,y)!=(edge?RGB(75,255,133):RGB(0,0,0)))ok=false;
    }
    SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
    return ok;
}

int main() {
    if(!CheckFrame(20,1) || !CheckFrame(40,2)) {std::cerr<<"FAIL green frame pixels\n";return 1;}
    Inbox inbox{};inbox.status=8;inbox.role=Role::Host;inbox.local_sequence=1;
    inbox.packet.active=1;inbox.packet.nonce=1;inbox.packet.generation=1;
    input.nonce=1;input.generation=1;
    for(auto& p:input.points)p={-1,-1};
    input.points[1]={317,227}; // Old AI slot must never draw over a native ALLY frame.
    Packet local{};local.active=1;
    inbox.packet.x=-738000;inbox.packet.z=-34200;
    if(panel::Locator(local,inbox)!=L"队友    6 点钟    7.4 km    高差 -342 m")return 1;
    Markers markers;
    std::string outcome;
    auto replay=[&](int x,int y,bool late=false) {
        shown=boxes=0;
        input.points[0]={x,y};input.sequence=++inbox.local_sequence;
        if(late)--input.sequence;
        input.crc=Crc(&input,offsetof(MarkerFrame,crc));
        outcome=markers.Update({},inbox,1000+inbox.local_sequence*300,panel::Locator(local,inbox));
        std::cout<<"projection "<<x<<","<<y<<" boxes: "<<boxes<<" guides: "<<shown-boxes<<"\n";
        return shown;
    };
    if(replay(1978,1047)!=1 || boxes!=1 || outcome!="box_placed")return 1;
    panelFocus=true;if(replay(1978,1047) || outcome!="panel_focus")return 1;
    panelFocus=false;
    if(replay(1978,1047,true)!=1 || boxes || outcome!="guide_no_fresh_frame")return 1;
    if(replay(-1,-1)!=1 || boxes) {std::cerr<<"FAIL no teammate cue outside camera view\n";return 1;}
    if(outcome!="guide_no_projection")return 1;
    if(replay(6217,1153)!=1 || boxes || outcome!="guide_outside")return 1;
    placementFails=true;
    if(replay(1978,1047) || outcome!="box_failed")return 1;
    if(replay(-1,-1) || outcome!="guide_failed")return 1;
    placementFails=false;
    focused=false;if(replay(1978,1047) || outcome!="background")return 1;
    focused=true;inbox.packet.active=0;inbox.status=10;if(replay(1978,1047) || outcome!="inactive")return 1;
    if(!panel::Locator(local,inbox).empty())return 1;
    std::cout<<"marker tests passed\n";
}
