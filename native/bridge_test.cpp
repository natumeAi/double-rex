#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <filesystem>
#include <iostream>
#include <cstdlib>
#include "protocol.h"
namespace fs=std::filesystem;
template<class T>T Function(HMODULE module,const char* name){auto address=GetProcAddress(module,name);if(!address)std::exit(2);T fn;std::memcpy(&fn,&address,sizeof(fn));return fn;}
void Check(bool value,const char* text){if(!value){std::cerr<<"FAIL "<<text<<"\n";std::exit(1);}}
bool Write(const fs::path& file,const void* data,DWORD size){
    HANDLE handle=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,CREATE_ALWAYS,0,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return false;DWORD count=0;const bool ok=WriteFile(handle,data,size,&count,nullptr)&&count==size;CloseHandle(handle);return ok;
}
bool Read(const fs::path& file,ac8::Inbox& inbox){
    HANDLE handle=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return false;DWORD count=0;const bool ok=ReadFile(handle,&inbox,sizeof(inbox),&count,nullptr)&&count==sizeof(inbox);CloseHandle(handle);return ok&&ac8::Valid(inbox);
}
int wmain(int argc,wchar_t** argv){
    using namespace ac8;Check(argc==3,"arguments");
    HMODULE mock=LoadLibraryW(argv[1]);Check(mock!=nullptr,"mock Steam load");
    HMODULE bridge=LoadLibraryW(argv[2]);Check(bridge!=nullptr,"bridge load");
    const auto root=fs::path(argv[2]).parent_path().parent_path();
    auto start=Function<int(*)(void*)>(bridge,"Ac8SteamStart");auto command=Function<void(*)(int)>(bridge,"Ac8TestCommand");
    auto mode=Function<void(*)(int)>(mock,"MockMode");start(nullptr);command(1);
    Packet local{};local.active=1;local.generation=1;local.aircraft=21;local.x=1000;local.z=50000;
    constexpr char world[]="/Game/Maps/Ingame/Mission030.PL_Mission030";
    auto wait=[&](Status expected,uint64_t budget,Role role=Role::Host,Supply supply=Supply::Unknown){
        const auto end=GetTickCount64()+budget;
        while(GetTickCount64()<end){++local.sequence;Seal(local);Check(Write(root/L"local.state",&local,sizeof(local)),"IPC write");Sleep(50);
            Inbox inbox{};if(Read(root/L"remote.state",inbox)&&inbox.status==static_cast<uint32_t>(expected)
                && inbox.role==role && inbox.supply==supply){
                if(expected==Status::Connected)Check(inbox.packet.active&&inbox.packet.x==1100&&inbox.local_sequence>0,"received pose / fence");
                else Check(!inbox.packet.active,"unready peer hidden");return true;}}
        return false;
    };
    local.active=0;local.aircraft=21010;
    strcpy_s(local.world,"AC8H1:S:25:73:0");
    const auto until=GetTickCount64()+5000;
    bool exchanged=false;
    while(GetTickCount64()<until && !exchanged) {
        ++local.sequence;Seal(local);Check(Write(root/L"local.state",&local,sizeof(local)),"hangar IPC");
        Sleep(50);
        Inbox state{};
        exchanged=Read(root/L"remote.state",state) && state.role==Role::Host && !state.packet.active &&
            state.packet.aircraft==21010 && std::strcmp(state.packet.world,local.world)==0 && state.packet.nonce==777;
    }
    Check(exchanged,"preflight exchange before any controlled flight");
    auto expectCall=[&](int action,const char* call,uintmax_t bytes) {
        command(action);
        const auto stop=GetTickCount64()+3000;
        while(GetTickCount64()<stop) {
            ++local.sequence;Seal(local);Check(Write(root/L"local.state",&local,sizeof(local)),"callsign IPC");
            Sleep(50);
            Inbox state{};std::error_code error;
            if(Read(root/L"remote.state",state) && std::strcmp(state.packet.callsign,call)==0 &&
                fs::file_size(root/L"callsign.txt",error)==bytes && !error)return true;
        }
        return false;
    };
    Check(expectCall(5,"IceFox",6),"panel edit, save, and send");
    Check(expectCall(6,"Host",0),"clear and use fallback");
    local.active=1;local.aircraft=21;std::memset(local.world,0,sizeof(local.world));
    std::memcpy(local.world,world,sizeof(world));
    Check(wait(Status::Connected,5000),"host room + native transport + IPC");
    local.zone=Zone::Inside;
    mode(5);Check(wait(Status::Connected,3000,Role::Host,Supply::Waiting),"host waiting for guest");
    mode(0);Check(wait(Status::Connected,3000,Role::Host,Supply::HostReady),"both in zone");
    local.zone=Zone::Outside;
    Check(wait(Status::Connected,3000,Role::Host,Supply::Outside),"host leaves zone");
    local.zone=Zone::Unknown;
    mode(1);Check(wait(Status::BuildMismatch,3000),"wrong game build rejected");
    mode(0);Check(wait(Status::Connected,3000),"recovery");
    mode(2);Check(wait(Status::Stale,4000),"foreign identity cannot keep peer alive");
    mode(0);Check(wait(Status::Connected,3000),"authenticated peer recovery");
    command(4);Check(wait(Status::NeedPeer,3000,Role::Solo),"leave room");
    command(2);Sleep(600);command(3);local.zone=Zone::Inside;
    Check(wait(Status::Connected,4000,Role::Guest,Supply::Together),"join friend lobby as guest");
    local.active=0;local.zone=Zone::Unknown;Check(wait(Status::Disabled,3000,Role::Guest),"menu deactivation");
    mode(3);Check(wait(Status::NeedPeer,3000,Role::Solo),"host migration ends session");
    std::cout<<"native bridge integration passed (mock Steam; no network used)\n";
}
