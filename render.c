#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/shape.h>
#include <signal.h>
#include <poll.h>
#include <X11/extensions/XInput2.h>
#include <sys/prctl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <string.h>

#include "blur.h"
static volatile sig_atomic_t stop;
static void done(int sig){ (void)sig; stop=1; }
static double now(void){
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec*1000.0+t.tv_nsec*1e-6;
}
static int cursor(Display *d){
    XFixesCursorImage *c=XFixesGetCursorImage(d);
    if(!c) return 0;
    sw=c->width; sh=c->height; hx=c->xhot; hy=c->yhot;
    if(sw>96||sh>96||!sw||!sh){ XFree(c); return 0; }
    for(int i=0;i<sw*sh;i++){
        uint64_t v=c->pixels[i];
        sprite[i]=(v&255)|((v&0xff00)<<8)|((v&0xff0000)<<16)|((v&0xff000000)<<24);
    }
    XFree(c); return 1;
}
int main(int argc,char **argv){
    if(argc==2&&!strcmp(argv[1],"--test")) return selftest();
    if(argc!=2) return 1;
    double ms=atof(argv[1])/360.0*1000.0/60.05;
    if(!(ms>=1 && ms<=17)) return 1;
    signal(SIGINT,done); signal(SIGTERM,done); signal(SIGHUP,done);
    if(prctl(PR_SET_PDEATHSIG,SIGTERM)||getppid()==1) return 1;
    Display *d=XOpenDisplay(NULL);
    if(!d) return 2;
    int s=DefaultScreen(d),ev,err,major=5,minor=0;
    Window root=RootWindow(d,s),r,child;
    XVisualInfo vi;
    char name[64]; snprintf(name,sizeof name,"_NET_WM_CM_S%d",s);
    Atom cm=XInternAtom(d,name,False);
    if(!XGetSelectionOwner(d,cm)||!XMatchVisualInfo(d,s,32,TrueColor,&vi)||
       !XFixesQueryExtension(d,&ev,&err)||!XFixesQueryVersion(d,&major,&minor)||major<4) return 2;
    XSetWindowAttributes attr={.override_redirect=True,.background_pixel=0,.border_pixel=0,
        .colormap=XCreateColormap(d,root,vi.visual,AllocNone)};
    Window win=XCreateWindow(d,root,0,0,W,H,0,32,InputOutput,vi.visual,
        CWOverrideRedirect|CWBackPixel|CWBorderPixel|CWColormap,&attr);
    XStoreName(d,win,"MouseBlur");
    XserverRegion empty=XFixesCreateRegion(d,NULL,0);
    XFixesSetWindowShapeRegion(d,win,ShapeInput,0,0,empty);
    XFixesDestroyRegion(d,empty);
    Atom type=XInternAtom(d,"_NET_WM_WINDOW_TYPE",False);
    Atom kind=XInternAtom(d,"_NET_WM_WINDOW_TYPE_DND",False);
    XChangeProperty(d,win,type,XA_ATOM,32,PropModeReplace,(unsigned char*)&kind,1);
    GC gc=XCreateGC(d,win,0,NULL);
    XImage *im=XCreateImage(d,vi.visual,32,ZPixmap,0,(char*)pixels,W,H,32,0);
    if(!im||im->bytes_per_line!=4*W||im->bits_per_pixel!=32) return 2;
    XFixesSelectCursorInput(d,root,XFixesDisplayCursorNotifyMask);
    // Raw movement is only a wakeup. Query the accelerated desktop position.
    int opcode,base,error,xi=0,ma=2,mi=1;
    if(XQueryExtension(d,"XInputExtension",&opcode,&base,&error) &&
       XIQueryVersion(d,&ma,&mi)==Success && (ma>2||mi>=1)){
        unsigned char bits[XIMaskLen(XI_RawMotion)]={0};
        XISetMask(bits,XI_RawMotion);
        XIEventMask watch={XIAllMasterDevices,sizeof bits,bits};
        xi=XISelectEvents(d,root,&watch,1)==Success;
    }
    struct pollfd fd={ConnectionNumber(d),POLLIN,0};
    int first=1, dirty=1, hidden=0, moving=0;
    double last=0,beat=0;
    while(!stop){
        if(!first && !XPending(d)){
            // Fallback for pointer warps or unreported input. Stop blur once
            // the next expected sample has failed to arrive.
            int wait=xi ? 8 : 3;
            if(moving) wait=(int)fmax(1,fmin(wait,ceil(last+fmax(ms,11)-now())));
            poll(&fd,1,wait);
            if(stop) break;
        }
        while(XPending(d)){
            XEvent e; XNextEvent(d,&e);
            if(e.type==ev+XFixesCursorNotify) dirty=1;
            if(e.type==GenericEvent && XGetEventData(d,&e.xcookie))
                XFreeEventData(d,&e.xcookie);
        }
        int x,y,tmpx,tmpy; unsigned mask;
        if(!XQueryPointer(d,root,&r,&child,&x,&y,&tmpx,&tmpy,&mask)) break;
        if(dirty&&!cursor(d)) break;
        double t=now();
        if(t-beat>400){
            if(!XGetSelectionOwner(d,cm)) break;
            if(hidden && write(1,".\n",2)!=2) break;
            beat=t;
        }
        Point p={x,y,t};
        int moved=x!=track[0].x||y!=track[0].y;
        // Repeated polls between two touchpad reports are not new samples.
        int settle=moving&&!moved&&t-last>=fmax(ms,11);
        if(!dirty&&!moved&&!settle) continue;
        int reset=first||dirty||settle;
        // Discard pointer warps, including edge wraps and game recentering.
        for(int j=0;j<HIST-1&&!reset;j++){
            if(fabs(x-track[j].x)>PAD||fabs(y-track[j].y)>PAD) reset=1;
            if(track[j].t<t-ms) break;
        }
        if(!reset&&!moving){
            // After idling, the first displacement belongs to one report.
            for(int j=0;j<HIST;j++) track[j].t=t-7.0;
        }
        if(reset){ for(int j=0;j<HIST;j++) track[j]=p; }
        else { memmove(track+1,track,(HIST-1)*sizeof p); track[0]=p; }
        if(moved) last=t;
        moving=moved&&!reset;
        {
            Rect box=expose(ms);
            XMoveWindow(d,win,x-hx-PAD,y-hy-PAD);
            if(first) XMapRaised(d,win);
            XPutImage(d,win,gc,im,box.x,box.y,box.x,box.y,box.w,box.h);
            if(first){
                XSync(d,False);
                XFixesHideCursor(d,root); hidden=1;
                XSync(d,False);
                if(write(1,".\n",2)!=2) break;
            }
            XFlush(d); dirty=first=0;
        }

    }
    if(hidden) XFixesShowCursor(d,root);
    XDestroyWindow(d,win);
    XSync(d,False); XCloseDisplay(d);
    return stop?0:3;
}
