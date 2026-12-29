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
    XISetMask(bits,XI_RawButtonPress);
    XISetMask(bits,XI_RawButtonRelease);
    XIEventMask mask={XIAllMasterDevices,sizeof bits,bits};
    return XISelectEvents(d,root,&mask,1)==Success ? opcode : 0;
}

static Window overlay(Display* d,Window root,XVisualInfo& visual) {
    XSetWindowAttributes attr{};
    attr.override_redirect=True;
    attr.colormap=XCreateColormap(d,root,visual.visual,AllocNone);
    Window win=XCreateWindow(d,root,0,0,DisplayWidth(d,visual.screen),DisplayHeight(d,visual.screen),
        0,32,InputOutput,visual.visual,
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

static bool pointerPosition(Display* d,Window root,int& x,int& y) {
    Window r,child;
    int wx,wy;
    unsigned mask;
    return XQueryPointer(d,root,&r,&child,&x,&y,&wx,&wy,&mask);
}

// Keep the window stationary. Stage all tiles before sampling the hotspot
// again, so expensive strokes cannot pin the head to a stale mouse report.
struct FrameBuffer {
    Display* d;
    Window root,win;
    GC gc;
    Pixmap back=None;
    static constexpr int pad=128;
    struct Rect {
        int l=0,t=0,r=0,b=0;
        void include(Rect other) {
            if(other.r<=other.l) return;
            if(r<=l) { *this=other; return; }
            l=std::min(l,other.l); t=std::min(t,other.t);
            r=std::max(r,other.r); b=std::max(b,other.b);
        }
    };
    Rect staged{},displayed{};

    void resize(int width,int height) {
        if(back) XFreePixmap(d,back);
        back=XCreatePixmap(d,win,width+2*pad,height+2*pad,32);
        XFillRectangle(d,back,gc,0,0,width+2*pad,height+2*pad);
        XResizeWindow(d,win,width,height);
        staged=displayed={};
    }

    void clearStage() {
        if(staged.r>staged.l)
            XFillRectangle(d,back,gc,staged.l+pad,staged.t+pad,
                           staged.r-staged.l,staged.b-staged.t);
        staged={};
    }

    bool present(XImage* im,Renderer& renderer,const Shape& head,const std::vector<Point>& path,
                 bool solid,int& x,int& y) {
        clearStage();
        auto upload=[&](Bounds box,int tx,int ty) {
            int dx=x-origin+tx+box.x0,dy=y-origin+ty+box.y0;
            XPutImage(d,back,gc,im,box.x0,box.y0,dx+pad,dy+pad,box.width(),box.height());
            staged.include({dx,dy,dx+box.width(),dy+box.height()});
        };
        renderer.render(head,path,solid,upload);
        int oldX=x,oldY=y;
        if(!pointerPosition(d,root,x,y)) return false;
        int dx=x-oldX,dy=y-oldY;
        // Padding leaves transparent pixels around the screen even when the
        // source rectangle shifts. For a larger jump, discard the stale path
        // and show the complete glyph immediately, without moving the pointer.
        if(std::abs(dx)>pad || std::abs(dy)>pad) {
            clearStage();
            upload(renderer.draw(head,{}),0,0);
            dx=dy=0;
        }
        Rect dirty=displayed;
        displayed={staged.l+dx,staged.t+dy,staged.r+dx,staged.b+dy};
        dirty.include(displayed);
        XCopyArea(d,back,win,gc,dirty.l+pad-dx,dirty.t+pad-dy,
                  dirty.r-dirty.l,dirty.b-dirty.t,dirty.l,dirty.t);
        return true;
    }
};

struct Settings {
    int tail=44, whiteTail=44, tween=130;
    bool solid=true, clicks=true;
    std::string input;
    bool receive() {
        char buffer[128];
        ssize_t n=read(STDIN_FILENO,buffer,sizeof buffer);
        if(n<=0) return false;
        input.append(buffer,n);
        size_t end;
        while((end=input.find('\n'))!=std::string::npos) {
            int a,b,fill=1,white=0,click=1;
            int fields=std::sscanf(input.substr(0,end).c_str(),"%d %d %d %d %d",&a,&b,&fill,&white,&click);
            if(fields>=2) {
                whiteTail=std::clamp(fields>=4 ? white : a,0,160);
                solid=fill!=0;
                clicks=click!=0;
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
    XSetGraphicsExposures(d,gc,False);
    XSetForeground(d,gc,0);
    XSelectInput(d,root,StructureNotifyMask);
    FrameBuffer frames{d,root,win,gc};
    frames.resize(DisplayWidth(d,screen),DisplayHeight(d,screen));
    XImage* im=XCreateImage(d,vi.visual,32,ZPixmap,0,(char*)renderer.pixels.data(),side,side,32,0);
    if(!im || im->bytes_per_line!=4*side || im->bits_per_pixel!=32) return 2;
    XFixesSelectCursorInput(d,root,XFixesDisplayCursorNotifyMask);
    int xi=rawMotion(d,root);
    pollfd fds[]={{ConnectionNumber(d),POLLIN,0},{STDIN_FILENO,POLLIN,0}};
    Settings settings;
    History history;
    Transition animation;
    Click click;
    Shape pressed;
    bool dirty=true, hidden=false, running=false, redraw=false, supported=false;
    constexpr double frameMs=4;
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
        // Some accelerated/warped positions arrive without XI_RawMotion.
        // Bound the fallback delay even if the previous trail has ended.
        int wait=xi && !supported ? 35 : 4;
        if(running || redraw)
            wait=std::min(wait,std::max(0,int(std::ceil(lastFrame+frameMs-now))));
        if(dirty || XPending(d)) wait=0;
        int ready=poll(fds,2,wait);
        if(ready<0) continue;
        if(fds[1].revents) {
            if(!settings.receive()) break;
            if(!settings.clicks) click={};
            redraw=supported;
        }
        Time first=0,last=0;
        int reports=0;
        while(XPending(d)) {
            XEvent e;
            XNextEvent(d,&e);
            if(e.type==ConfigureNotify && e.xconfigure.window==root) {
                frames.resize(e.xconfigure.width,e.xconfigure.height);
                history.clear();
                redraw=supported;
            }
            if(e.type==ev+XFixesCursorNotify) dirty=true;
            if(e.type==GenericEvent && XGetEventData(d,&e.xcookie)) {
                if(e.xcookie.extension==xi && e.xcookie.evtype==XI_RawMotion) {
                    last=static_cast<XIRawEvent*>(e.xcookie.data)->time;
                    if(reports++==0) first=last;
                }
                if(settings.clicks && e.xcookie.extension==xi &&
                   (e.xcookie.evtype==XI_RawButtonPress || e.xcookie.evtype==XI_RawButtonRelease)) {
                    auto raw=static_cast<XIRawEvent*>(e.xcookie.data);
                    click.button(raw->detail,e.xcookie.evtype==XI_RawButtonPress,clockMs());
                    redraw|=supported;
                }
                XFreeEventData(d,&e.xcookie);
            }
        }
        if(stopping) break;
        // Recover intermediate desktop positions if more than one report
        // arrived during a frame. A final pointer query alone loses corners.
        if(supported && reports>1 && (settings.tail || settings.whiteTail) && XDisplayMotionBufferSize(d)) {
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
        int x,y;
        if(dirty) {
            XFixesCursorImage* c=XFixesGetCursorImage(d);
            if(!c) break;
            // Read the glyph and its hotspot position in the same X reply.
            x=c->x;
            y=c->y;
            now=clockMs();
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
        } else {
            if(!pointerPosition(d,root,x,y)) break;
            now=clockMs();
        }
        if(now-beat>=400) {
            if(!XGetSelectionOwner(d,cm) || write(STDOUT_FILENO,".\n",2)!=2) break;
            beat=now;
            if(hidden) XRaiseWindow(d,win);
        }
        if(supported) {
            bool moved=x!=lastX || y!=lastY;
            Point current={float(x),float(y)};
            history.push(current,now);
            // A mid-morph cursor can have a different visible tip location.
            // Keep the target glyph registered to the hotspot during a flick.
            if(animation.active(now) &&
               (history.fast(now) || (current-Point{float(lastX),float(lastY)}).length()>512))
                animation.finish();
            redraw |= moved || dirty;
            if((redraw || running) && (dirty || now-lastFrame >= frameMs)) {
                const Shape& base=animation.at(now);
                ClickPose pose=click.at(now);
                if(pose.visible()) pressed=pressedShape(base,pose);
                const Shape& head=pose.visible() ? pressed : base;
                bool solid=settings.solid && !animation.whiteOnly(now);
                int duration=solid ? settings.tail : settings.whiteTail;
                auto path=history.trailPath(now,duration,head.scale,solid);
                if(!hidden) XMapRaised(d,win);
                int shownX=x,shownY=y;
                if(!frames.present(im,renderer,head,path,solid,shownX,shownY)) break;
                if(!hidden) {
                    XFixesHideCursor(d,root);
                    hidden=true;
                } else if(dirty) XRaiseWindow(d,win);
                XFlush(d);
                lastFrame=now;
                running=animation.active(now) || click.active(now) || !path.empty();
                // Keep the original sample in history order. A newer position
                // seen at presentation must also get its own path update.
                redraw=shownX!=x || shownY!=y;
            }
        }
        lastX=x; lastY=y;
        dirty=false;
    }
    restore();
    im->data=nullptr;
    XDestroyImage(im);
    XFreePixmap(d,frames.back);
    XFreeGC(d,gc);
    XDestroyWindow(d,win);
    XCloseDisplay(d);
    return stopping?0:3;
}
