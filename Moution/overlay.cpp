#include "effect.hpp"
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/shape.h>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <poll.h>
#include <sys/prctl.h>
#include <unistd.h>

using namespace trail;
static volatile sig_atomic_t stopping=0;
static void stop(int) { stopping=1; }
static double clockMs() {
    using namespace std::chrono;
    return duration<double,std::milli>(steady_clock::now().time_since_epoch()).count();
}

static int rawMotion(Display* d,Window root) {
    int opcode,event,error,major=2,minor=1;
    if(!XQueryExtension(d,"XInputExtension",&opcode,&event,&error) ||
       XIQueryVersion(d,&major,&minor)!=Success || (major==2 && minor<1)) return false;
    unsigned char bits[XIMaskLen(XI_RawMotion)]={};
    XISetMask(bits,XI_RawMotion);
    XIEventMask mask={XIAllMasterDevices,sizeof bits,bits};
    return XISelectEvents(d,root,&mask,1)==Success ? opcode : 0;
}

static Window overlay(Display* d,Window root,XVisualInfo& visual) {
    XSetWindowAttributes attr{};
    attr.override_redirect=True;
    attr.colormap=XCreateColormap(d,root,visual.visual,AllocNone);
    Window win=XCreateWindow(d,root,0,0,side,side,0,32,InputOutput,visual.visual,
        CWOverrideRedirect|CWBackPixel|CWBorderPixel|CWColormap,&attr);
    XStoreName(d,win,"MouseTrail overlay");
    XserverRegion empty=XFixesCreateRegion(d,nullptr,0);
    XFixesSetWindowShapeRegion(d,win,ShapeInput,0,0,empty);
    XFixesDestroyRegion(d,empty);
    Atom type=XInternAtom(d,"_NET_WM_WINDOW_TYPE",False);
    Atom kind=XInternAtom(d,"_NET_WM_WINDOW_TYPE_DND",False);
    XChangeProperty(d,win,type,XA_ATOM,32,PropModeReplace,(unsigned char*)&kind,1);
    unsigned long shadow=0;
    XChangeProperty(d,win,XInternAtom(d,"_COMPTON_SHADOW",False),XA_CARDINAL,32,
                    PropModeReplace,(unsigned char*)&shadow,1);
    return win;
}

struct Settings {
    int tail=44, tween=130;
    std::string input;
    bool receive() {
        char buffer[128];
        ssize_t n=read(STDIN_FILENO,buffer,sizeof buffer);
        if(n<=0) return false;
        input.append(buffer,n);
        size_t end;
        while((end=input.find('\n'))!=std::string::npos) {
            int a,b;
            if(std::sscanf(input.substr(0,end).c_str(),"%d %d",&a,&b)==2) {
                tail=std::clamp(a,0,160);
                tween=std::clamp(b,0,300);
            }
            input.erase(0,end+1);
        }
        return input.size()<128;
    }
};

int main(int argc,char** argv) {
    bool probe=argc==2 && !std::strcmp(argv[1],"--probe");
    if(!probe && (argc!=2 || std::strcmp(argv[1],"--managed"))) return 1;
    std::signal(SIGINT,stop); std::signal(SIGTERM,stop); std::signal(SIGHUP,stop);
    if(!probe && (prctl(PR_SET_PDEATHSIG,SIGTERM) || getppid()==1)) return 1;
    Display* d=XOpenDisplay(nullptr);
    if(!d) return 2;
    int screen=DefaultScreen(d),ev,err,major=5,minor=0;
    Window root=RootWindow(d,screen);
    XVisualInfo vi{};
    char name[64];
    std::snprintf(name,sizeof name,"_NET_WM_CM_S%d",screen);
    Atom cm=XInternAtom(d,name,False);
    if(!XGetSelectionOwner(d,cm) || !XMatchVisualInfo(d,screen,32,TrueColor,&vi) ||
       !XFixesQueryExtension(d,&ev,&err) || !XFixesQueryVersion(d,&major,&minor) ||
       major<4 || !XShapeQueryExtension(d,&err,&minor)) return 2;
    if(probe) {
        auto c=XFixesGetCursorImage(d);
        if(!c) return 2;
        auto s=Shape::read(c->pixels,c->width,c->height,c->xhot,c->yhot,c->name);
        std::printf("X11 compositing OK, cursor %s %ux%u hotspot %u,%u styled=%d\n",
                    s.name.c_str(),c->width,c->height,c->xhot,c->yhot,s.styled);
        XFree(c);
        XCloseDisplay(d);
        return 0;
    }

    Renderer renderer;
    Window win=overlay(d,root,vi);
    GC gc=XCreateGC(d,win,0,nullptr);
    XImage* im=XCreateImage(d,vi.visual,32,ZPixmap,0,(char*)renderer.pixels.data(),side,side,32,0);
    if(!im || im->bytes_per_line!=4*side || im->bits_per_pixel!=32) return 2;
    XFixesSelectCursorInput(d,root,XFixesDisplayCursorNotifyMask);
    int xi=rawMotion(d,root);
    pollfd fds[]={{ConnectionNumber(d),POLLIN,0},{STDIN_FILENO,POLLIN,0}};
    Settings settings;
    History history;
    Transition animation;
    bool dirty=true, hidden=false, running=false, redraw=false, supported=false;
    double lastFrame=0, beat=0;
    int lastX=-1,lastY=-1;
    auto restore=[&] {
        if(!hidden) return;
        XFixesShowCursor(d,root);
        XUnmapWindow(d,win);
        XFlush(d);
        hidden=false;
    };
    while(!stopping) {
        double now=clockMs();
        int wait=xi ? 35 : 4;
        if(running || redraw)
            wait=std::min(wait,std::max(0,int(std::ceil(lastFrame+(redraw?3:8)-now))));
        if(dirty || XPending(d)) wait=0;
        int ready=poll(fds,2,wait);
        if(ready<0) continue;
        if(fds[1].revents) {
            if(!settings.receive()) break;
            redraw=supported;
        }
        Time first=0,last=0;
        int reports=0;
        while(XPending(d)) {
            XEvent e;
            XNextEvent(d,&e);
            if(e.type==ev+XFixesCursorNotify) dirty=true;
            if(e.type==GenericEvent && XGetEventData(d,&e.xcookie)) {
                if(e.xcookie.extension==xi && e.xcookie.evtype==XI_RawMotion) {
                    last=static_cast<XIRawEvent*>(e.xcookie.data)->time;
                    if(reports++==0) first=last;
                }
                XFreeEventData(d,&e.xcookie);
            }
        }
        if(stopping) break;
        // Recover intermediate desktop positions if more than one report
        // arrived during a frame. A final pointer query alone loses corners.
        if(supported && reports>1 && settings.tail && XDisplayMotionBufferSize(d)) {
            int count=0;
            auto path=XGetMotionEvents(d,root,first,last,&count);
            if(path) {
                double end=clockMs();
                for(int i=0;i<count;++i) {
                    auto age=uint32_t(last-path[i].time);
                    if(age<=160) history.push({float(path[i].x),float(path[i].y)},end-age);
                }
                XFree(path);
                redraw|=count>0;
            }
        }
        // Always place the hotspot at the current accelerated position.
        Window r,child;
        int x,y,wx,wy;
        unsigned mask;
        if(!XQueryPointer(d,root,&r,&child,&x,&y,&wx,&wy,&mask)) break;
        now=clockMs();
        if(dirty) {
            XFixesCursorImage* c=XFixesGetCursorImage(d);
            if(!c) break;
            Shape next=Shape::read(c->pixels,c->width,c->height,c->xhot,c->yhot,c->name);
            XFree(c);
            supported=next.styled;
            animation.set(std::move(next),now,settings.tween);
            if(!supported) {
                // Leave hidden, oversized and custom cursors to the application.
                restore();
                history.clear();
                running=redraw=false;
            }
        }
        if(now-beat>=400) {
            if(!XGetSelectionOwner(d,cm) || write(STDOUT_FILENO,".\n",2)!=2) break;
            beat=now;
            if(hidden) XRaiseWindow(d,win);
        }
        if(supported) {
            bool moved=x!=lastX || y!=lastY;
            history.push({float(x),float(y)},now);
            redraw |= moved || dirty;
            if((redraw || running) && (dirty || now-lastFrame >= (redraw?2.5:7.5))) {
                const Shape& head=animation.at(now);
                Bounds box=renderer.draw(head,history.path(now,settings.tail));
                XMoveWindow(d,win,x-origin,y-origin);
                if(!hidden) XMapRaised(d,win);
                XPutImage(d,win,gc,im,box.x0,box.y0,box.x0,box.y0,box.width(),box.height());
                if(!hidden) {
                    XSync(d,False);
                    XFixesHideCursor(d,root);
                    hidden=true;
                } else if(dirty) XRaiseWindow(d,win);
                XFlush(d);
                lastFrame=now;
                running=history.active(now,settings.tail) || animation.active(now);
                redraw=false;
            }
        }
        lastX=x; lastY=y;
        dirty=false;
    }
    restore();
    im->data=nullptr;
    XDestroyImage(im);
    XFreeGC(d,gc);
    XDestroyWindow(d,win);
    XCloseDisplay(d);
    return stopping?0:3;
}
