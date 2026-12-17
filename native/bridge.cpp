#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include "protocol.h"
#include "steam_abi.h"
#include "room_panel.h"

namespace {
using namespace ac8;
namespace fs=std::filesystem;
HMODULE g_module=nullptr;
std::atomic<bool> g_started{false};
std::atomic<uint32_t> g_restarts{0};
#ifdef AC8_TESTING
std::atomic<int> g_testCommand{0};
#endif

fs::path ModulePath(HMODULE module) {
    std::wstring text(32768,0);
    const DWORD length=GetModuleFileNameW(module,text.data(),static_cast<DWORD>(text.size()));
    if (!length || length>=text.size()) throw std::runtime_error("module path unavailable");
    text.resize(length);return fs::path(text);
}
fs::path Root() { return ModulePath(g_module).parent_path().parent_path(); }
bool ReadBlob(const fs::path& path, void* data, DWORD size) {
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER length{};DWORD read=0;
    const bool ok=GetFileSizeEx(file,&length) && length.QuadPart==size && ReadFile(file,data,size,&read,nullptr) && read==size;
    CloseHandle(file);return ok;
}
bool WriteBlob(const fs::path& path, const void* data, DWORD size) {
    HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) return false;
    DWORD written=0;const bool ok=WriteFile(file,data,size,&written,nullptr) && written==size;
    CloseHandle(file);return ok;
}
bool Log(const fs::path& root,const std::string& line) {
    std::error_code error;
    if (fs::exists(root/L"steam-bridge.log",error) && fs::file_size(root/L"steam-bridge.log",error)>1024*1024) return false;
    std::ofstream file(root/L"steam-bridge.log",std::ios::app);
    file<<GetTickCount64()<<" "<<line<<"\n";
    return static_cast<bool>(file.flush());
}
std::array<uint8_t,32> BuildHash() {
    BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;
    std::vector<uint8_t> storage;
    auto cleanup=[&] { if(hash)BCryptDestroyHash(hash);if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0); };
    try {
        if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw std::runtime_error("SHA256 unavailable");
        DWORD length=0,returned=0;
        if (BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&length),sizeof(length),&returned,0)<0)
            throw std::runtime_error("SHA256 properties unavailable");
        storage.resize(length);
        if (BCryptCreateHash(algorithm,&hash,storage.data(),length,nullptr,0,0)<0) throw std::runtime_error("SHA256 creation failed");
        std::ifstream file(ModulePath(nullptr),std::ios::binary);
        if (!file) throw std::runtime_error("cannot read running executable");
        std::vector<char> buffer(1024*1024);
        while (file) {
            file.read(buffer.data(),static_cast<std::streamsize>(buffer.size()));
            const auto count=file.gcount();
            if (count && BCryptHashData(hash,reinterpret_cast<PUCHAR>(buffer.data()),static_cast<ULONG>(count),0)<0)
                throw std::runtime_error("SHA256 update failed");
        }
        if (!file.eof()) throw std::runtime_error("executable read failed");
        std::array<uint8_t,32> digest{};
        if (BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0)<0) throw std::runtime_error("SHA256 finish failed");
        cleanup();return digest;
    } catch (...) { cleanup();throw; }
}
uint64_t NewNonce() {
    uint64_t value=0;
    if (BCryptGenRandom(nullptr,reinterpret_cast<PUCHAR>(&value),sizeof(value),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)
        throw std::runtime_error("session random source unavailable");
    value&=0x7fffffffffffffffull;return value?value:1;
}
bool IndividualSteamId(uint64_t value) {
    return (value>>56)==1 && ((value>>52)&15)==1 && ((value>>32)&0xfffff)==1 && static_cast<uint32_t>(value)!=0;
}

template<class Function> Function Export(HMODULE dll,const char* name) {
    FARPROC address=GetProcAddress(dll,name);
    if (!address) throw std::runtime_error(std::string("missing Steam export: ")+name);
    // Win64 uses one calling convention. Copy preserves the function pointer representation.
    static_assert(sizeof(Function)==sizeof(address));Function function;
    std::memcpy(&function,&address,sizeof(function));return function;
}
#include "rooms.h"
#include "room_window.h"
#include "markers.h"
struct Steam {
    void* messages=nullptr;
    uint64_t own=0;uint32_t app=0;
    int (*userHandle)()=nullptr;
    void (*setId)(Identity*,uint64_t)=nullptr;
    uint64_t (*getId)(const Identity*)=nullptr;
    int (*send)(void*,const Identity*,const void*,uint32_t,int,int)=nullptr;
    int (*receive)(void*,int,MessagePrefix**,int)=nullptr;
    bool (*accept)(void*,const Identity*)=nullptr;
    bool (*closeChannel)(void*,const Identity*,int)=nullptr;
    void (*release)(MessagePrefix*)=nullptr;
    void (*releaseThread)()=nullptr;
    bool Attach() {
        HMODULE dll=GetModuleHandleW(L"steam_api64.dll");if(!dll)return false;
        HMODULE pinned=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN,L"steam_api64.dll",&pinned))return false;
        userHandle=Export<decltype(userHandle)>(dll,"SteamAPI_GetHSteamUser");if(!userHandle())return false;
        using Factory=void*(*)();
        auto* user=Export<Factory>(dll,"SteamAPI_SteamUser_v021")();
        auto* utils=Export<Factory>(dll,"SteamAPI_SteamUtils_v010")();
        messages=Export<Factory>(dll,"SteamAPI_SteamNetworkingMessages_SteamAPI_v002")();
        auto* networkUtils=Export<Factory>(dll,"SteamAPI_SteamNetworkingUtils_SteamAPI_v004")();
        if(!user||!utils||!messages||!networkUtils)return false;
        own=Export<uint64_t(*)(void*)>(dll,"SteamAPI_ISteamUser_GetSteamID")(user);
        app=Export<uint32_t(*)(void*)>(dll,"SteamAPI_ISteamUtils_GetAppID")(utils);
        if(!IndividualSteamId(own)||!app)return false;
        setId=Export<decltype(setId)>(dll,"SteamAPI_SteamNetworkingIdentity_SetSteamID64");
        getId=Export<decltype(getId)>(dll,"SteamAPI_SteamNetworkingIdentity_GetSteamID64");
        send=Export<decltype(send)>(dll,"SteamAPI_ISteamNetworkingMessages_SendMessageToUser");
        receive=Export<decltype(receive)>(dll,"SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel");
        accept=Export<decltype(accept)>(dll,"SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser");
        closeChannel=Export<decltype(closeChannel)>(dll,"SteamAPI_ISteamNetworkingMessages_CloseChannelWithUser");
        release=Export<decltype(release)>(dll,"SteamAPI_SteamNetworkingMessage_t_Release");
        releaseThread=Export<decltype(releaseThread)>(dll,"SteamAPI_ReleaseCurrentThreadMemory");
        Export<void(*)(void*)>(dll,"SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess")(networkUtils);
        return true;
    }
};
void StatusFile(const fs::path& root,Status status,const Steam& steam,uint64_t peer,uint64_t sent,uint64_t received,int result,
    const std::array<uint8_t,32>& build) {
    std::ostringstream text;
    text<<"AC8 Steam Flight v0.5.0\nStatus="<<Name(status)<<"\nYourSteamId64="<<steam.own<<"\nPeerSteamId64="<<peer
        <<"\nAppId="<<steam.app<<"\nPacketsSent="<<sent<<"\nPacketsReceived="<<received<<"\nLastSteamSendResult="<<result<<"\nGameSHA256=";
    for(uint8_t byte:build)text<<std::hex<<std::setfill('0')<<std::setw(2)<<static_cast<unsigned>(byte);
    text<<"\n";const auto value=text.str();
    WriteBlob(root/L"steam-status.txt",value.data(),static_cast<DWORD>(value.size()));
}

DWORD WINAPI Worker(void*) {
    const fs::path root=Root();
    try {
        Log(root,"bridge v0.5.0 starting; Steam Messages channel 47527");
        const auto build=BuildHash();const uint64_t nonce=NewNonce();
        std::ostringstream hashText;
        for(uint8_t byte:build)hashText<<std::hex<<std::setfill('0')<<std::setw(2)<<static_cast<unsigned>(byte);
        std::unique_ptr<Rooms> rooms;RoomWindow window;Markers markers;
        Steam steam;Peer remote;Identity identity{};Packet local{};Seal(local);
        uint64_t peer=0,nextStatus=0,lastLocalChange=0,lastLocalSeq=0,sequence=0,sent=0,received=0,roomRevision=0;
        uint32_t localGeneration=0,generation=1,restart=g_restarts.load(),uiSequence=0;
        uint64_t nextMenu=0;
        bool attached=false,previousActive=false;int sendResult=1;Status previousStatus=Status::SteamUnavailable;
        for(;;) {
            const uint64_t now=GetTickCount64();
            if(!attached)attached=steam.Attach();
            if(attached && !steam.userHandle()) {
                attached=false;remote.Reset();local.active=0;
            }
            if(attached && !rooms) {
                auto* dll=GetModuleHandleW(L"steam_api64.dll");
                auto* utils=Export<void*(*)()>(dll,"SteamAPI_SteamUtils_v010")();
                rooms=std::make_unique<Rooms>(dll,utils,steam.own,steam.app,hashText.str());window.SetRooms(rooms.get());
            }
            if(!attached && rooms){window.SetRooms(nullptr);rooms.reset();}
            struct Request {uint32_t magic,sequence,crc;} request{};
            if(ReadBlob(root/L"ui.request",&request,sizeof(request)) && request.magic==0x49554341u
                && request.crc==Crc(&request,8)) {
                if(request.sequence && request.sequence!=uiSequence)window.Toggle();
                uiSequence=request.sequence;
            }
            window.Pump();if(rooms)rooms->Tick(now);
#ifdef AC8_TESTING
            if(rooms) {
                switch(g_testCommand.exchange(0)) {
                    case 1:window.TestAction(panel::Host);break;
                    case 2:window.TestAction(panel::Refresh);break;
                    case 3:window.TestAction(panel::JoinFirst);break;
                    case 4:window.TestAction(panel::Leave);break;
                    case 5:window.TestEditCall();break;
                    case 6:window.TestAction(panel::ClearCall);break;
                }
            }
#endif
            const uint64_t selected=rooms?rooms->PeerId():0;
            const uint64_t currentRevision=rooms?rooms->Revision():0;
            if(selected!=peer || currentRevision!=roomRevision) {
                roomRevision=currentRevision;
                if(attached && IndividualSteamId(peer))steam.closeChannel(steam.messages,&identity,kChannel);
                peer=selected;remote.Reset();identity={};
                if(++generation==0)throw std::runtime_error("generation exhausted");
                if(attached && IndividualSteamId(peer))steam.setId(&identity,peer);
            }
            if(attached && IndividualSteamId(peer) && steam.getId(&identity)!=peer)steam.setId(&identity,peer);
            Packet incomingLocal{};
            if(ReadBlob(root/L"local.state",&incomingLocal,sizeof(incomingLocal)) && Valid(incomingLocal)
                && incomingLocal.sequence!=lastLocalSeq) {
                if(incomingLocal.generation!=localGeneration || incomingLocal.sequence<lastLocalSeq || restart!=g_restarts.load()) {
                    if(++generation==0)throw std::runtime_error("generation exhausted");
                    localGeneration=incomingLocal.generation;restart=g_restarts.load();
                }
                local=incomingLocal;lastLocalSeq=incomingLocal.sequence;lastLocalChange=now;
            }
            if(now-lastLocalChange>2000) {
                local.active=0;local.aircraft=0;std::memset(local.world,0,sizeof(local.world));
            }
            if(now-lastLocalChange>kReportLifetime)local.zone=Zone::Unknown;
            strcpy_s(local.callsign,window.Callsign().c_str());
            local.app=steam.app;local.nonce=nonce;local.generation=generation;
            std::memcpy(local.build,build.data(),build.size());
            Status status=!attached?Status::SteamUnavailable:(!peer?Status::NeedPeer:
                (!IndividualSteamId(peer)||peer==steam.own?Status::InvalidPeer:remote.State(local,now)));
            if(attached && IndividualSteamId(peer) && peer!=steam.own) {
                // Only a validated member of our tagged Steam lobby is a peer.
                // Sending also accepts that member's pending Steam Messages session request.
                // Menu packets carry no pose. Keep the member channel alive before flight.
                if(local.active || previousActive || now>=nextMenu) {
                    nextMenu=now+150;
                    steam.accept(steam.messages,&identity);
                    local.sequence=++sequence;local.sent_ms=now;local.ack_generation=remote.Generation();Seal(local);
                    sendResult=steam.send(steam.messages,&identity,&local,sizeof(local),!local.active && previousActive?41:33,kChannel);
                    if(sendResult==1)++sent;else status=Status::SendError;
                }
                MessagePrefix* messages[16]{};
                const int count=std::clamp(steam.receive(steam.messages,kChannel,messages,16),0,16);
                for(int index=0;index<count;++index) {
                    auto* message=messages[index];if(!message)continue;
                    struct Release { MessagePrefix* message;void(*fn)(MessagePrefix*);~Release(){fn(message);} } release{message,steam.release};
                    if(steam.getId(&message->peer)!=peer || message->size!=sizeof(Packet) || !message->data)continue;
                    Packet packet;std::memcpy(&packet,message->data,sizeof(packet));
                    if(Valid(packet) && (packet.app!=steam.app || std::memcmp(packet.build,build.data(),32)))status=Status::BuildMismatch;
                    if(remote.Accept(packet,now,steam.app,build.data()))++received;
                }
                if(status!=Status::SendError && status!=Status::BuildMismatch)status=remote.State(local,now);
            }
            if(attached)steam.releaseThread();
            previousActive=local.active!=0;
            Inbox inbox=remote.View(local,now);inbox.status=static_cast<uint32_t>(status);inbox.local_sequence=lastLocalSeq;
            if(status!=Status::Connected){inbox.packet.active=0;inbox.packet.zone=Zone::Unknown;}
            inbox.role=rooms?rooms->LocalRole():Role::Solo;
            inbox.supply=SupplyCheck(inbox.role,local.zone,inbox.packet.zone,status==Status::Connected,
                now-lastLocalChange,now-inbox.packet.sent_ms);
            const auto locator=panel::Locator(local,inbox);
            window.Update(status,inbox.supply,local,locator,remote.Fresh(now));
            const char* marker=markers.Update(root,inbox,now,locator);
            Seal(inbox);
            if(!WriteBlob(root/L"remote.state",&inbox,sizeof(inbox)))throw std::runtime_error("cannot write remote.state");
            if(status!=previousStatus || now>=nextStatus) {
                if(status!=previousStatus)Log(root,std::string("status ")+Name(status));
                if(status==Status::Connected)Log(root,std::string("marker ")+marker+
                    " peer_seq="+std::to_string(inbox.packet.sequence));
                StatusFile(root,status,steam,peer,sent,received,sendResult,build);
                previousStatus=status;nextStatus=now+1000;
            }
            window.Wait();
        }
    } catch(const std::exception& error) {
        Log(root,std::string("fatal ")+error.what());
        Inbox inbox{};inbox.now_ms=GetTickCount64();inbox.status=static_cast<uint32_t>(Status::SteamUnavailable);Seal(inbox);
        WriteBlob(root/L"remote.state",&inbox,sizeof(inbox));
    }
    g_started=false;
    return 0;
}
}

extern "C" __declspec(dllexport) int Ac8SteamStart(void*) {
    try {
        // Pin the worker's code even if UE4SS reloads the Lua mod.
        HMODULE pinned=nullptr;
        if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&Ac8SteamStart),&pinned))return 0;
        ac8::Packet inactive{};ac8::Seal(inactive);
        WriteBlob(Root()/L"local.state",&inactive,sizeof(inactive));
        ++g_restarts;
        if(!g_started.exchange(true)) {
            HANDLE thread=CreateThread(nullptr,0,Worker,nullptr,0,nullptr);
            if(thread)CloseHandle(thread);else {g_started=false;Log(Root(),"fatal cannot start bridge thread");}
        }
    } catch(...) { /* Never propagate a C++ exception through Lua's C entry point. */ }
    return 0;
}
#ifdef AC8_TESTING
extern "C" __declspec(dllexport) void Ac8TestCommand(int command){g_testCommand=command;}
#endif
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {
    if(reason==DLL_PROCESS_ATTACH){g_module=instance;DisableThreadLibraryCalls(instance);}return TRUE;
}
