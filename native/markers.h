// Local projection only. No game render hooks or input handling.
#pragma once

inline void DrawPeerFrame(HDC dc,RECT area) {
    FillRect(dc,&area,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    // Black is transparent on this layered window. Only the outer edge is green.
    SetDCBrushColor(dc,RGB(75,255,133));
    const int thickness=area.right>=36?2:1;
    for(int i=0;i<thickness;++i) {
        FrameRect(dc,&area,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        InflateRect(&area,-1,-1);
    }
}

class Markers {
    HWND box_=nullptr;
    HWND guide_=nullptr;
    std::wstring label_;
    bool displaying_=false;
    uint64_t lastSequence_=0, changedAt_=0;
    MarkerFrame frame_{};
    static constexpr wchar_t kClass[]=L"AC8CoopFlightMarker";
    static LRESULT CALLBACK Draw(HWND window,UINT msg,WPARAM wp,LPARAM lp) {
        if(msg==WM_NCHITTEST)return HTTRANSPARENT;
        if(msg==WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc=BeginPaint(window,&ps);
            RECT area{};GetClientRect(window,&area);
            if(area.right!=area.bottom) {
                wchar_t text[128]{};
                GetWindowTextW(window,text,static_cast<int>(std::size(text)));
                SetDCBrushColor(dc,RGB(8,25,28));
                FillRect(dc,&area,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(92,255,157));
                HFONT font=panel::Font(area.bottom*3/5,L"Microsoft YaHei UI",FW_BOLD);
                auto previous=SelectObject(dc,font);
                DrawTextW(dc,text,-1,&area,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
                SelectObject(dc,previous);DeleteObject(font);
                EndPaint(window,&ps);return 0;
            }
            DrawPeerFrame(dc,area);
            EndPaint(window,&ps);return 0;
        }
        return DefWindowProcW(window,msg,wp,lp);
    }
    static HWND Create(int width,int height) {
        WNDCLASSW wc{};wc.lpfnWndProc=Draw;wc.hInstance=g_module;wc.lpszClassName=kClass;
        RegisterClassW(&wc);
        HWND box=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            kClass,L"",WS_POPUP,0,0,width,height,nullptr,nullptr,g_module,nullptr);
        if(box && !SetLayeredWindowAttributes(box,RGB(0,0,0),width!=height?226:255,width!=height?LWA_ALPHA:LWA_COLORKEY)) {
            DestroyWindow(box);return nullptr;
        }
        return box;
    }
public:
    ~Markers(){if(guide_)DestroyWindow(guide_);if(box_)DestroyWindow(box_);}
    const char* Update(const fs::path& root,const Inbox& inbox,uint64_t now,const std::wstring& locator) {
        if(!inbox.packet.active && !displaying_)return "inactive";
        HWND game=GetForegroundWindow();
        DWORD pid=0;const auto thread=GetWindowThreadProcessId(game,&pid);
        RECT rect{};POINT origin{};
        displaying_=inbox.packet.active && pid==GetCurrentProcessId() && !IsIconic(game)
            && thread!=GetCurrentThreadId()
            && GetClientRect(game,&rect) && ClientToScreen(game,&origin);
        if(displaying_) {
            MarkerFrame sample{};
            if(ReadBlob(root/L"markers.state",&sample,sizeof(sample)) && Matches(sample,inbox)
                && sample.sequence!=lastSequence_) {
                frame_=sample;lastSequence_=sample.sequence;changedAt_=now;
            }
        } else changedAt_=0;
        const auto point=frame_.points[0];
        const int size=2*std::clamp<int>(MulDiv(rect.bottom,10,1080),9,40),half=size/2;
        const bool fresh=changedAt_ && now-changedAt_<=200 && frame_.nonce==inbox.packet.nonce
            && frame_.generation==inbox.packet.generation;
        const bool inView=fresh && point.x>=half && point.y>=half
            && point.x<=rect.right-half && point.y<=rect.bottom-half;
        bool placed=false;
        if(inView) {
            if(!box_)box_=Create(size,size);
            if(box_)placed=SetWindowPos(box_,HWND_TOPMOST,origin.x+point.x-half,origin.y+point.y-half,
                size,size,SWP_NOACTIVATE|SWP_SHOWWINDOW)!=FALSE;
        } else if(box_ && IsWindowVisible(box_))ShowWindow(box_,SW_HIDE);
        // Keep a heading-relative cue even without a projection. No screen coordinates
        // or locator text are received from the other computer.
        if(displaying_ && !inView && !locator.empty() && rect.right>=320 && rect.bottom>=200) {
            const int height=std::min<int>(std::clamp<int>(rect.bottom/44,26,54),rect.right/14);
            const int width=height*14;
            if(!guide_)guide_=Create(width,height);
            if(guide_) {
                if(label_!=locator) {
                    label_=locator;
                    SetWindowTextW(guide_,label_.c_str());InvalidateRect(guide_,nullptr,FALSE);
                }
                placed=SetWindowPos(guide_,HWND_TOPMOST,origin.x+(rect.right-width)/2,origin.y+rect.bottom*4/5,
                    width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW)!=FALSE;
            }
        } else if(guide_ && IsWindowVisible(guide_))ShowWindow(guide_,SW_HIDE);
        if(!inbox.packet.active)return "inactive";
        if(!displaying_)return thread==GetCurrentThreadId()?"panel_focus":"background";
        if(inView)return placed?"box_placed":"box_failed";
        if(locator.empty() || rect.right<320 || rect.bottom<200)return "guide_unavailable";
        if(!placed)return "guide_failed";
        if(!fresh)return "guide_no_fresh_frame";
        return point.x<0 || point.y<0?"guide_no_projection":"guide_outside";
    }
};
