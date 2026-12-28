#define _WIN32_WINNT 0x0A00
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

#include <stdio.h>
#include <wchar.h>
#include "../blur.h"

#define APP L"MouseBlur"
#define TRAY (WM_APP+1)
#define TASKNAME L"MouseBlur.Tray.1"
static BOOL (WINAPI *magInit)(void), (WINAPI *magEnd)(void);
static BOOL (WINAPI *showCursor)(BOOL);
static HWND overlay, owner;
static NOTIFYICONDATAW tray;
static UINT taskbar;
static HANDLE guard, heartbeat, concealed;
static HDC surface;
static HBITMAP dib, old;
static uint32_t *bits;
static HCURSOR shape;
static LARGE_INTEGER freq;
static int angle=180, hz=60;
static BOOL enabled, active, ready, hasKey, tracking;
static double lastMotion;

static BOOL loadMag(void){
    HMODULE lib=LoadLibraryExW(L"Magnification.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib) return FALSE;
    FARPROC init=GetProcAddress(lib,"MagInitialize");
    FARPROC end=GetProcAddress(lib,"MagUninitialize");
    FARPROC show=GetProcAddress(lib,"MagShowSystemCursor");
    memcpy(&magInit,&init,sizeof init);
    memcpy(&magEnd,&end,sizeof end);
    memcpy(&showCursor,&show,sizeof show);
    return magInit && magEnd && showCursor && magInit();
}

// Inherited, unnamed handles keep recovery local to this instance.
static int supervise(HANDLE parent,HANDLE tick,HANDLE hidden,HANDLE started){
    if(!loadMag()) return 1;
    HANDLE events[]={parent,tick};
    SetEvent(started);
    for(;;){
        DWORD result=WaitForMultipleObjects(2,events,FALSE,2200);
        if(result==WAIT_OBJECT_0+1) continue;
        if(WaitForSingleObject(hidden,0)==WAIT_OBJECT_0){
            showCursor(TRUE);
            break;
        }
        if(result!=WAIT_TIMEOUT) break;
    }
    magEnd();
    return 0;
}
static BOOL startGuard(void){
    SECURITY_ATTRIBUTES sa={sizeof(sa),NULL,TRUE};
    HANDLE parent=OpenProcess(SYNCHRONIZE,TRUE,GetCurrentProcessId());
    HANDLE started=CreateEventW(&sa,TRUE,FALSE,NULL);
    heartbeat=CreateEventW(&sa,FALSE,FALSE,NULL);
    concealed=CreateEventW(&sa,TRUE,FALSE,NULL);
    WCHAR exe[MAX_PATH],args[256];
    DWORD len=GetModuleFileNameW(NULL,exe,MAX_PATH);
    if(!parent||!started||!heartbeat||!concealed||!len||len>=MAX_PATH) return FALSE;
    swprintf(args,256,L"MouseBlur --guard %p %p %p %p",parent,heartbeat,concealed,started);
    STARTUPINFOW si={0}; si.cb=sizeof si;
    PROCESS_INFORMATION pi={0};
    if(!CreateProcessW(exe,args,NULL,NULL,TRUE,0,NULL,NULL,&si,&pi)) return FALSE;
    CloseHandle(pi.hThread); CloseHandle(parent);
    guard=pi.hProcess;
    HANDLE check[]={guard,started};
    DWORD r=WaitForMultipleObjects(2,check,FALSE,4000);
    CloseHandle(started);
    return r==WAIT_OBJECT_0+1;
}
static double clockMs(void){
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return 1000.0*t.QuadPart/freq.QuadPart;
}
static void restore(void){
    if(active){
        if(showCursor(TRUE)) ResetEvent(concealed);
        ShowWindow(overlay,SW_HIDE);
        active=FALSE;
    }
    tracking=FALSE;
}
static BOOL makeSurface(void){
    BITMAPINFO bi={0};
    bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth=W; bi.bmiHeader.biHeight=-H;
    bi.bmiHeader.biPlanes=1; bi.bmiHeader.biBitCount=32;
    surface=CreateCompatibleDC(NULL);
    dib=CreateDIBSection(surface,&bi,DIB_RGB_COLORS,(void**)&bits,NULL,0);
    if(!surface||!dib) return FALSE;
    old=(HBITMAP)SelectObject(surface,dib);
    return old!=NULL;
}
// Drawing on black and white reconstructs premultiplied BGRA for both
// classic monochrome cursors and alpha-blended colour cursors.
static BOOL readShape(HCURSOR cur){
    ICONINFO info;
    if(!GetIconInfo(cur,&info)) return FALSE;
    BITMAP bm={0};
    GetObjectW(info.hbmColor?info.hbmColor:info.hbmMask,sizeof bm,&bm);
    sw=bm.bmWidth; sh=bm.bmHeight/(info.hbmColor?1:2);
    hx=info.xHotspot; hy=info.yHotspot;
    if(info.hbmColor) DeleteObject(info.hbmColor);
    if(info.hbmMask) DeleteObject(info.hbmMask);
    if(sw<1||sh<1||sw>96||sh>96) return FALSE;
    PatBlt(surface,0,0,sw,sh,BLACKNESS);
    PatBlt(surface,100,0,sw,sh,WHITENESS);
    if(!DrawIconEx(surface,0,0,cur,sw,sh,0,NULL,DI_NORMAL)||
       !DrawIconEx(surface,100,0,cur,sw,sh,0,NULL,DI_NORMAL)) return FALSE;
    GdiFlush();
    int visible=0;
    for(int y=0;y<sh;y++) for(int x=0;x<sw;x++){
        uint64_t v=bits[y*W+x]&0xffffff;
        int a=255-(int)(bits[y*W+x+100]&255)+(int)(v&255);
        if(a>255) a=255;
        visible|=a;
        sprite[y*sw+x]=(v&255)|((v&0xff00)<<8)|((v&0xff0000)<<16)|((uint64_t)a<<48);
    }
    if(visible) shape=cur;
    return visible!=0;
}
static BOOL present(POINT pt,double exposure){
    Rect box=expose(exposure);
    for(int y=0;y<box.h;y++)
        memcpy(bits+y*W,pixels+(box.y+y)*W+box.x,box.w*4);
    POINT dst={pt.x-hx-PAD+box.x,pt.y-hy-PAD+box.y},src={0,0};
    SIZE size={box.w,box.h};
    BLENDFUNCTION blend={AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    return UpdateLayeredWindow(overlay,NULL,&dst,&size,surface,&src,0,&blend,ULW_ALPHA);
}
static void sample(void){
    if(!enabled) return;
    SetEvent(heartbeat);
    CURSORINFO ci={0}; ci.cbSize=sizeof ci;
    if(!GetCursorInfo(&ci)||!ci.hCursor||(!active && !(ci.flags&CURSOR_SHOWING))||
       (ci.flags&CURSOR_SUPPRESSED)){restore();return;}
    double t=clockMs(),ms=angle*1000.0/(360*hz);
    Point p={ci.ptScreenPos.x,ci.ptScreenPos.y,t};
    if(!tracking||shape!=ci.hCursor||t-lastMotion>55){
        restore();
        if(!readShape(ci.hCursor)) return;
        for(int i=0;i<HIST;i++) track[i]=p;
        tracking=TRUE; lastMotion=t; return;
    }
    if(p.x==track[0].x&&p.y==track[0].y){
        if(active&&t-lastMotion>fmax(13,ms)) restore();
        return;
    }
    if(t-lastMotion<1.8) return;
    for(int i=0;i<HIST-1;i++){
        if(fabs(track[i].x-p.x)>PAD||fabs(track[i].y-p.y)>PAD){ restore();return; }
        if(track[i].t<t-ms) break;
    }
    memmove(track+1,track,(HIST-1)*sizeof p);
    track[0]=p; lastMotion=t;
    if(!present(ci.ptScreenPos,ms)){restore();return;}
    if(!active){
        if(WaitForSingleObject(guard,0)!=WAIT_TIMEOUT){enabled=FALSE;return;}
        SetEvent(heartbeat);
        SetEvent(concealed);
        ShowWindow(overlay,SW_SHOWNOACTIVATE);
        if(!showCursor(FALSE)){
            ShowWindow(overlay,SW_HIDE); ResetEvent(concealed);enabled=FALSE;return;
        }
        active=TRUE;
    }
}
static void toggle(void){
    restore();
    enabled=!enabled;
    if(enabled&&WaitForSingleObject(guard,0)!=WAIT_TIMEOUT){
        enabled=FALSE;
        MessageBoxW(owner,L"请退出并重新启动 MouseBlur。",APP,MB_OK|MB_ICONWARNING);
    }
    wcscpy(tray.szTip,enabled?L"MouseBlur · 已开启":L"MouseBlur · 已暂停");
    Shell_NotifyIconW(NIM_MODIFY,&tray);
}
static void menu(void){
    HMENU m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING,1,enabled?L"暂停效果":L"开启效果");
    AppendMenuW(m,MF_SEPARATOR,0,NULL);
    for(int i=45;i<=360;i+=45){
        WCHAR label[64]; swprintf(label,64,L"%d°   %.1f ms",i,i*1000.0/(360*hz));
        AppendMenuW(m,MF_STRING|(i==angle?MF_CHECKED:0),i,label);
    }
    AppendMenuW(m,MF_SEPARATOR,0,NULL);
    AppendMenuW(m,MF_STRING,2,L"退出并恢复光标");
    POINT p;GetCursorPos(&p);SetForegroundWindow(owner);
    int cmd=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,owner,NULL);
    DestroyMenu(m);
    if(cmd==1) toggle();
    if(cmd==2) PostMessageW(owner,WM_CLOSE,0,0);
    if(cmd>=45) angle=cmd;
}
static void refresh(void){
    DEVMODEW mode={0}; mode.dmSize=sizeof mode;
    if(EnumDisplaySettingsW(NULL,ENUM_CURRENT_SETTINGS,&mode)&&mode.dmDisplayFrequency>1)
        hz=mode.dmDisplayFrequency;
}
static LRESULT CALLBACK handler(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(ready){
        if(msg==taskbar){ Shell_NotifyIconW(NIM_ADD,&tray);return 0; }
        switch(msg){
        case WM_INPUT: sample();break;
        case WM_TIMER:
            SetEvent(heartbeat);
            if(WaitForSingleObject(guard,0)!=WAIT_TIMEOUT){restore();enabled=FALSE;}
            if(active) sample();
            return 0;
        case WM_DISPLAYCHANGE: restore();refresh();break;
        case WM_HOTKEY: toggle();return 0;
        case TRAY:
            if(lp==WM_LBUTTONUP) toggle();
            if(lp==WM_RBUTTONUP) menu();
            return 0;
        case WM_ENDSESSION: if(!wp) break; /* fall through */
        case WM_CLOSE: restore();PostQuitMessage(0);return 0;
        }
    }
    return DefWindowProcW(h,msg,wp,lp);
}
static int run(HINSTANCE inst,BOOL testing){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QueryPerformanceFrequency(&freq); refresh();
    WNDCLASSW wc={0};wc.lpfnWndProc=handler;wc.hInstance=inst;wc.lpszClassName=TASKNAME;
    if(!RegisterClassW(&wc)) return 1;
    owner=CreateWindowExW(WS_EX_TOOLWINDOW,TASKNAME,APP,WS_POPUP,0,0,1,1,NULL,NULL,inst,NULL);
    overlay=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|
        WS_EX_TOPMOST|WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,0,0,W,H,NULL,NULL,inst,NULL);
    if(!owner||!overlay||!makeSurface()) return 2;
    if(testing){
        POINT pt={100,100};
        if(selftest()||!readShape(LoadCursorW(NULL,IDC_ARROW))) return 3;
        if(!loadMag()||!startGuard()) return 8;
        magEnd();
        return present(pt,8.33)?0:4;
    }
    if(!loadMag()||!startGuard()) return 5;
    RAWINPUTDEVICE mouse={1,2,RIDEV_INPUTSINK,owner};
    if(!RegisterRawInputDevices(&mouse,1,sizeof mouse)) return 6;
    tray.cbSize=sizeof tray;tray.hWnd=owner;tray.uID=1;
    tray.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE;tray.uCallbackMessage=TRAY;
    tray.hIcon=LoadIconW(NULL,IDI_APPLICATION);
    wcscpy(tray.szTip,L"MouseBlur · 左键暂停，右键设置");
    taskbar=RegisterWindowMessageW(L"TaskbarCreated");
    if(!SetTimer(owner,1,10,NULL)||!Shell_NotifyIconW(NIM_ADD,&tray)) return 7;
    hasKey=RegisterHotKey(owner,1,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,'B');
    ready=enabled=TRUE;
    MSG msg;
    while(GetMessageW(&msg,NULL,0,0)>0){
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    ready=FALSE;
    restore();
    if(hasKey) UnregisterHotKey(owner,1);
    Shell_NotifyIconW(NIM_DELETE,&tray);
    magEnd();
    SelectObject(surface,old);DeleteObject(dib);DeleteDC(surface);
    return 0;
}
int WINAPI wWinMain(HINSTANCE inst,HINSTANCE previous,LPWSTR cmd,int show){
    (void)previous;(void)show;
    HANDLE parent,tick,hidden,started;
    if(swscanf(cmd,L"--guard %p %p %p %p",&parent,&tick,&hidden,&started)==4)
        return supervise(parent,tick,hidden,started);
    if(!wcscmp(cmd,L"--test")) return run(inst,TRUE);
    HWND other=FindWindowW(TASKNAME,APP);
    if(!wcscmp(cmd,L"--quit")){
        if(other) PostMessageW(other,WM_CLOSE,0,0);
        return 0;
    }
    if(other){PostMessageW(other,WM_HOTKEY,1,0);return 0;}
    HANDLE single=CreateMutexW(NULL,FALSE,L"Local\\MouseBlur.Main");
    if(!single||GetLastError()==ERROR_ALREADY_EXISTS) return 0;
    int status=run(inst,FALSE);
    if(status) MessageBoxW(NULL,L"无法启动 MouseBlur。请检查桌面、系统放大 API 和托盘是否可用。",APP,MB_ICONERROR);
    return status;
}
