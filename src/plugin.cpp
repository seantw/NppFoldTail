#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <map>
#include <memory>
#include <cstring>
#include <string>
#include <string_view>
#include "tail.h"
#include "version.h"
#include "resource.h"

// Minimal, public Notepad++ plugin ABI. No SDK binaries required.
struct NppData { HWND npp, main, second; };
struct ScintillaNotification {
    NMHDR header;
    LRESULT position;
    int ch,modifiers,modificationType;
    const char* text;
    LRESULT length,linesAdded;
    UINT message;
    WPARAM wParam;
    LPARAM lParam;
    LRESULT line;
    int foldLevelNow,foldLevelPrev,margin,listType,x,y,token;
    LRESULT annotationLinesAdded;
    int updated;
};
namespace sciNotify {
enum : UINT { UpdateUI=2007, Modified=2008 };
enum : int { ChangeFold=0x8, UpdateVScroll=0x4, UpdateHScroll=0x8 };
}
struct ShortcutKey { bool ctrl, alt, shift; UCHAR key; };
struct FuncItem {
    wchar_t name[64]; void (__cdecl *command)(); int id;
    bool checked; ShortcutKey* shortcut;
};
namespace sci {
enum : UINT {
    GetStyleAt=2010, GetLine=2153, GetLineCount=2154, PositionFromLine=2167,
    LineLength=2350, GetLexer=4002, GetLastChild=2224, GetLineVisible=2228,
    GetFoldExpanded=2230, ToggleFold=2231, GetFoldLevel=2223,
    SetMarginWidthN=2242, GetMarginWidthN=2243,
    SetMarginMaskN=2244, GetMarginMaskN=2245,
    GetFirstVisibleLine=2152, LinesOnScreen=2370, DocLineFromVisible=2221,
    ToggleFoldShowText=2700, FoldDisplayTextSetStyle=2701,
    FoldDisplayTextGetStyle=2707, GetDocPointer=2357,
    FoldHeader=0x2000
};
}
static NppData npp{};
static bool enabled = true;
static bool showFirstComment = false;
static bool showLastComment = false;
static bool cssFolding = true;
static bool markdownFolding = false;
static bool markdownBlocks = false;
static bool textFolding = false;
static bool customLineSpacing = false;
static int extraAscent = 0,extraDescent = 0;
struct PreviewBitmap {
    HBITMAP bitmap{};
    HWND overlay{};
    LOGFONTW font{};
    COLORREF foreground{}, commentColour{}, background{};
    COLORREF markerForeground{}, markerBackground{};
    int width{}, height{}, extraAscent{}, extraDescent{};
    ~PreviewBitmap() {if(overlay) DestroyWindow(overlay);if(bitmap) DeleteObject(bitmap);}
};
struct Visual {
    bool visible=true;
    RECT mask{}, dots{};
    int x{}, y{}, height{}, style{};
    int commentStyle{};
    bool verticalMarker{};
    bool centerMarker{};
    int dotSize=2,dotStep=4,markerPadding{};
    int markerSpan() const {return dotStep*2+dotSize;}
    size_t commentStart{};
    LRESULT selectionTrigger{}, blockEnd{};
    std::wstring text, tip;
    LRESULT doc{};
    std::unique_ptr<PreviewBitmap> cache;
};
struct View {
    HWND window{};
    UINT_PTR timer{};
    UINT_PTR redrawTimer{};
    LRESULT doc{};
    int originalStyle{};
    bool busy{};
    bool preparingPaint{};
    bool presentationActive{};
    bool settingFoldFlags{};
    bool addedClipChildren{};
    bool markdownFile{},textFile{},udlBraceActive{},customFoldsActive{};
    bool redrawPending{};
    LRESULT pathDocument{},customFoldBuffer{};
    ULONGLONG pathCheckedAt{};
    bool textFoldMarginCaptured{};
    LRESULT originalTextFoldMarginWidth{};
    LRESULT originalTextFoldMarginMask{};
    bool spacingCaptured{},settingSpacing{};
    int originalAscent{},originalDescent{};
    WPARAM originalFoldFlags=16; // Notepad++ default: line after contracted fold.
    bool coloursCaptured{};
    bool colourSet[2]{};
    LRESULT colours[2]{};
    std::map<LRESULT, Visual> visuals;
    HWND tooltip{};
    LRESULT pressed=-1;
};
static View views[2];
static bool supportsPreview(const View& v,int lexer) {
    return lexer==foldtail::userDefined ? v.udlBraceActive : foldtail::supported(lexer);
}
static LRESULT send(HWND w, UINT m, WPARAM a=0, LPARAM b=0) {
    return SendMessage(w,m,a,b);
}
static bool presentationEnabled(const View& v) {
    const auto lexer=static_cast<int>(send(v.window,sci::GetLexer));
    return enabled && (v.customFoldsActive || supportsPreview(v,lexer));
}
static int textFoldMarginWidth(HWND w) {
    using GetDpiForWindowFn=UINT (WINAPI*)(HWND);
    const auto user32=GetModuleHandleW(L"user32.dll");
    const auto address=user32?GetProcAddress(user32,"GetDpiForWindow"):nullptr;
    GetDpiForWindowFn getDpi{};
    static_assert(sizeof(getDpi)==sizeof(address));
    std::memcpy(&getDpi,&address,sizeof(getDpi));
    const auto dpi=getDpi?static_cast<int>(getDpi(w)):96;
    return MulDiv(14,dpi,96);
}
static void updateTextFoldMargin(View& v,bool needed) {
    constexpr WPARAM foldMargin=3; // Notepad++ 8.9.8.1+: line number=0, symbols=1, history=2, folding=3.
    const auto folderMask=static_cast<LRESULT>(static_cast<LONG>(0xFE000000u));
    const auto width=send(v.window,sci::GetMarginWidthN,foldMargin);
    const auto mask=send(v.window,sci::GetMarginMaskN,foldMargin);
    if(needed) {
        if(!v.textFoldMarginCaptured) {
            v.originalTextFoldMarginWidth=width;
            v.originalTextFoldMarginMask=mask;
            v.textFoldMarginCaptured=true;
        }
        const auto desiredWidth=textFoldMarginWidth(v.window);
        if(width!=desiredWidth)
            send(v.window,sci::SetMarginWidthN,foldMargin,desiredWidth);
        if(static_cast<DWORD>(mask)!=0xFE000000u)
            send(v.window,sci::SetMarginMaskN,foldMargin,folderMask);
    } else if(v.textFoldMarginCaptured) {
        if(width==textFoldMarginWidth(v.window))
            send(v.window,sci::SetMarginWidthN,foldMargin,v.originalTextFoldMarginWidth);
        if(static_cast<DWORD>(mask)==0xFE000000u)
            send(v.window,sci::SetMarginMaskN,foldMargin,v.originalTextFoldMarginMask);
        v.textFoldMarginCaptured=false;
    }
}
static void applyLineSpacing(View& v) {
    const bool active=enabled && customLineSpacing;
    if(active && !v.spacingCaptured) {
        v.originalAscent=static_cast<int>(send(v.window,2526));
        v.originalDescent=static_cast<int>(send(v.window,2528));
        v.spacingCaptured=true;
    }
    if(!v.spacingCaptured) return;
    const auto above=active?extraAscent:v.originalAscent;
    const auto below=active?extraDescent:v.originalDescent;
    v.settingSpacing=true;
    if(send(v.window,2526)!=above) send(v.window,2525,above);
    if(send(v.window,2528)!=below) send(v.window,2527,below);
    v.settingSpacing=false;
    if(!active) v.spacingCaptured=false;
}
static void suppressLines(View& v) {
    for(int i=0;i<2;++i) {
        auto element=80+i; // SC_ELEMENT_FOLD_LINE / SC_ELEMENT_HIDDEN_LINE.
        bool set=send(v.window,2756,element)!=0; // SCI_GETELEMENTISSET
        auto colour=send(v.window,2754,element); // SCI_GETELEMENTCOLOUR
        if(!v.coloursCaptured) { v.colourSet[i]=set; v.colours[i]=colour; }
        if(!set || colour!=0) send(v.window,2753,element,0); // transparent RGBA
    }
    v.coloursCaptured=true;
}
static void restoreLines(View& v) {
    if(!v.coloursCaptured) return;
    for(int i=0;i<2;++i) {
        if(v.colourSet[i]) send(v.window,2753,80+i,v.colours[i]);
        else send(v.window,2755,80+i); // SCI_RESETELEMENTCOLOUR
    }
    v.coloursCaptured=false;
}
static bool applyPresentation(View& v) {
    applyLineSpacing(v);
    const bool active=presentationEnabled(v);
    if(active!=v.presentationActive) {
        send(v.window,sci::FoldDisplayTextSetStyle,active?0:v.originalStyle);
        v.settingFoldFlags=true;
        send(v.window,2233,active?0:v.originalFoldFlags);
        v.settingFoldFlags=false;
        v.presentationActive=active;
        InvalidateRect(v.window,nullptr,FALSE);
    }
    if(active) suppressLines(v); else restoreLines(v);
    return active;
}
static std::string readLine(HWND w, LRESULT line) {
    auto n = send(w,sci::LineLength,line);
    if (n <= 0 || n > 8192) return "";
    std::string s(static_cast<size_t>(n)+1,'\0');
    auto copied=send(w,sci::GetLine,line,reinterpret_cast<LPARAM>(s.data()));
    s.resize(static_cast<size_t>(std::max<LRESULT>(0,copied)));
    return s;
}
#include "css.h"
#include "markdown.h"
struct TailInfo { std::string suffix, raw; LRESULT line=-1; };
static TailInfo label(View& v, LRESULT header,int lexer) {
    const auto w=v.window;
    if (!supportsPreview(v,lexer)) return {};
    auto last=send(w,sci::GetLastChild,header,-1);
    // Stay strictly inside the hidden range: do not duplicate visible closing lines.
    for (auto line=last; line>header && line>=last-8; --line) {
        if (send(w,sci::GetLineVisible,line)) return {};
        auto s=readLine(w,line);
        auto pos=send(w,sci::PositionFromLine,line);
        bool code=false;
        for(size_t i=0;i<s.size();++i)
            if (!std::isspace(static_cast<unsigned char>(s[i])) &&
                !foldtail::comment(lexer,syntaxStyle(w,pos+i,lexer)))
                code=true;
        if (!code) continue;
        auto result=foldtail::tail(s,lexer,[&](size_t i){
            return syntaxStyle(w,pos+i,lexer);
        });
        return {result,s,line};
    }
    return {};
}
#include "visual.h"
static constexpr UINT_PTR redrawTimerId=0x46545343;
static void schedulePreviewRedraw(View& v) {
    if(!IsWindow(v.window)) return;
    if(!v.redrawPending) {
        v.redrawPending=true;
        send(v.tooltip,TTM_POP);
        for(auto& entry:v.visuals) {
            auto& visual=entry.second;
            if(!visual.visible) continue;
            auto ti=tool(v,entry.first);
            send(v.tooltip,TTM_DELTOOLW,0,reinterpret_cast<LPARAM>(&ti));
            if(visual.cache && visual.cache->overlay) ShowWindow(visual.cache->overlay,SW_HIDE);
            InvalidateRect(v.window,&visual.mask,FALSE);
            visual.visible=false;
        }
    }
    if(v.redrawTimer) KillTimer(v.window,v.redrawTimer);
    v.redrawTimer=SetTimer(v.window,redrawTimerId,70,nullptr);
    if(!v.redrawTimer) v.redrawPending=false;
}
static void extendFoldSelection(View& v) {
    if(!enabled || send(v.window,2570)!=1 || send(v.window,2423)!=0) return; // Single stream selection only.
    auto anchor=send(v.window,2009), caret=send(v.window,2008);
    if(anchor==caret) return;
    auto start=std::min(anchor,caret),end=std::max(anchor,caret);
    for(const auto& entry:v.visuals) {
        const auto& visual=entry.second;
        if(!visual.visible) continue;
        if(send(v.window,sci::GetFoldExpanded,entry.first)) continue;
        if(start<visual.selectionTrigger && end>=visual.selectionTrigger && end<visual.blockEnd)
            end=visual.blockEnd;
    }
    if(end!=std::max(anchor,caret)) {
        // Select actual source bytes, never the synthetic display text.
        if(caret>anchor) send(v.window,2160,anchor,end); // SCI_SETSEL
        else send(v.window,2160,end,caret);
    }
}
static const Visual* collapsedVisual(View& v,LRESULT line) {
    auto found=v.visuals.find(line);
    if(found==v.visuals.end() || !found->second.visible ||
        send(v.window,sci::GetFoldExpanded,line)) return nullptr;
    return &found->second;
}
static void placeCaret(HWND w,LRESULT position) {
    send(w,2160,position,position); // SCI_SETSEL: no source text is changed.
    send(w,2169); // SCI_SCROLLCARET
}
static void placeCaretAfterFold(View& v,LRESULT line,const Visual& visual) {
    const auto visible=send(v.window,2220,line); // SCI_VISIBLEFROMDOCLINE
    const auto next=send(v.window,sci::DocLineFromVisible,visible+1);
    placeCaret(v.window,next>line && next<send(v.window,sci::GetLineCount)?
        send(v.window,sci::PositionFromLine,next):visual.selectionTrigger);
}
static bool navigateFold(View& v,WPARAM key) {
    if(send(v.window,2570)!=1 || send(v.window,2423)!=0 ||
        send(v.window,2008)!=send(v.window,2009)) return false;
    const auto caret=send(v.window,2008);
    const auto line=send(v.window,2166,caret); // SCI_LINEFROMPOSITION
    const auto visual=collapsedVisual(v,line);
    if(visual && (key==VK_END || (key==VK_RIGHT && caret>=visual->selectionTrigger))) {
        placeCaretAfterFold(v,line,*visual);
        return true;
    }
    if(key==VK_LEFT && caret==send(v.window,sci::PositionFromLine,line)) {
        const auto visible=send(v.window,2220,line);
        if(visible>0) {
            const auto previous=send(v.window,sci::DocLineFromVisible,visible-1);
            if(const auto before=collapsedVisual(v,previous)) {
                placeCaret(v.window,before->selectionTrigger);
                return true;
            }
        }
    }
    return false;
}
static void clampFoldCaret(View& v) {
    if(send(v.window,2570)!=1 || send(v.window,2423)!=0 ||
        send(v.window,2008)!=send(v.window,2009)) return;
    const auto caret=send(v.window,2008);
    if(const auto visual=collapsedVisual(v,send(v.window,2166,caret)))
        if(caret>visual->selectionTrigger) placeCaret(v.window,visual->selectionTrigger);
}
static LRESULT CALLBACK subclass(HWND w,UINT msg,WPARAM a,LPARAM b,UINT_PTR id,DWORD_PTR ref) {
    auto& v=*reinterpret_cast<View*>(ref);
    if((msg==2525 || msg==2527) && !v.settingSpacing && v.spacingCaptured) {
        if(msg==2525) v.originalAscent=static_cast<int>(a);
        else v.originalDescent=static_cast<int>(a);
        if(enabled && customLineSpacing) a=msg==2525?extraAscent:extraDescent;
    }
    if(msg==WM_PAINT) {
        // Place child overlays before Scintilla paints, so its clipping region
        // already excludes their new positions after a scroll.
        if(!v.preparingPaint && !v.redrawPending) {
            v.preparingPaint=true;
            try { update(v); paintVisuals(v); } catch (...) { v.busy=false; }
            v.preparingPaint=false;
        }
        return DefSubclassProc(w,msg,a,b);
    }
    const bool control=(GetKeyState(VK_CONTROL)&0x8000)!=0;
    const bool alt=(GetKeyState(VK_MENU)&0x8000)!=0;
    const bool shift=(GetKeyState(VK_SHIFT)&0x8000)!=0;
    if(enabled && msg==WM_KEYDOWN && !control && !alt &&
        (a==VK_LEFT || a==VK_RIGHT || a==VK_UP || a==VK_DOWN || a==VK_HOME || a==VK_END)) {
        try { if(!v.redrawPending) {
            update(v);
            if(!shift && navigateFold(v,a)) {paintVisuals(v);return 0;}
        }} catch (...) {v.busy=false;}
        auto result=DefSubclassProc(w,msg,a,b);
        try { if(!v.redrawPending) {
            update(v);
            if(shift) extendFoldSelection(v);else clampFoldCaret(v);
            paintVisuals(v);
        }} catch (...) {v.busy=false;}
        return result;
    }
    if(enabled && (msg==WM_LBUTTONDOWN || msg==WM_LBUTTONUP)) {
        try { update(v); } catch (...) { v.busy=false; }
        auto line=hit(v,GET_X_LPARAM(b),GET_Y_LPARAM(b));
        if(msg==WM_LBUTTONDOWN && line>=0) {
            v.pressed=line; SetFocus(w); SetCapture(w); return 0;
        }
        if(msg==WM_LBUTTONUP && v.pressed>=0) {
            auto pressed=v.pressed;v.pressed=-1;
            if(GetCapture()==w) ReleaseCapture();
            if(line==pressed && send(w,sci::GetDocPointer)==v.doc && !send(w,sci::GetFoldExpanded,line)) {
                send(w,sci::ToggleFold,line);
                send(v.tooltip,TTM_POP);
                clearVisuals(v);
                InvalidateRect(w,nullptr,FALSE);
            }
            return 0;
        }
        if(msg==WM_LBUTTONDOWN && line<0 && !shift && !control && !alt) {
            POINT point{GET_X_LPARAM(b),GET_Y_LPARAM(b)};
            for(const auto& entry:v.visuals) {
                const auto& visual=entry.second;
                if(visual.visible && PtInRect(&visual.mask,point)) {
                    SetFocus(w);
                    if(point.x>=visual.dots.right) placeCaretAfterFold(v,entry.first,visual);
                    else placeCaret(w,visual.selectionTrigger);
                    return 0;
                }
            }
        }
    }
    if(msg==WM_CAPTURECHANGED) v.pressed=-1;
    if(msg==WM_MOUSEMOVE && enabled && (GetCapture()!=w || v.pressed>=0) &&
        hit(v,GET_X_LPARAM(b),GET_Y_LPARAM(b))>=0) {
        // The ellipsis is our hit target, not editable text. Scintilla's normal
        // mouse-move handler would replace IDC_HAND with its text cursor.
        SetCursor(LoadCursor(nullptr,IDC_HAND));
        if(v.tooltip) {
            MSG event{};event.hwnd=w;event.message=msg;event.wParam=a;event.lParam=b;
            event.time=static_cast<DWORD>(GetMessageTime());GetCursorPos(&event.pt);
            send(v.tooltip,TTM_RELAYEVENT,0,reinterpret_cast<LPARAM>(&event));
        }
        return 0;
    }
    if(msg==WM_SETCURSOR && enabled) {
        POINT p{};GetCursorPos(&p);ScreenToClient(w,&p);
        if(hit(v,p.x,p.y)>=0) {SetCursor(LoadCursor(nullptr,IDC_HAND));return TRUE;}
    }
    if(msg==2233) { // SCI_SETFOLDFLAGS: remember host updates, suppress fold lines.
        if(!v.settingFoldFlags) v.originalFoldFlags=a;
        if(presentationEnabled(v)) a=0;
    }
    if(msg==WM_TIMER && a==v.redrawTimer) {
        KillTimer(w,v.redrawTimer);v.redrawTimer=0;
        if(v.redrawPending) {
            v.redrawPending=false;
            try { update(v);paintVisuals(v); } catch (...) {v.busy=false;}
        }
        return 0;
    }
    if(msg==WM_TIMER && a==v.timer) {
        // Never let allocation failures escape a Windows callback.
        if(!v.redrawPending) try { update(v); } catch (...) { v.busy=false; send(w,WM_SETREDRAW,TRUE); }
        return 0;
    }
    if(msg==WM_NCDESTROY) {
        clearVisuals(v); if(v.tooltip) DestroyWindow(v.tooltip); v.tooltip=nullptr;
        KillTimer(w,v.timer);if(v.redrawTimer) KillTimer(w,v.redrawTimer);
        v.redrawTimer=0;v.redrawPending=false;
        RemoveWindowSubclass(w,subclass,id); v.window=nullptr;
    }
    if(enabled && (msg==WM_LBUTTONUP || (msg==WM_MOUSEMOVE && (a&MK_LBUTTON)) ||
        (msg==WM_KEYUP && (a==VK_SHIFT || a==VK_LEFT || a==VK_RIGHT || a==VK_UP || a==VK_DOWN || a==VK_HOME || a==VK_END)))) {
        auto result=DefSubclassProc(w,msg,a,b);
        try {update(v);extendFoldSelection(v);paintVisuals(v);} catch (...) {v.busy=false;}
        return result;
    }
    return DefSubclassProc(w,msg,a,b);
}
static void start() {
    HWND handles[]={npp.main,npp.second};
    for(int i=0;i<2;++i) {
        auto& v=views[i];
        if(v.window || !IsWindow(handles[i])) continue;
        v.window=handles[i];
        const auto windowStyle=GetWindowLongPtr(v.window,GWL_STYLE);
        v.addedClipChildren=(windowStyle&WS_CLIPCHILDREN)==0;
        if(v.addedClipChildren) SetWindowLongPtr(v.window,GWL_STYLE,windowStyle|WS_CLIPCHILDREN);
        v.originalStyle=static_cast<int>(send(v.window,sci::FoldDisplayTextGetStyle));
        if(SetWindowSubclass(v.window,subclass,0x46544149,reinterpret_cast<DWORD_PTR>(&v))) {
            v.timer=SetTimer(v.window,0x46544149,200,nullptr);
            createTooltip(v);
            update(v);
        }
    }
}
static void toggle();
static void showSettings();
static constexpr wchar_t projectUrl[]=L"https://github.com/seantw/NppFoldTail";
static HRESULT CALLBACK aboutCallback(HWND window,UINT notification,WPARAM,LPARAM,LONG_PTR) {
    if(notification==TDN_HYPERLINK_CLICKED) {
        const auto result=ShellExecuteW(window,L"open",projectUrl,nullptr,nullptr,SW_SHOWNORMAL);
        if(reinterpret_cast<INT_PTR>(result)<=32)
            MessageBoxW(window,L"Unable to open the browser.\n\nhttps://github.com/seantw/NppFoldTail",L"NppFoldTail",MB_OK|MB_ICONWARNING);
    }
    return S_OK;
}
static void about() {
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize=sizeof(dialog);
    dialog.hwndParent=npp.npp;
    dialog.dwFlags=TDF_ENABLE_HYPERLINKS|TDF_ALLOW_DIALOG_CANCELLATION|TDF_POSITION_RELATIVE_TO_WINDOW;
    dialog.dwCommonButtons=TDCBF_OK_BUTTON;
    dialog.pszWindowTitle=L"NppFoldTail";
    dialog.pszMainInstruction=L"NppFoldTail " NPPFOLDTAIL_VERSION_W L" (x64)";
    dialog.pszContent=L"A Notepad++ plugin for cleaner, more readable code folding.\n\n"
        L"<a href=\"https://github.com/seantw/NppFoldTail\">https://github.com/seantw/NppFoldTail</a>";
    dialog.pfCallback=aboutCallback;
    if(FAILED(TaskDialogIndirect(&dialog,nullptr,nullptr,nullptr)))
        MessageBoxW(npp.npp,L"NppFoldTail " NPPFOLDTAIL_VERSION_W L" (x64)\n\n"
            L"A Notepad++ plugin for cleaner, more readable code folding.\n\nhttps://github.com/seantw/NppFoldTail",L"NppFoldTail",MB_OK);
}
static FuncItem commands[]={
    {L"Enable",toggle,0,true,nullptr},
    {L"Settings...",showSettings,0,false,nullptr},
    {L"",nullptr,0,false,nullptr},
    {L"About NppFoldTail",about,0,false,nullptr}
};
static std::wstring settingsPath;
static void loadSettings() {
    constexpr UINT getConfigDir=WM_USER+1000+46; // NPPM_GETPLUGINSCONFIGDIR
    const auto length=send(npp.npp,getConfigDir);
    if(length<=0 || length>32767) return;
    std::vector<wchar_t> directory(static_cast<size_t>(length)+1,L'\0');
    if(!send(npp.npp,getConfigDir,directory.size(),reinterpret_cast<LPARAM>(directory.data()))) return;
    settingsPath=directory.data();
    if(settingsPath.empty()) return;
    CreateDirectoryW(settingsPath.c_str(),nullptr);
    if(settingsPath.back()!=L'\\') settingsPath+=L'\\';
    settingsPath+=L"NppFoldTail.ini";
    enabled=GetPrivateProfileIntW(L"Settings",L"Enable",1,settingsPath.c_str())!=0;
    showFirstComment=GetPrivateProfileIntW(L"Settings",L"FirstComment",0,settingsPath.c_str())!=0;
    showLastComment=GetPrivateProfileIntW(L"Settings",L"LastComment",0,settingsPath.c_str())!=0;
    cssFolding=GetPrivateProfileIntW(L"Settings",L"CssFolding",1,settingsPath.c_str())!=0;
    markdownFolding=GetPrivateProfileIntW(L"Settings",L"MarkdownFolding",0,settingsPath.c_str())!=0;
    markdownBlocks=GetPrivateProfileIntW(L"Settings",L"MarkdownBlocks",0,settingsPath.c_str())!=0;
    textFolding=GetPrivateProfileIntW(L"Settings",L"TextFolding",0,settingsPath.c_str())!=0;
    customLineSpacing=GetPrivateProfileIntW(L"Settings",L"CustomLineSpacing",0,settingsPath.c_str())!=0;
    extraAscent=std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Settings",L"ExtraAscent",0,settingsPath.c_str())),0,20);
    extraDescent=std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Settings",L"ExtraDescent",0,settingsPath.c_str())),0,20);
    commands[0].checked=enabled;
    CheckMenuItem(GetMenu(npp.npp),commands[0].id,MF_BYCOMMAND|(enabled?MF_CHECKED:MF_UNCHECKED));
}
static bool saveSettings() {
    bool saved=!settingsPath.empty();
    if(saved) {
        saved=WritePrivateProfileStringW(L"Settings",L"Enable",enabled?L"1":L"0",settingsPath.c_str())!=0;
        saved=(WritePrivateProfileStringW(L"Settings",L"FirstComment",showFirstComment?L"1":L"0",settingsPath.c_str())!=0) && saved;
        saved=(WritePrivateProfileStringW(L"Settings",L"LastComment",showLastComment?L"1":L"0",settingsPath.c_str())!=0) && saved;
        saved=(WritePrivateProfileStringW(L"Settings",L"CssFolding",cssFolding?L"1":L"0",settingsPath.c_str())!=0) && saved;
        saved=(WritePrivateProfileStringW(L"Settings",L"MarkdownFolding",markdownFolding?L"1":L"0",settingsPath.c_str())!=0) && saved;
        saved=(WritePrivateProfileStringW(L"Settings",L"MarkdownBlocks",markdownBlocks?L"1":L"0",settingsPath.c_str())!=0) && saved;
        saved=(WritePrivateProfileStringW(L"Settings",L"TextFolding",textFolding?L"1":L"0",settingsPath.c_str())!=0) && saved;
        saved=(WritePrivateProfileStringW(L"Settings",L"CustomLineSpacing",customLineSpacing?L"1":L"0",settingsPath.c_str())!=0) && saved;
        saved=(WritePrivateProfileStringW(L"Settings",L"ExtraAscent",std::to_wstring(extraAscent).c_str(),settingsPath.c_str())!=0) && saved;
        saved=(WritePrivateProfileStringW(L"Settings",L"ExtraDescent",std::to_wstring(extraDescent).c_str(),settingsPath.c_str())!=0) && saved;
    }
    if(!saved) MessageBoxW(npp.npp,L"Unable to save NppFoldTail settings. Check that the plugins config directory is writable.",L"NppFoldTail",MB_OK|MB_ICONWARNING);
    return saved;
}
static void applySettings() {
    commands[0].checked=enabled;
    CheckMenuItem(GetMenu(npp.npp),commands[0].id,MF_BYCOMMAND|(enabled?MF_CHECKED:MF_UNCHECKED));
    for(auto& v:views) if(IsWindow(v.window)) {
        clearVisuals(v);
        update(v);
        InvalidateRect(v.window,nullptr,FALSE);
    }
}
#include "settings.h"
static void toggle() {
    enabled=!enabled;
    saveSettings();
    applySettings();
}
extern "C" {
__declspec(dllexport) BOOL isUnicode() { return TRUE; }
__declspec(dllexport) const wchar_t* getName() { return L"NppFoldTail"; }
__declspec(dllexport) void setInfo(NppData data) { npp=data; }
__declspec(dllexport) FuncItem* getFuncsArray(int* n) { *n=static_cast<int>(sizeof(commands)/sizeof(commands[0])); return commands; }
__declspec(dllexport) void beNotified(NMHDR* notification) {
    if(!notification) return;
    if(notification->code==sciNotify::Modified && !applyingCss) {
        const auto change=reinterpret_cast<const ScintillaNotification*>(notification);
        if(change->modificationType&0xf) { // text, styles or native fold levels changed
            for(auto& view:views) if(view.window==notification->hwndFrom) {
                const auto doc=send(view.window,sci::GetDocPointer);
                cssDocuments[doc].dirty=true;
                auto custom=customFoldDocuments.find(view.customFoldBuffer);
                if(custom!=customFoldDocuments.end() && view.pathDocument==doc) custom->second.dirty=true;
                // SC_MOD_CHANGEFOLD: defer repaint until the fold operation settles.
                if(change->modificationType&sciNotify::ChangeFold) schedulePreviewRedraw(view);
                break;
            }
        }
    }
    if(notification->code==sciNotify::UpdateUI) {
        const auto update=reinterpret_cast<const ScintillaNotification*>(notification);
        if(update->updated&(sciNotify::UpdateVScroll|sciNotify::UpdateHScroll)) {
            for(auto& view:views) if(view.window==notification->hwndFrom) {
                schedulePreviewRedraw(view);
                break;
            }
        }
    }
    if(notification->code==1005) customFoldDocuments.erase(notification->idFrom); // NPPN_FILECLOSED
    if(notification->code==1004 || notification->code==1010 || notification->code==1011) {
        // File opened, buffer activated or language changed: refresh after the
        // host finishes initializing the buffer, in the normal update loop.
        for(auto& view:views) view.pathCheckedAt=0;
        const auto custom=customFoldDocuments.find(notification->idFrom);
        if(custom!=customFoldDocuments.end()) custom->second.dirty=true;
    }
    if(notification->code==1001) {loadSettings();start();} // NPPN_READY
    if(notification->code==1009) { // NPPN_SHUTDOWN
        enabled=false;
        for(auto& v:views) if(IsWindow(v.window)) {
            applyLineSpacing(v);
            refreshCustomFolds(v);
            refreshCssFolds(v.window);
            clearVisuals(v); if(v.tooltip) DestroyWindow(v.tooltip);v.tooltip=nullptr;
            KillTimer(v.window,v.timer);
            if(v.redrawTimer) KillTimer(v.window,v.redrawTimer);
            if(v.addedClipChildren) SetWindowLongPtr(v.window,GWL_STYLE,GetWindowLongPtr(v.window,GWL_STYLE)&~static_cast<LONG_PTR>(WS_CLIPCHILDREN));
            RemoveWindowSubclass(v.window,subclass,0x46544149);
        }
    }
}
__declspec(dllexport) LRESULT messageProc(UINT,WPARAM,LPARAM) { return TRUE; }
}
