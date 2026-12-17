// Included after Export<> in bridge.cpp. Own lobbies only; no invitation callbacks or rich-presence changes.
class Rooms {
    struct FriendGame { uint64_t game;uint32_t ip;uint16_t game_port,query_port;uint64_t lobby; };
    struct Created { int32_t result;uint32_t padding;uint64_t lobby; };
    struct Entered { uint64_t lobby;uint32_t permissions;uint8_t locked;uint8_t padding[3];uint32_t response;uint32_t tail; };
    static_assert(sizeof(FriendGame)==24 && sizeof(Created)==16 && sizeof(Entered)==24);
    void* matchmaking_;void* friends_;void* utils_;
    uint64_t own_,room_=0,host_=0,peer_=0,pending_=0,pendingLobby_=0,pendingHost_=0;
    uint32_t app_;std::string build_;
    uint64_t revision_=0;
    int joinableState_=-1;
    bool creating_=false,cancel_=false;
    uint64_t refreshUntil_=0,nextPoll_=0;
    std::string state_="尚未加入房间";
    uint64_t (*create_)(void*,int,int);
    uint64_t (*join_)(void*,uint64_t);
    void (*leave_)(void*,uint64_t);
    bool (*setData_)(void*,uint64_t,const char*,const char*);
    const char* (*data_)(void*,uint64_t,const char*);
    void (*setMember_)(void*,uint64_t,const char*,const char*);
    const char* (*member_)(void*,uint64_t,uint64_t,const char*);
    uint64_t (*owner_)(void*,uint64_t);
    int (*count_)(void*,uint64_t);
    uint64_t (*memberId_)(void*,uint64_t,int);
    bool (*request_)(void*,uint64_t);
    bool (*joinable_)(void*,uint64_t,bool);
    bool (*completed_)(void*,uint64_t,bool*);
    bool (*result_)(void*,uint64_t,void*,int,int,bool*);
    int (*friendCount_)(void*,int);
    uint64_t (*friendId_)(void*,int,int);
    bool (*friendGame_)(void*,uint64_t,FriendGame*);
    const char* (*friendName_)(void*,uint64_t);
public:
    struct Entry { uint64_t lobby,friendId;std::string name; };
private:
    std::vector<Entry> candidates_,entries_;
    bool Tagged(uint64_t lobby) const {
        const char* tag=data_(matchmaking_,lobby,"ac8flight");
        if(!tag || std::strcmp(tag,kLobbyVersion))return false;
        const char* build=data_(matchmaking_,lobby,"ac8flight_build");
        return build && build_==build;
    }
    void Adopt(uint64_t lobby,uint64_t host) {
        ++revision_;
        room_=lobby;host_=host;peer_=0;joinableState_=-1;
        setMember_(matchmaking_,room_,"ac8flight_build",build_.c_str());
        state_=host_==own_?"房间已创建，等待好友加入":"已加入好友房间";
    }
public:
    Rooms(HMODULE dll,void* utils,uint64_t own,uint32_t app,std::string build):utils_(utils),own_(own),app_(app),build_(std::move(build)) {
        using Factory=void*(*)();
        matchmaking_=Export<Factory>(dll,"SteamAPI_SteamMatchmaking_v009")();
        friends_=Export<Factory>(dll,"SteamAPI_SteamFriends_v017")();
        if(!matchmaking_||!friends_)throw std::runtime_error("Steam lobby interfaces unavailable");
#define ROOM_EXPORT(field,group,name) field=Export<decltype(field)>(dll,"SteamAPI_ISteam" group "_" name)
        ROOM_EXPORT(create_,"Matchmaking","CreateLobby");ROOM_EXPORT(join_,"Matchmaking","JoinLobby");
        ROOM_EXPORT(leave_,"Matchmaking","LeaveLobby");ROOM_EXPORT(setData_,"Matchmaking","SetLobbyData");
        ROOM_EXPORT(data_,"Matchmaking","GetLobbyData");ROOM_EXPORT(setMember_,"Matchmaking","SetLobbyMemberData");
        ROOM_EXPORT(member_,"Matchmaking","GetLobbyMemberData");ROOM_EXPORT(owner_,"Matchmaking","GetLobbyOwner");
        ROOM_EXPORT(count_,"Matchmaking","GetNumLobbyMembers");ROOM_EXPORT(memberId_,"Matchmaking","GetLobbyMemberByIndex");
        ROOM_EXPORT(request_,"Matchmaking","RequestLobbyData");ROOM_EXPORT(joinable_,"Matchmaking","SetLobbyJoinable");
        ROOM_EXPORT(completed_,"Utils","IsAPICallCompleted");ROOM_EXPORT(result_,"Utils","GetAPICallResult");
        ROOM_EXPORT(friendCount_,"Friends","GetFriendCount");ROOM_EXPORT(friendId_,"Friends","GetFriendByIndex");
        ROOM_EXPORT(friendGame_,"Friends","GetFriendGamePlayed");ROOM_EXPORT(friendName_,"Friends","GetFriendPersonaName");
#undef ROOM_EXPORT
    }
    uint64_t PeerId()const{return peer_;}
    uint64_t OwnId()const{return own_;}
    bool Pending()const{return pending_!=0;}
    bool Searching()const{return refreshUntil_!=0;}
    std::string PlayerName(uint64_t id)const {
        const char* name=friendName_(friends_,id);
        return name && *name?name:"Steam";
    }
    Role LocalRole()const{return !room_?Role::Solo:(host_==own_?Role::Host:Role::Guest);}
    uint64_t Revision()const{return revision_;}
    const std::string& Summary()const{return state_;}
    const std::vector<Entry>& Entries()const{return entries_;}
    void Leave() {
        ++revision_;
        refreshUntil_=0;candidates_.clear();entries_.clear();
        if(pending_)cancel_=true;
        if(room_)leave_(matchmaking_,room_);
        room_=host_=peer_=0;state_="已离开房间";
    }
    void Host() {
        if(pending_){state_="正在处理上一个房间操作，请稍候";return;}
        Leave();cancel_=false;creating_=true;pending_=create_(matchmaking_,1,2);
        state_=pending_?"正在创建好友可见的双人房间":"创建房间请求失败";
    }
    void Refresh(uint64_t now) {
        candidates_.clear();entries_.clear();
        const int total=std::clamp(friendCount_(friends_,4),0,5000);
        for(int i=0;i<total;++i) {
            const uint64_t id=friendId_(friends_,i,4);FriendGame game{};
            if(!friendGame_(friends_,id,&game) || (game.game&0xffffffu)!=app_ || !game.lobby || game.lobby==room_)continue;
            bool duplicate=false;for(const auto& entry:candidates_)if(entry.lobby==game.lobby)duplicate=true;
            if(duplicate)continue;
            const char* name=friendName_(friends_,id);
            candidates_.push_back({game.lobby,id,name?name:"Steam friend"});request_(matchmaking_,game.lobby);
        }
        refreshUntil_=now+4000;
    }
    void Join(size_t index) {
        if(pending_){state_="正在处理上一个房间操作，请稍候";return;}
        if(index>=entries_.size()){state_="请先刷新并选择好友房间";return;}
        const auto selected=entries_[index];
        if(!Tagged(selected.lobby)){state_="该房间已失效或游戏版本不一致，请刷新";return;}
        // GetLobbyOwner requires membership. A joinable two-seat room should belong
        // to the selected friend. Verify that assumption only after LobbyEnter.
        if(!IndividualSteamId(selected.friendId)||selected.friendId==own_){state_="好友信息不可用，请刷新";return;}
        Leave();cancel_=false;creating_=false;pendingLobby_=selected.lobby;pendingHost_=selected.friendId;
        pending_=join_(matchmaking_,pendingLobby_);state_=pending_?"正在加入好友房间":"加入房间请求失败";
    }
    void Tick(uint64_t now) {
        if(pending_) {
            bool failed=false;
            if(completed_(utils_,pending_,&failed)) {
                if(failed) { state_="Steam 房间调用失败";pending_=0; }
                else if(creating_) {
                    Created answer{};
                    const bool ok=result_(utils_,pending_,&answer,sizeof(answer),513,&failed);pending_=0;
                    if(!ok||failed||answer.result!=1||!answer.lobby)state_="Steam 未能创建房间";
                    else if(cancel_)leave_(matchmaking_,answer.lobby);
                    else {
                        const bool tagged=setData_(matchmaking_,answer.lobby,"ac8flight",kLobbyVersion)
                            &&setData_(matchmaking_,answer.lobby,"ac8flight_build",build_.c_str());
                        if(!tagged){leave_(matchmaking_,answer.lobby);state_="无法写入模组房间标记";}
                        else Adopt(answer.lobby,own_);
                    }
                } else {
                    Entered answer{};
                    const bool ok=result_(utils_,pending_,&answer,sizeof(answer),504,&failed);pending_=0;
                    const bool entered=ok&&!failed&&answer.response==1&&answer.lobby==pendingLobby_;
                    if(!entered)state_="无法加入房间（可能已满或已关闭）";
                    else if(cancel_||!Tagged(answer.lobby)||owner_(matchmaking_,answer.lobby)!=pendingHost_) {
                        leave_(matchmaking_,answer.lobby);state_="房间已变更，已取消加入";
                    } else Adopt(answer.lobby,pendingHost_);
                }
            }
        }
        if(now<nextPoll_)return;nextPoll_=now+250;
        if(refreshUntil_) {
            entries_.clear();
            for(const auto& entry:candidates_)if(Tagged(entry.lobby))entries_.push_back(entry);
            if(now>=refreshUntil_) {
                refreshUntil_=0;
            }
        }
        if(!room_)return;
        if(owner_(matchmaking_,room_)!=host_ || !Tagged(room_)) { Leave();state_="房主离开或房间标记变更，已断开";return; }
        const int count=count_(matchmaking_,room_);
        if(count<1||count>2){Leave();state_="房间成员状态异常，已断开";return;}
        const int desired=count<2?1:0;
        if(host_==own_ && joinableState_!=desired && joinable_(matchmaking_,room_,desired!=0))joinableState_=desired;
        peer_=0;bool ownPresent=false;
        for(int i=0;i<count;++i) {
            const uint64_t id=memberId_(matchmaking_,room_,i);
            if(id==own_){ownPresent=true;continue;}
            const char* build=member_(matchmaking_,room_,id,"ac8flight_build");
            if(build && build_==build)peer_=id;
        }
        if(!ownPresent){Leave();state_="已不在房间中";return;}
        state_=peer_?"双方已在房间":
            (count==1?"房间已创建，等待好友加入":"等待好友模组确认游戏版本…");
    }
};

