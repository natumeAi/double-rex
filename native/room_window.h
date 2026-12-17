#pragma once
// Owned popup, constrained to the game's client area. All operations run on
// the Steam worker. Never enter Windows' modal move/resize loop on that thread.
class RoomWindow {
    using Action=panel::Action;
    HWND window_=nullptr,game_=nullptr;
    Rooms* rooms_=nullptr;
    panel::View view_;
    Status status_=Status::SteamUnavailable;
    Action hover_=panel::None,pressed_=panel::None,focus_=panel::None;
    int x_=0,y_=0,width_=0,height_=0,preferred_=0,page_=0;
    POINT origin_{},drag_{};
    int startWidth_=0;
    bool folded_=false,shown_=false,placed_=false;
    uint64_t pressedLobby_=0,noticeEnd_=0,lastToggle_=0,revision_=0;
    std::wstring notice_;
    std::string custom_,draft_;
    HHOOK keys_=nullptr;
    static inline std::atomic<HWND> inputTarget_{nullptr};
    static inline std::atomic<bool> editing_{false};
    static constexpr UINT panelKey=WM_APP+6;

    // A non-activating popup never receives WM_KEYDOWN. Route just the panel
    // shortcuts on the owning game's UI thread, only while the popup is open.
    static LRESULT CALLBACK RouteKey(int code,WPARAM remove,LPARAM data) {
        HWND target=inputTarget_.load();
        if(code==HC_ACTION && remove==PM_REMOVE && target) {
            auto& msg=*reinterpret_cast<MSG*>(data);
            HWND owner=GetWindow(target,GW_OWNER);
            if(msg.hwnd==owner && GetForegroundWindow()==owner &&
                (msg.message==WM_KEYDOWN || msg.message==WM_KEYUP) &&
                GetKeyState(VK_CONTROL)>=0 && GetKeyState(VK_MENU)>=0) {
                WPARAM key=msg.wParam;
                bool letter=key>='A' && key<='Z';
                if(key==VK_ESCAPE || key==VK_RETURN || key==VK_TAB || key==VK_SPACE ||
                    (key>=VK_LEFT && key<=VK_DOWN) || (editing_ && (letter || key==VK_BACK || (key>='0' && key<='9')))) {
                    if(msg.message==WM_KEYDOWN && (!(msg.lParam&(1LL<<30)) || key==VK_BACK)) {
                        const bool shift=GetKeyState(VK_SHIFT)<0;
                        if(letter && shift==((GetKeyState(VK_CAPITAL)&1)!=0))key+='a'-'A';
                        PostMessageW(target,panelKey,key,shift);
                    }
                    msg.message=WM_NULL;
                }
            }
        }
        return CallNextHookEx(nullptr,code,remove,data);
    }
    void StopKeys() {
        inputTarget_=nullptr;editing_=false;draft_.clear();
        if(keys_){UnhookWindowsHookEx(keys_);keys_=nullptr;}
    }
    void SaveCall(const std::string& value) {
        if(!ValidCallsign(value)){Notice(L"呼号只允许 1–12 个英文字母。");return;}
        if(!WriteBlob(Root()/L"callsign.txt",value.data(),static_cast<DWORD>(value.size()))) {
            Notice(L"无法保存 callsign.txt");return;
        }
        custom_=value;editing_=false;
        Notice(custom_.empty()?L"已恢复默认呼号":L"呼号已保存");
    }

    static std::wstring Wide(const std::string& str) {
        const int n=MultiByteToWideChar(CP_UTF8,0,str.c_str(),-1,nullptr,0);
        if(n<=1)return {};
        std::wstring result(static_cast<size_t>(n),0);
        MultiByteToWideChar(CP_UTF8,0,str.c_str(),-1,result.data(),n);
        result.pop_back();
        for(auto& c:result)if(c<L' ')c=L' ';
        return result;
    }
    bool Visible()const{return window_ && IsWindowVisible(window_);}
    void Redraw(){if(window_)InvalidateRect(window_,nullptr,FALSE);}
    panel::Layout Layout()const{return panel::Layout(view_,width_,height_);}
    void Place() {
        RECT area{};POINT top{};
        if(!GetClientRect(game_,&area)||!ClientToScreen(game_,&top)||area.right<64||area.bottom<64)return;
        const int w=area.right,h=area.bottom;
        const auto dpi=GetDpiForWindow(game_);
        const int natural=std::max(MulDiv(panel::Width,static_cast<int>(dpi?dpi:96),96),h*panel::Width/1200);
        width_=panel::FitWidth(w,h,preferred_?preferred_:natural);
        height_=MulDiv(width_,folded_?panel::Title:panel::Height,panel::Width);
        if(!placed_){x_=(w-width_)/2;y_=(h-height_)/3;placed_=true;}
        x_=std::clamp(x_,0,w-width_);y_=std::clamp(y_,0,h-height_);
        RECT current{};GetWindowRect(window_,&current);
        if(current.left!=top.x+x_||current.top!=top.y+y_||current.right-current.left!=width_||current.bottom-current.top!=height_) {
            SetWindowPos(window_,nullptr,top.x+x_,top.y+y_,width_,height_,SWP_NOACTIVATE|SWP_NOZORDER);
            Redraw();
        }
    }
    void Hide() {
        StopKeys();
        if(GetCapture()==window_)ReleaseCapture();
        ShowWindow(window_,SW_HIDE);
        shown_=false;view_.id.clear();notice_.clear();hover_=pressed_=focus_=panel::None;
        lastToggle_=GetTickCount64();
    }
    void Notice(const wchar_t* text) {
        notice_=text;noticeEnd_=GetTickCount64()+2400;
    }
    bool CopyId() {
        const auto id=std::to_wstring(rooms_->OwnId());
        const SIZE_T bytes=(id.size()+1)*sizeof(wchar_t);
        auto memory=GlobalAlloc(GMEM_MOVEABLE,bytes);
        if(!memory)return false;
        auto ptr=GlobalLock(memory);
        if(!ptr){GlobalFree(memory);return false;}
        std::memcpy(ptr,id.c_str(),bytes);GlobalUnlock(memory);
        bool copied=false;
        if(OpenClipboard(window_)) {
            copied=EmptyClipboard()&&SetClipboardData(CF_UNICODETEXT,memory);
            CloseClipboard();
        }
        if(!copied)GlobalFree(memory);
        return copied;
    }
    uint64_t Lobby(Action a)const {
        return a==panel::JoinFirst?view_.lobbies[0]:a==panel::JoinSecond?view_.lobbies[1]:0;
    }
    void Activate(Action a) {
        if(a==panel::Close){Hide();return;}
        if(a==panel::EditCall) {
            if(editing_)SaveCall(draft_);
            else if(keys_){draft_.clear();noticeEnd_=0;editing_=true;}
            else Notice(L"当前无法接收键盘输入。");
            return;
        }
        if(a==panel::ClearCall) {
            if(editing_){editing_=false;noticeEnd_=0;}
            else SaveCall("");
            return;
        }
        if(a==panel::Fold){
            editing_=false;
            folded_=!folded_;view_.folded=folded_;focus_=panel::None;Place();Redraw();return;
        }
        if(a==panel::Report) {
            std::ostringstream entry;
            entry<<"panel status="<<Name(status_)<<" role="<<static_cast<unsigned>(rooms_?rooms_->LocalRole():Role::Solo)
                 <<" peer="<<(rooms_ && rooms_->PeerId()?"present":"none")
                 <<" rooms="<<(rooms_?rooms_->Entries().size():0);
            for(auto* pilot:{&view_.self,&view_.other})
                entry<<" pilot="<<(pilot->phase?pilot->phase:'-')<<"/"<<pilot->missionId<<"/"<<pilot->planeId;
            Notice(Log(Root(),entry.str())?L"状态已写入 steam-bridge.log":L"无法写入日志，请检查文件大小和权限。");
        }
        if(!rooms_)return;
        switch(a) {
        case panel::Reveal:shown_=!shown_;break;
        case panel::Copy:Notice(CopyId()?L"已复制完整 Steam ID":L"无法访问剪贴板，请重试。");break;
        case panel::Prev:case panel::Next:
            page_=std::clamp(page_+(a==panel::Next?1:-1),0,view_.pages-1);break;
        case panel::Refresh:page_=0;rooms_->Refresh(GetTickCount64());break;
        case panel::Host:rooms_->Host();break;
        case panel::Leave:rooms_->Leave();break;
        case panel::JoinFirst:case panel::JoinSecond:{
            const auto id=Lobby(a);
            const auto& list=rooms_->Entries();
            for(size_t i=0;i<list.size();++i)if(list[i].lobby==id) {
                rooms_->Join(i);return;
            }
            Notice(L"这个房间已失效，请刷新。");break;
        }
        default:break;
        }
    }
    void Key(WPARAM key,bool shift) {
        if(editing_) {
            noticeEnd_=0;
            if(key==VK_ESCAPE)editing_=false;
            else if(key==VK_RETURN)SaveCall(draft_);
            else if(key==VK_BACK){if(!draft_.empty())draft_.pop_back();}
            else if(draft_.size()<12 && ((key>='A' && key<='Z') || (key>='a' && key<='z')))
                draft_.push_back(static_cast<char>(key));
            else Notice(L"呼号只允许 1–12 个英文字母。");
            return;
        }
        if(key==VK_ESCAPE){Hide();return;}
        auto layout=Layout();
        std::vector<Action> enabled;
        for(auto& b:layout.controls)if(b.enabled)enabled.push_back(b.action);
        auto it=std::find(enabled.begin(),enabled.end(),focus_);
        if(key==VK_TAB || key==VK_LEFT || key==VK_RIGHT || key==VK_UP || key==VK_DOWN) {
            const bool back=key==VK_LEFT||key==VK_UP||(key==VK_TAB&&shift);
            if(back)focus_=it==enabled.begin()?enabled.back():*std::prev(it);
            else focus_=it==enabled.end()||std::next(it)==enabled.end()?enabled.front():*std::next(it);
            Redraw();
        } else if((key==VK_RETURN||key==VK_SPACE) && it!=enabled.end())Activate(focus_);
    }
    void Paint() {
        PAINTSTRUCT paint{};HDC out=BeginPaint(window_,&paint);
        HDC dc=CreateCompatibleDC(out);
        auto bitmap=CreateCompatibleBitmap(out,width_,height_);
        if(dc && bitmap) {
            auto old=SelectObject(dc,bitmap);
            panel::Draw(dc,Layout(),view_,hover_,pressed_,focus_);
            BitBlt(out,0,0,width_,height_,dc,0,0,SRCCOPY);
            SelectObject(dc,old);
        }
        if(bitmap)DeleteObject(bitmap);
        if(dc)DeleteDC(dc);
        EndPaint(window_,&paint);
    }
    LRESULT Handle(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        const POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        switch(message) {
        case WM_CLOSE:Hide();return 0;
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:Paint();return 0;
        case panelKey:if(Visible())Key(wp,lp!=0);return 0;
        case WM_MOUSEWHEEL:
            if(!folded_ && view_.pages>1)Activate(GET_WHEEL_DELTA_WPARAM(wp)>0?panel::Prev:panel::Next);
            return 0;
        case WM_LBUTTONDOWN:
            pressed_=Layout().Hit(pt);pressedLobby_=Lobby(pressed_);focus_=panel::None;
            GetCursorPos(&drag_);origin_={x_,y_};startWidth_=width_;
            SetCapture(window);Redraw();return 0;
        case WM_LBUTTONUP:{
            auto a=pressed_;auto id=pressedLobby_;
            ReleaseCapture();pressed_=panel::None;
            if(a!=panel::None && Layout().Hit(pt)==a && Lobby(a)==id)Activate(a);
            Redraw();return 0;
        }
        case WM_CAPTURECHANGED:pressed_=panel::None;Redraw();return 0;
        case WM_MOUSELEAVE:hover_=panel::None;Redraw();return 0;
        case WM_MOUSEMOVE:{
            if(pressed_==panel::Move||pressed_==panel::Resize) {
                POINT pos{};GetCursorPos(&pos);
                if(pressed_==panel::Move){x_=origin_.x+pos.x-drag_.x;y_=origin_.y+pos.y-drag_.y;}
                else preferred_=std::max(1,startWidth_+static_cast<int>(pos.x-drag_.x));
                Place();return 0;
            }
            const auto hit=Layout().Hit(pt);
            SetCursor(LoadCursorW(nullptr,hit==panel::Resize?IDC_SIZENWSE:hit==panel::Move?IDC_SIZEALL:
                                  hit==panel::None?IDC_ARROW:IDC_HAND));
            if(hit!=hover_) {
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,window,0};TrackMouseEvent(&track);
                hover_=hit;Redraw();
            }
            return 0;
        }
        default:return DefWindowProcW(window,message,wp,lp);
        }
    }
    static LRESULT CALLBACK Procedure(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto* self=reinterpret_cast<RoomWindow*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if(message==WM_NCCREATE) {
            self=static_cast<RoomWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->window_=window;
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(!self)return DefWindowProcW(window,message,wp,lp);
        try {return self->Handle(window,message,wp,lp);}
        catch(...){self->StopKeys();ShowWindow(window,SW_HIDE);return 0;}
    }
    void PumpMessages() {
        MSG msg;
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}
    }
public:
    RoomWindow() {
        std::ifstream file(Root()/L"callsign.txt",std::ios::binary);
        char data[13]{};
        if(file) {
            file.read(data,sizeof(data));
            std::string value(data,static_cast<size_t>(file.gcount()));
            if(ValidCallsign(value))custom_=value;
        }
    }
    ~RoomWindow(){StopKeys();if(IsWindow(window_))DestroyWindow(window_);}
    std::string Callsign()const {
        if(!custom_.empty())return custom_;
        if(!rooms_)return {};
        const auto name=rooms_->PlayerName(rooms_->OwnId());
        if(!name.empty() && ValidCallsign(name))return name;
        return rooms_->LocalRole()==Role::Guest?"Guest":"Host";
    }
    void SetRooms(Rooms* rooms){rooms_=rooms;shown_=false;page_=0;}
    void Toggle() {
        const auto now=GetTickCount64();
        if(now-lastToggle_<220)return; // one F6 may reach both UE4SS and the popup
        if(Visible()){Hide();return;}
        HWND target=GetForegroundWindow();DWORD pid=0;
        if(!target || GetWindowThreadProcessId(target,&pid)==GetCurrentThreadId() || pid!=GetCurrentProcessId())return;
        if(game_!=target || !IsWindow(window_)) {
            if(IsWindow(window_))DestroyWindow(window_);
            game_=target;placed_=false;
            WNDCLASSW cls{};cls.lpfnWndProc=Procedure;cls.hInstance=g_module;
            cls.lpszClassName=L"AC8SteamFlightPanel";cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
            RegisterClassW(&cls);
            window_=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_NOACTIVATE,cls.lpszClassName,L"AC8 co-op",
                WS_POPUP,0,0,1,1,game_,nullptr,g_module,this);
            if(!window_){Log(Root(),"panel creation failed");return;}
            SetLayeredWindowAttributes(window_,0,245,LWA_ALPHA);
        }
        lastToggle_=now;folded_=false;view_.folded=false;
        if(rooms_ && rooms_->LocalRole()==Role::Solo && !rooms_->Pending() && !rooms_->Searching()) {
            page_=0;rooms_->Refresh(now);
        }
        Place();ShowWindow(window_,SW_SHOWNOACTIVATE);Redraw();
        keys_=SetWindowsHookExW(WH_GETMESSAGE,RouteKey,g_module,GetWindowThreadProcessId(game_,nullptr));
        if(keys_)inputTarget_=window_;
    }
    void Pump(){
        PumpMessages();
        if(!Visible())return;
        const auto front=GetForegroundWindow();
        if(!IsWindow(game_)||IsIconic(game_)||(front && front!=game_ && front!=window_)){Hide();return;}
        Place();
    }
    panel::View Snapshot(Status status,Supply supply,const Packet& local) {
        panel::View next;
        next.editing=editing_;next.call=Wide(next.editing?draft_:Callsign());
        next.folded=folded_;next.mission=panel::Mission(local);
        if(GetTickCount64()<noticeEnd_)next.notice=notice_;
        if(!rooms_)next.session=L"正在等待游戏连接 Steam…";
        else {
            if(rooms_->Revision()!=revision_){revision_=rooms_->Revision();page_=0;}
            next.user=Wide(rooms_->PlayerName(rooms_->OwnId()));
            next.id=panel::Identifier(rooms_->OwnId(),shown_);next.shown=shown_;
            next.session=Wide(rooms_->Summary());next.pending=rooms_->Pending();
            const Role role=rooms_->LocalRole();
            next.joined=role!=Role::Solo;
            if(next.joined) {
                next.session=(role==Role::Host?L"房主    ":L"加入方    ")+next.session;
                if(rooms_->PeerId()) {
                    next.peer=Wide(rooms_->PlayerName(rooms_->PeerId()));
                    next.detail=panel::Transport(status);next.supply=panel::SupplyText(supply);
                }
            } else {
                const auto& entries=rooms_->Entries();
                next.searching=rooms_->Searching();
                next.pages=std::max(1,(static_cast<int>(entries.size())+panel::PageSize-1)/panel::PageSize);
                next.page=page_=std::clamp(page_,0,next.pages-1);
                for(int i=0;i<panel::PageSize;++i) {
                    size_t idx=page_*panel::PageSize+i;
                    if(idx>=entries.size())break;
                    next.names[i]=Wide(entries[idx].name);next.lobbies[i]=entries[idx].lobby;
                }
            }
        }
        return next;
    }
    void Update(Status status,Supply supply,const Packet& local,const std::wstring& locator,const Packet* remote) {
        status_=status;
        if(!Visible())return;
        auto next=Snapshot(status,supply,local);
        if(next.joined){
            panel::Roster(next,local,remote);
            if(remote)next.peerCall=Wide(remote->callsign);
        }
        if(!locator.empty() && next.joined)next.detail=L"已连接    "+locator;
        if(view_!=next){view_=std::move(next);Redraw();}
    }
#ifdef AC8_TESTING
    // Exercise the production control visibility, hit testing and actions without
    // creating a real game window or sending any desktop input.
    void TestAction(Action wanted) {
        view_=Snapshot(status_,Supply::Unknown,Packet{});
        panel::Layout layout(view_,760,430);
        for(const auto& b:layout.controls)if(b.action==wanted) {
            const RECT r=b.box;
            const auto hit=layout.Hit({(r.left+r.right)/2,(r.top+r.bottom)/2});
            if(hit==wanted)Activate(hit);
            return;
        }
    }
    void TestEditCall() {
        editing_=true;draft_.clear();
        for(char c:std::string_view("IceFox"))Key(c,false);
        Key(VK_RETURN,false);
    }
#endif
    void Wait() {
        // Dispatch pointer and keyboard events without changing the 20 Hz transport cadence.
        const uint64_t until=GetTickCount64()+50;
        for(;;) {
            const auto now=GetTickCount64();
            if(now>=until)return;
            if(MsgWaitForMultipleObjectsEx(0,nullptr,static_cast<DWORD>(until-now),
                    QS_ALLINPUT,MWMO_INPUTAVAILABLE)!=WAIT_OBJECT_0)return;
            PumpMessages();
        }
    }
};
