// Test fixture only. This DLL is never included in a game installation package.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <atomic>
#include <string>
#include <vector>
#include "protocol.h"
#include "steam_abi.h"
using namespace ac8;
namespace {
constexpr uint64_t own=76561198000000001ull,peer=76561198000000002ull,ownRoom=109775241000000001ull,friendRoom=109775241000000002ull;
std::atomic<int> mode{0};
uint64_t currentRoom=0,pendingRoom=0;std::string build,tag;
struct Received { MessagePrefix prefix{};Packet packet{}; };
std::vector<Received*> queue;
void Set(Identity* identity,uint64_t id){std::memset(identity,0,sizeof(*identity));std::memcpy(identity->bytes+8,&id,8);}
uint64_t Get(const Identity* identity){uint64_t id=0;std::memcpy(&id,identity->bytes+8,8);return id;}
}
#define API extern "C" __declspec(dllexport)
API void MockMode(int value){mode=value;}
API int SteamAPI_GetHSteamUser(){return 1;}
API void* SteamAPI_SteamUser_v021(){return reinterpret_cast<void*>(1);}
API void* SteamAPI_SteamUtils_v010(){return reinterpret_cast<void*>(2);}
API void* SteamAPI_SteamFriends_v017(){return reinterpret_cast<void*>(3);}
API void* SteamAPI_SteamMatchmaking_v009(){return reinterpret_cast<void*>(4);}
API void* SteamAPI_SteamNetworkingMessages_SteamAPI_v002(){return reinterpret_cast<void*>(5);}
API void* SteamAPI_SteamNetworkingUtils_SteamAPI_v004(){return reinterpret_cast<void*>(6);}
API uint64_t SteamAPI_ISteamUser_GetSteamID(void*){return own;}
API uint32_t SteamAPI_ISteamUtils_GetAppID(void*){return 2288340;}
API void SteamAPI_SteamNetworkingIdentity_SetSteamID64(Identity* id,uint64_t value){Set(id,value);}
API uint64_t SteamAPI_SteamNetworkingIdentity_GetSteamID64(const Identity* id){return Get(id);}
API void SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess(void*){}
API void SteamAPI_ReleaseCurrentThreadMemory(){}
API bool SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser(void*,const Identity*){return true;}
API bool SteamAPI_ISteamNetworkingMessages_CloseChannelWithUser(void*,const Identity*,int){return true;}
API int SteamAPI_ISteamNetworkingMessages_SendMessageToUser(void*,const Identity* to,const void* data,uint32_t size,int,int channel){
    if(size!=sizeof(Packet)||Get(to)!=peer||channel!=kChannel)return 8;
    if(mode==4)return 1;
    auto* received=new Received;std::memcpy(&received->packet,data,sizeof(Packet));
    received->packet.nonce=777;received->packet.ack_generation=received->packet.generation;
    received->packet.generation=4;received->packet.x+=100;
    if(mode==1)received->packet.build[0]^=1;
    if(mode==5)received->packet.zone=Zone::Outside;
    Seal(received->packet);received->prefix.data=&received->packet;received->prefix.size=sizeof(Packet);
    Set(&received->prefix.peer,mode==2?peer+1:peer);queue.push_back(received);return 1;
}
API int SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel(void*,int channel,MessagePrefix** out,int maximum){
    if(channel!=kChannel)return 0;int count=0;
    while(!queue.empty()&&count<maximum){out[count++]=&queue.front()->prefix;queue.erase(queue.begin());}return count;
}
API void SteamAPI_SteamNetworkingMessage_t_Release(MessagePrefix* message){delete reinterpret_cast<Received*>(message);}
API uint64_t SteamAPI_ISteamMatchmaking_CreateLobby(void*,int type,int maximum){
    if(type!=1||maximum!=2)return 0;pendingRoom=ownRoom;return 42;
}
API uint64_t SteamAPI_ISteamMatchmaking_JoinLobby(void*,uint64_t lobby){pendingRoom=lobby;return 43;}
API void SteamAPI_ISteamMatchmaking_LeaveLobby(void*,uint64_t){currentRoom=0;}
API bool SteamAPI_ISteamUtils_IsAPICallCompleted(void*,uint64_t,bool* failed){*failed=false;return true;}
API bool SteamAPI_ISteamUtils_GetAPICallResult(void*,uint64_t call,void* result,int size,int callback,bool* failed){
    *failed=false;std::memset(result,0,static_cast<size_t>(size));currentRoom=pendingRoom;
    if(call==42&&callback==513&&size==16){*static_cast<int*>(result)=1;std::memcpy(static_cast<char*>(result)+8,&currentRoom,8);return true;}
    if(call==43&&callback==504&&size==24){std::memcpy(result,&currentRoom,8);*reinterpret_cast<uint32_t*>(static_cast<char*>(result)+16)=1;return true;}
    *failed=true;return false;
}
API bool SteamAPI_ISteamMatchmaking_SetLobbyData(void*,uint64_t,const char* key,const char* value){
    if(std::string(key)=="ac8flight")tag=value;else build=value;return true;
}
API const char* SteamAPI_ISteamMatchmaking_GetLobbyData(void*,uint64_t,const char* key){return std::string(key)=="ac8flight"?tag.c_str():build.c_str();}
API void SteamAPI_ISteamMatchmaking_SetLobbyMemberData(void*,uint64_t,const char*,const char*){}
API const char* SteamAPI_ISteamMatchmaking_GetLobbyMemberData(void*,uint64_t,uint64_t,const char*){return build.c_str();}
API uint64_t SteamAPI_ISteamMatchmaking_GetLobbyOwner(void*,uint64_t lobby){
    if(!lobby || lobby!=currentRoom)return 0;
    if(mode==3)return lobby==friendRoom?own:peer;
    return lobby==friendRoom?peer:own;
}
API int SteamAPI_ISteamMatchmaking_GetNumLobbyMembers(void*,uint64_t){return currentRoom?2:0;}
API uint64_t SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex(void*,uint64_t,int index){return index==0?own:peer;}
API bool SteamAPI_ISteamMatchmaking_RequestLobbyData(void*,uint64_t){return true;}
API bool SteamAPI_ISteamMatchmaking_SetLobbyJoinable(void*,uint64_t,bool){return true;}
API int SteamAPI_ISteamFriends_GetFriendCount(void*,int){return 1;}
API uint64_t SteamAPI_ISteamFriends_GetFriendByIndex(void*,int,int){return peer;}
API bool SteamAPI_ISteamFriends_GetFriendGamePlayed(void*,uint64_t,void* result){
    std::memset(result,0,24);const uint64_t app=2288340;std::memcpy(result,&app,8);std::memcpy(static_cast<char*>(result)+16,&friendRoom,8);return true;
}
API const char* SteamAPI_ISteamFriends_GetFriendPersonaName(void*,uint64_t){return "Fixture Friend";}
