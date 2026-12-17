#pragma once
#include <numbers>
#include <charconv>
#include <string_view>
// Rendering and hit testing share one layout, in 96 DPI client coordinates.
// This header is also used by the offline panel tests.
namespace panel {
constexpr int Width=608, Height=344, Title=32, PageSize=2;
constexpr COLORREF white=RGB(234,241,252), muted=RGB(155,164,177), line=RGB(62,70,82);
enum Action { None, Fold, Close, Reveal, Copy, Prev, Next, JoinFirst, JoinSecond,
              Host, Refresh, Leave, Report, EditCall, ClearCall, Move, Resize };
struct Pilot {
    std::wstring mission=L"—",aircraft=L"—",state=L"未就绪";
    uint32_t missionId=0,planeId=0;
    char phase=0;
    bool operator==(const Pilot&)const=default;
};
struct View {
    std::wstring user,id,session,mission,detail,peer,supply,notice,call,peerCall;
    std::array<std::wstring,PageSize> names;
    std::array<uint64_t,PageSize> lobbies{};
    Pilot self,other;
    int page=0,pages=1;
    bool joined=false,pending=false,searching=false,shown=false,folded=false,editing=false;
    bool operator==(const View&)const=default;
};
inline std::wstring CampaignLabel(uint32_t raw) {
    if(!raw)return L"—";
    if(raw==1)return L"Prologue";
    if(raw>31)return L"ID "+std::to_wstring(raw); // custom mission IDs are not campaign numbers
    return std::wstring(raw<=10?L"Mission0":L"Mission")+std::to_wstring(raw-1);
}
inline std::wstring Aircraft(uint32_t id) {
    // Only label IDs confirmed in flight captures. Unknown variants keep their actual IDs.
    if(id==21010)return L"Su-57";
    if(id==37010)return L"Su-30SM";
    return id?L"ID "+std::to_wstring(id):L"—";
}
inline Pilot Selection(const ac8::Packet* packet) {
    Pilot p;
    if(!packet)return p;
    std::string_view path(packet->world);
    if(packet->active) {
        constexpr std::string_view prefix="/Game/Maps/Ingame/Mission";
        if(!path.starts_with(prefix))return p;
        path.remove_prefix(prefix.size());
        auto parsed=std::from_chars(path.data(),path.data()+path.size(),p.missionId);
        if(parsed.ec!=std::errc{} || p.missionId>9999 || parsed.ptr==path.data()+path.size()
            || (*parsed.ptr!='/' && *parsed.ptr!='.'))return {};
        p.phase='F';p.state=L"飞行中";
    } else if(path.starts_with("AC8H1:") && path.size()>=13 && path[7]==':') {
        p.phase=path[6];path.remove_prefix(8);
        uint32_t ticket=0,echo=0;
        auto number=[&](uint32_t& out,bool last) {
            const auto end=path.data()+path.size();
            auto parsed=std::from_chars(path.data(),end,out);
            if(parsed.ec!=std::errc{})return false;
            if(last)return parsed.ptr==end;
            if(parsed.ptr==end || *parsed.ptr!=':')return false;
            path.remove_prefix(parsed.ptr-path.data()+1);return true;
        };
        if(!number(p.missionId,false) || !number(ticket,false) || !number(echo,true)
            || !ticket || p.missionId>9999)return {};
        switch(p.phase) {
        case 'H':p.state=L"未准备";break;
        case 'S':p.state=L"已准备";break;
        case 'C':p.state=L"双方已准备";break;
        case 'L':p.state=L"已载入";break;
        case 'G':p.state=L"出击中";break;
        case 'X':p.state=L"需重新准备";break;
        default:return {};
        }
    } else return p;
    p.planeId=packet->aircraft;p.aircraft=Aircraft(p.planeId);
    p.mission=CampaignLabel(p.missionId);
    return p;
}
inline void Roster(View& v,const ac8::Packet& local,const ac8::Packet* peer) {
    v.self=Selection(&local);v.other=Selection(peer);
    const auto& a=v.self;const auto& b=v.other;
    if(!peer)v.other.state=v.peer.empty()?L"未加入":L"等待数据";
    if(!a.phase && !b.phase)return;
    if(a.phase=='F' && b.phase=='F')return;
    if(a.phase=='X' || b.phase=='X')v.detail=L"出击未确认，请离房并返回机库重新选择 SORTIE";
    else if(!peer)v.detail=L"等待队友的机库数据";
    else if(!a.missionId || !b.missionId)v.detail=L"等待双方确认任务，任务未知时不能出击";
    else if(a.missionId!=b.missionId)v.detail=L"任务不同，无法共同出击，请选择同一任务";
    else if(!a.planeId || !b.planeId)v.detail=L"等待双方选择机体";
    else if(a.planeId!=b.planeId)v.detail=L"机型不同，请选择相同机型";
    else if(a.phase=='G')v.detail=L"双方已确认，正在出击";
    else if(a.phase=='C')v.detail=L"双方已准备，正在同步出击";
    else if(a.phase=='L' || a.phase=='S')v.detail=L"已准备，等待队友确认出击";
    else if(b.phase=='S' || b.phase=='L')v.detail=L"队友已准备，等待你出击";
    else if(a.phase=='H')v.detail=L"在机库选择 SORTIE 准备出击";
    if(a.phase=='S' || a.phase=='L' || a.phase=='X')v.supply=L"退出联机等待可点「离开房间」";
}
inline std::wstring Identifier(uint64_t id,bool shown) {
    if(!id)return L"—";
    auto text=std::to_wstring(id);
    if(!shown && text.size()>4)text.replace(0,text.size()-4,text.size()-4,L'*');
    return text;
}
inline std::wstring Mission(const ac8::Packet& local) {
    const auto p=Selection(&local);
    return p.phase?p.mission+L"    /    "+p.aircraft:L"暂无飞行任务";
}
// UE coordinates are in cm. Clock position follows aircraft heading, not a free camera.
inline std::wstring Locator(const ac8::Packet& local,const ac8::Inbox& inbox) {
    const auto& peer=inbox.packet;
    if(!local.active || !peer.active || inbox.role==ac8::Role::Solo ||
        inbox.status!=static_cast<uint32_t>(ac8::Status::Connected))return {};
    const double dx=(peer.x-local.x)/100,dy=(peer.y-local.y)/100,dz=(peer.z-local.z)/100;
    const auto distance=std::llround(std::hypot(dx,dy,dz));
    const auto altitude=std::llround(dz);
    if(distance<1)return L"队友    位置重合";
    std::wstring heading;
    if(std::hypot(dx,dy)<1)heading=dz>0?L"正上方":L"正下方";
    else {
        const auto bearing=std::atan2(dy,dx)*180/std::numbers::pi-local.yaw;
        const int hour=static_cast<int>(std::lround(std::remainder(bearing,360.)/30));
        heading=std::to_wstring(hour<=0?hour+12:hour)+L" 点钟";
    }
    const auto range=distance<1000 ? std::to_wstring(distance)+L" m" :
        std::to_wstring((distance+50)/1000)+L"."+std::to_wstring((distance+50)/100%10)+L" km";
    return L"队友    "+heading+L"    "+range+L"    高差 "+(altitude>0?L"+":L"")+std::to_wstring(altitude)+L" m";
}
inline const wchar_t* Transport(ac8::Status status) {
    using ac8::Status;
    switch(status) {
    case Status::Disabled:return L"请选择相同任务和机型，进入可操控飞行";
    case Status::Waiting:case Status::WaitingAck:return L"正在确认双方的飞行状态";
    case Status::Connected:return L"已连接，正在接收好友飞机位置";
    case Status::BuildMismatch:return L"双方游戏版本不一致";
    case Status::MapMismatch:return L"双方选择的任务不同";
    case Status::AircraftMismatch:return L"本测试版需要双方选择相同机型";
    case Status::PeerInactive:return L"等待好友进入可操控飞行";
    case Status::Stale:return L"连接中断，等待恢复";
    case Status::SendError:return L"Steam 消息发送失败，正在重试";
    case Status::InvalidPeer:return L"好友身份不可用";
    default:return L"";
    }
}
inline const wchar_t* SupplyText(ac8::Supply supply) {
    using ac8::Supply;
    switch(supply) {
    case Supply::Outside:return L"补给预览    本机在区域外";
    case Supply::Waiting:return L"补给预览    等待另一名玩家进入";
    case Supply::HostReady:return L"补给预览    全员已进入区域，房主判定通过";
    case Supply::Together:return L"补给预览    双方已进入区域，等待房主";
    default:return L"";
    }
}
struct Button { Action action; RECT box; const wchar_t* label; bool enabled; };
struct Layout {
    int width,height;
    bool folded;
    std::vector<Button> controls;
    int X(int x)const{return MulDiv(x,width,Width);}
    int Y(int y)const{return MulDiv(y,height,folded?Title:Height);}
    RECT Rect(int x,int y,int w,int h)const{return {X(x),Y(y),X(x+w),Y(y+h)};}
    Layout(const View& v,int w,int h):width(w),height(h),folded(v.folded) {
        auto add=[&](Action a,int x,int y,int bw,int bh,const wchar_t* label,bool enabled=true) {
            controls.push_back({a,Rect(x,y,bw,bh),label,enabled});
        };
        add(Fold,0,0,34,Title,L"");
        add(Close,Width-36,0,36,Title,L"");
        if(folded)return;
        add(EditCall,433,37,76,25,v.editing?L"保存":L"改呼号");
        add(ClearCall,516,37,76,25,v.editing?L"取消":L"清空");
        const bool ready=!v.id.empty(),available=ready&&!v.joined&&!v.pending;
        add(Reveal,464,68,60,25,v.shown?L"隐藏":L"显示",ready);
        add(Copy,531,68,61,25,L"复制",ready);
        if(!v.joined) {
            if(v.pages>1) {
                add(Prev,462,168,62,24,L"上一页",v.page>0);
                add(Next,531,168,61,24,L"下一页",v.page+1<v.pages);
            }
            for(int i=0;i<PageSize;++i)if(v.lobbies[i])
                add(i?JoinSecond:JoinFirst,16,199+30*i,60,25,L"加入",available);
        }
        add(Host,16,270,106,31,L"创建房间",available);
        add(Refresh,130,270,125,31,L"刷新好友房间",available&&!v.searching);
        add(Leave,263,270,106,31,L"离开房间",v.joined||v.pending);
        add(Report,377,270,140,31,L"写入状态日志");
    }
    Action Hit(POINT p)const {
        if(p.x<0||p.y<0||p.x>=width||p.y>=height)return None;
        for(const auto& b:controls)if(PtInRect(&b.box,p))return b.enabled?b.action:None;
        if(p.y<Y(Title))return Move;
        if(!folded && p.x>=X(Width-20) && p.y>=Y(Height-20))return Resize;
        return None;
    }
};

inline int FitWidth(int availableW,int availableH,int preferred) {
    int fit=std::min(availableW-12,static_cast<int>((availableH-12)*Width/Height));
    return std::max(1,std::min(fit,std::max(preferred,Width*3/4)));
}
inline HFONT Font(int height,const wchar_t* name,int weight=FW_NORMAL) {
    return CreateFontW(-height,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,name);
}
inline void Draw(HDC dc,const Layout& l,const View& v,Action hover,Action pressed,Action focus) {
    const int saved=SaveDC(dc);
    SetBkMode(dc,TRANSPARENT);
    SelectObject(dc,GetStockObject(DC_BRUSH));SelectObject(dc,GetStockObject(NULL_PEN));
    auto fill=[&](RECT r,COLORREF color){
        SetDCBrushColor(dc,color);FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    auto text=[&](RECT r,const std::wstring& str,COLORREF color,HFONT font,bool center=false){
        SelectObject(dc,font);SetTextColor(dc,color);
        DrawTextW(dc,str.c_str(),-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|
                  (center?DT_CENTER:DT_LEFT));
    };
    auto rect=[&](int x,int y,int w,int h){return l.Rect(x,y,w,h);};
    HFONT title=Font(l.X(20),L"Consolas",FW_BOLD),body=Font(l.X(17),L"Microsoft YaHei UI"),
          small=Font(l.X(15),L"Microsoft YaHei UI"),mono=Font(l.X(17),L"Consolas");
    fill({0,0,l.width,l.height},RGB(13,16,21));
    fill(rect(0,0,Width,Title),RGB(42,73,116));
    text(rect(35,0,320,Title),L"AC8 co-op",white,title);
    if(!v.folded) {
        auto divider=[&](int y){fill(rect(13,y,582,1),line);};
        text(rect(16,38,205,25),L"Steam Flight  v0.5.0",muted,mono);
        text(rect(227,38,48,25),L"呼号",muted,small);
        fill(rect(275,37,150,25),v.editing?RGB(34,63,92):RGB(20,30,41));
        text(rect(282,37,139,25),v.call+(v.editing?L"_":L""),RGB(135,241,174),mono);
        text(rect(16,67,175,26),v.user.empty()?L"Steam":v.user,white,body);
        text(rect(202,67,78,26),L"Steam ID",muted,mono);
        text(rect(287,67,171,26),v.id.empty()?L"—":v.id,white,mono);
        divider(102);
        text(rect(16,110,576,25),v.session,white,body);
        if(v.joined) {
            auto row=[&](int y,const std::wstring& name,const Pilot& p) {
                text(rect(16,y,165,24),name,white,small);
                text(rect(190,y,133,24),p.mission,white,mono);
                text(rect(330,y,135,24),p.aircraft,white,small);
                text(rect(470,y,122,24),p.state,p.phase && p.phase!='H'?RGB(117,235,168):muted,small);
            };
            text(rect(16,135,165,19),L"玩家",muted,small);
            text(rect(190,135,133,19),L"任务",muted,small);
            text(rect(330,135,135,19),L"机体",muted,small);
            text(rect(470,135,122,19),L"出击状态",muted,small);
            row(155,L"我    "+v.user,v.self);
            row(180,v.peer.empty()?L"队友":L"队友   "+(v.peerCall.empty()?v.peer:v.peerCall),v.other);
            text(rect(16,207,576,24),v.detail,muted,small);
            text(rect(16,232,576,23),v.supply,RGB(145,197,248),small);
        } else {
            text(rect(16,137,576,25),L"当前任务    "+v.mission,white,body);
            text(rect(16,167,330,26),L"好友的房间",white,body);
            if(v.pages>1)text(rect(323,167,134,26),std::to_wstring(v.page+1)+L" / "+std::to_wstring(v.pages),muted,mono,true);
            if(!v.lobbies[0])text(rect(16,198,576,27),v.id.empty()?L"Steam 连接后可查找好友房间":
                v.searching?L"正在查找好友房间…":L"暂无可加入的房间。好友建房后可刷新列表。",muted,body);
            for(int i=0;i<PageSize;++i)if(v.lobbies[i])
                text(rect(87,199+i*30,505,25),v.names[i],white,body);
        }
        divider(260);
        text(rect(16,309,565,25),v.notice.empty()?(v.editing?L"输入 1–12 个英文字母，Enter 保存，Esc 取消。":
            L"按 F6 或 Esc 关闭面板，已加入的房间会保留。"):v.notice,
             v.notice.empty()?muted:RGB(142,202,255),small);
        SetDCBrushColor(dc,RGB(64,100,148));
        POINT grip[]={{l.X(Width-17),l.height-2},{l.width-2,l.Y(Height-17)},{l.width-2,l.height-2}};
        Polygon(dc,grip,3);
    }
    for(const auto& b:l.controls) {
        const bool hot=b.action==hover||b.action==focus;
        if(b.action>Close||hot)
            fill(b.box,!b.enabled?RGB(24,38,54):b.action==pressed?RGB(30,94,166):
                 hot?RGB(53,115,181):RGB(35,71,108));
        if(b.action==Fold) {
            SetDCBrushColor(dc,white);
            POINT down[]={{l.X(10),l.Y(12)},{l.X(24),l.Y(12)},{l.X(17),l.Y(22)}};
            POINT right[]={{l.X(13),l.Y(9)},{l.X(23),l.Y(16)},{l.X(13),l.Y(23)}};
            Polygon(dc,v.folded?right:down,3);
        } else if(b.action==Close) {
            text(b.box,L"×",white,title,true);
        } else text(b.box,b.label,b.enabled?white:RGB(120,136,155),small,true);
        if(b.action==focus)DrawFocusRect(dc,&b.box);
    }
    RECT outer{0,0,l.width,l.height};
    SetDCBrushColor(dc,RGB(68,89,118));FrameRect(dc,&outer,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    RestoreDC(dc,saved);
    DeleteObject(title);DeleteObject(mono);DeleteObject(body);DeleteObject(small);
}
}
