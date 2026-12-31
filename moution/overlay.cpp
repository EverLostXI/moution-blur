#include "page_motion.hpp"
#include "overview_eye.hpp"
#include <gio/gio.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/shape.h>
#include <X11/extensions/sync.h>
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

// Cinnamon owns the well-known bus name. No separate timer drives the
// transition; even a stationary, half-open overview keeps its exact pose.
class OverviewLink {
    GDBusConnection* bus=nullptr;
    guint subscription=0;
    double last=0,clickedMs=0,closeUntil=0;
    float value=0,closeState=0;
    int closeClick=0;
public:
    OverviewLink() {
        bus=g_bus_get_sync(G_BUS_TYPE_SESSION,nullptr,nullptr);
        if(!bus) return;
        subscription=g_dbus_connection_signal_subscribe(bus,"org.Cinnamon",
            "io.github.EverLostXI.Moution",nullptr,"/org/Cinnamon",
            nullptr,G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection*,const gchar*,const gchar*,const gchar*,const gchar* signal,
               GVariant* params,gpointer data) {
                if(!g_variant_is_of_type(params,G_VARIANT_TYPE("(d)"))) return;
                auto& link=*static_cast<OverviewLink*>(data);
                double p;
                g_variant_get(params,"(d)",&p);
                if(!std::isfinite(p)) return;
                if(!std::strcmp(signal,"OverviewWindowClicked")) {
                    if(p>0 && p<=1000) link.clickedMs=p;
                } else if(!std::strcmp(signal,"OverviewCloseClicked")) {
                    if(p==1 || p==2) link.closeClick=int(p);
                } else if(!std::strcmp(signal,"OverviewCloseHover")) {
                    link.closeState=unit(p);
                    link.closeUntil=clockMs()+1200;
                } else if(!std::strcmp(signal,"OverviewProgress")) {
                    link.value=unit(p);
                    if(link.value<1) link.closeUntil=0;
                    link.last=clockMs();
                }
            },this,nullptr);
    }
    ~OverviewLink() {
        if(bus) {
            g_dbus_connection_signal_unsubscribe(bus,subscription);
            g_object_unref(bus);
        }
    }
    double takeClick() { return std::exchange(clickedMs,0.); }
    int takeCloseClick() { return std::exchange(closeClick,0); }
    float closeHover(double now) const { return now<closeUntil ? closeState : 0; }
    float pollProgress() {
        if(!bus) return 0;
        while(g_main_context_iteration(nullptr,false)) {}
        return clockMs()-last<1600 ? value : 0;
    }
};

// The X server's aggregate idle timer covers keyboard and touch input
// without selecting key events or inspecting what the user typed.
class OverviewIdle {
    XSyncCounter counter=None;
    double last=0,nextCheck=0;
    bool sleeping=false;
public:
    explicit OverviewIdle(Display* d) {
        int major,minor,n=0;
        if(!XSyncInitialize(d,&major,&minor)) return;
        auto list=XSyncListSystemCounters(d,&n);
        if(!list) return;
        for(int i=0;i<n;++i)
            if(!std::strcmp(list[i].name,"IDLETIME")) counter=list[i].counter;
        XSyncFreeSystemCounterList(list);
    }
    bool available() const { return counter!=None; }
    bool inactive(Display* d,double now,bool input) {
        if(input) {
            last=now;
            sleeping=false;
        }
        if(now-last<OverviewEye::idleMs || now<nextCheck) return sleeping;
        // No extra round trips until the local inactivity threshold.
        XSyncValue idle;
        if(available() && XSyncQueryCounter(d,counter,&idle) &&
           !XSyncValueHigh32(idle) && XSyncValueLow32(idle)<OverviewEye::idleMs) {
            last=now-XSyncValueLow32(idle);
            sleeping=false;
        } else sleeping=true;
        nextCheck=now+16;
        return sleeping;
    }
};

static int rawMotion(Display* d,Window root) {
    int opcode,event,error,major=2,minor=1;
    if(!XQueryExtension(d,"XInputExtension",&opcode,&event,&error) ||
       XIQueryVersion(d,&major,&minor)!=Success || (major==2 && minor<1)) return false;
    unsigned char bits[XIMaskLen(XI_RawMotion)]={};
    XISetMask(bits,XI_RawMotion);
    XISetMask(bits,XI_RawButtonPress);
    XISetMask(bits,XI_RawButtonRelease);
    XIEventMask mask={XIAllMasterDevices,sizeof bits,bits};
    if(XISelectEvents(d,root,&mask,1)!=Success) return 0;
    std::memset(bits,0,sizeof bits);
    XISetMask(bits,XI_HierarchyChanged);
    mask.deviceid=XIAllDevices;
    XISelectEvents(d,root,&mask,1);
    return opcode;
}

struct ScrollAxis {
    int device,number;
    bool horizontal;
    double increment;
};

static std::vector<ScrollAxis> scrollAxes(Display* d) {
    std::vector<ScrollAxis> axes;
    int count=0;
    auto devices=XIQueryDevice(d,XIAllDevices,&count);
    if(!devices) return axes;
    for(int i=0;i<count;++i) {
        auto& dev=devices[i];
        if(dev.use!=XISlavePointer) continue;
        for(int j=0;j<dev.num_classes;++j) {
            if(dev.classes[j]->type!=XIScrollClass) continue;
            auto a=reinterpret_cast<XIScrollClassInfo*>(dev.classes[j]);
            if(a->increment) axes.push_back({dev.deviceid,a->number,
                a->scroll_type==XIScrollTypeHorizontal,a->increment});
        }
    }
    XIFreeDeviceInfo(devices);
    return axes;
}

static Point scrollDelta(const XIRawEvent& raw,const std::vector<ScrollAxis>& axes) {
    Point delta;
    auto& v=raw.valuators;
    int index=0;
    for(int n=0;n<v.mask_len*8;++n) {
        if(!XIMaskIsSet(v.mask,n)) continue;
        for(auto a:axes) if(a.device==raw.sourceid && a.number==n) {
            // Page contents move opposite the viewport.
            (a.horizontal ? delta.x : delta.y)-=raw.raw_values[index]/a.increment;
        }
        ++index;
    }
    return delta;
}

// Input only opens a short observation window. Verified movement renews
// it during kinetic scrolling. Keep the crop fixed until the pointer leaves.
class PageObserver {
    PagePatch before,after;
    int left=0,top=0,width,height;
    Point direction;
    double until=0,next=0;
    bool ready=false;
public:
    PageObserver(int w,int h):width(w),height(h) {}
    void clear() {
        if(!until) return;
        until=0;
        ready=false;
        std::fill(before.gray.begin(),before.gray.end(),0);
        std::fill(after.gray.begin(),after.gray.end(),0);
    }
    void arm(Point delta,double now) {
        if(now>=until) ready=false;
        direction=delta;
        until=now+240;
    }
    Point observe(Display* d,Window root,int x,int y,double now,Point blur={}) {
        if(now>=until) { clear(); return {}; }
        if(now<next) return {};
        next=now+15;
        constexpr int size=PagePatch::side;
        if(width<size || height<size) return {};
        if(!ready || std::abs(x-left-size/2)>120 || std::abs(y-top-size/2)>120) {
            int l=std::clamp(x-size/2,0,width-size),t=std::clamp(y-size/2,0,height-size);
            if(l!=left || t!=top) ready=false;
            left=l; top=t;
        }
        XImage* im=XGetImage(d,root,left,top,size,size,AllPlanes,ZPixmap);
        if(!im) { ready=false; return {}; }
        after.cursorX=x-left; after.cursorY=y-top; after.blur=blur;
        if(im->bits_per_pixel==32 && im->byte_order==LSBFirst && im->depth>=24 && !im->xoffset) {
            after.readBGRX(reinterpret_cast<const unsigned char*>(im->data),im->bytes_per_line);
        } else for(int j=0;j<size;++j) for(int i=0;i<size;++i) {
            Pixel p=XGetPixel(im,i,j);
            after.gray[j*size+i]=((p&255)+2*((p>>8)&255)+((p>>16)&255))/4;
        }
        XDestroyImage(im);
        Point shift=ready ? after.displacement(before,direction) : Point{};
        std::swap(before,after);
        ready=true;
        if(shift.x || shift.y) until=std::max(until,now+140);
        return shift;
    }
};

static Window overlay(Display* d,Window root,XVisualInfo& visual) {
    XSetWindowAttributes attr{};
    attr.override_redirect=True;
    attr.colormap=XCreateColormap(d,root,visual.visual,AllocNone);
    Window win=XCreateWindow(d,root,0,0,DisplayWidth(d,visual.screen),DisplayHeight(d,visual.screen),
        0,32,InputOutput,visual.visual,
        CWOverrideRedirect|CWBackPixel|CWBorderPixel|CWColormap,&attr);
    XStoreName(d,win,"moution overlay");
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

    template<class Update>
    bool present(XImage* im,Renderer& renderer,const Shape& head,const Trails& trails,
                 int& x,int& y,Update update) {
        clearStage();
        auto upload=[&](Bounds box,int tx,int ty) {
            int dx=x-origin+tx+box.x0,dy=y-origin+ty+box.y0;
            renderer.uploadBands(box,[&](Bounds band) {
                XPutImage(d,back,gc,im,band.x0,band.y0,dx+pad+band.x0-box.x0,
                          dy+pad+band.y0-box.y0,band.width(),band.height());
            });
            staged.include({dx,dy,dx+box.width(),dy+box.height()});
        };
        renderer.renderTrails(head,trails,upload);
        int oldX=x,oldY=y;
        if(!pointerPosition(d,root,x,y)) return false;
        int dx=x-oldX,dy=y-oldY;
        // Padding limits a pixmap copy, not the length of a real stroke.
        // Keep the last live point for the next frame. If the source would
        // leave the pixmap, re-stage once using the updated path instead.
        if(dx || dy) {
            bool restage=std::abs(dx)>pad || std::abs(dy)>pad ||
                         (!trails.active() && std::max(std::abs(dx),std::abs(dy))>24);
            update(x,y,restage);
            if(restage) {
                clearStage();
                renderer.renderTrails(head,trails,upload);
                dx=dy=0;
            }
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
    int tail=44, whiteTail=44, tween=90;
    bool solid=true, clicks=true;
    float solidFrom=1;
    double switched=0,fadeMs=0;
    float solidAmount(double now) const {
        float target=solid ? 1.f : 0.f;
        return fadeMs>0 ? mix(solidFrom,target,ease((now-switched)/fadeMs)) : target;
    }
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
                clicks=click!=0;
                tail=std::clamp(a,0,160);
                tween=std::clamp(b,0,300);
                if(solid!=(fill!=0)) {
                    double now=clockMs();
                    solidFrom=solidAmount(now);
                    switched=now;
                    fadeMs=std::min(90,tween);
                    solid=fill!=0;
                }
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
    OverviewIdle idle(d);
    if(probe) {
        auto c=XFixesGetCursorImage(d);
        if(!c) return 2;
        auto s=Shape::read(c->pixels,c->width,c->height,c->xhot,c->yhot,c->name);
        std::printf("X11 compositing OK, cursor %s %ux%u hotspot %u,%u styled=%d\n",
                    s.name.c_str(),c->width,c->height,c->xhot,c->yhot,s.styled);
        std::printf("Overview idle timer: %s\n",idle.available() ? "XSync IDLETIME" : "pointer only");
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
    std::vector<History::Sample> intermediate;
    Transition animation;
    CursorCache cursors;
    OverviewLink overview;
    OverviewEye eye;
    float progress=0;
    PupilPose previousPupil;
    Shape fallback;
    if(auto image=XcursorLibraryLoadImage("left_ptr",XcursorGetTheme(d),XcursorGetDefaultSize(d))) {
        fallback=Shape::read(image->pixels,image->width,image->height,image->xhot,image->yhot);
        XcursorImageDestroy(image);
    }
    Click click;
    Scroll scroll;
    PageObserver observer(DisplayWidth(d,screen),DisplayHeight(d,screen));
    auto axes=xi ? scrollAxes(d) : std::vector<ScrollAxis>{};
    Shape pressed,rounded,swung,scrolled;
    Point displayedBlur;
    bool dirty=true, hidden=false, running=false, redraw=false, supported=false;
    constexpr double frameMs=4, eyeFrameMs=1000./240;
    double lastFrame=0,nextEyeFrame=0,beat=0;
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
        double wait=xi && !supported && !eye.active() ? 16 : 4;
        if(running || redraw) {
            double deadline=eye.active() ? nextEyeFrame : lastFrame+frameMs;
            wait=std::clamp(deadline-now,0.,eye.active() ? eyeFrameMs : 4.);
        }
        if(dirty || XPending(d)) wait=0;
        timespec timeout{0,long(wait*1e6)};
        int ready=ppoll(fds,2,&timeout,nullptr);
        if(ready<0) continue;
        if(fds[1].revents) {
            if(!settings.receive()) break;
            if(!settings.clicks) click.releaseAll(clockMs());
            redraw=supported || eye.active();
        }
        Time first=0,last=0;
        int reports=0;
        bool buttonEvent=false;
        while(XPending(d)) {
            XEvent e;
            XNextEvent(d,&e);
            if(e.type==ConfigureNotify && e.xconfigure.window==root) {
                frames.resize(e.xconfigure.width,e.xconfigure.height);
                observer=PageObserver(e.xconfigure.width,e.xconfigure.height);
                scroll={};
                history.clear();
                redraw=supported || eye.active();
            }
            if(e.type==ev+XFixesCursorNotify) dirty=true;
            if(e.type==GenericEvent && XGetEventData(d,&e.xcookie)) {
                if(e.xcookie.extension==xi && e.xcookie.evtype==XI_RawMotion) {
                    auto raw=static_cast<XIRawEvent*>(e.xcookie.data);
                    Point delta=scrollDelta(*raw,axes);
                    if(supported && !eye.active() && (delta.x || delta.y)) {
                        observer.arm(delta,clockMs());
                        redraw|=supported;
                    }
                    last=raw->time;
                    if(reports++==0) first=last;
                }
                if(e.xcookie.extension==xi && e.xcookie.evtype==XI_HierarchyChanged)
                    axes=scrollAxes(d);
                if(e.xcookie.extension==xi &&
                   (e.xcookie.evtype==XI_RawButtonPress || e.xcookie.evtype==XI_RawButtonRelease)) {
                    buttonEvent=true;
                    auto raw=static_cast<XIRawEvent*>(e.xcookie.data);
                    bool down=e.xcookie.evtype==XI_RawButtonPress;
                    if(down && raw->detail>=4 && raw->detail<=7) {
                        bool horizontal=raw->detail>=6;
                        bool duplicate=(raw->flags & XIPointerEmulated) &&
                            std::any_of(axes.begin(),axes.end(),[&](ScrollAxis a) {
                                return a.device==raw->sourceid && a.horizontal==horizontal;
                            });
                        float sign=raw->detail%2 ? -1.f : 1.f;
                        if(supported && !eye.active() && !duplicate) observer.arm(horizontal ? Point{sign,0} : Point{0,sign},clockMs());
                    } else if(settings.clicks && !eye.active()) click.button(raw->detail,down,clockMs());
                    redraw|=supported;
                }
                XFreeEventData(d,&e.xcookie);
            }
        }
        if(stopping) break;
        // Defer intermediate samples until the live endpoint is known.
        intermediate.clear();
        if(reports>1 && (eye.active() || (supported && (settings.tail || settings.whiteTail))) && XDisplayMotionBufferSize(d)) {
            int count=0;
            auto path=XGetMotionEvents(d,root,first,last,&count);
            if(path) {
                double end=clockMs();
                for(int i=0;i<count;++i) {
                    auto age=uint32_t(last-path[i].time);
                    if(age<=160 && age<=uint32_t(last-first))
                        intermediate.push_back({{float(path[i].x),float(path[i].y)},end-age});
                }
                XFree(path);
                redraw|=count>0;
            }
        }
        if(dirty) {
            XFixesCursorImage* c=XFixesGetCursorImage(d);
            if(!c) break;
            now=clockMs();
            Shape next=cursors.read(c->pixels,c->width,c->height,c->xhot,c->yhot,c->name);
            XFree(c);
            supported=next.styled;
            animation.set(std::move(next),now,settings.tween);
            if(!supported && !eye.active()) {
                // Leave hidden, oversized and custom cursors to the application.
                restore();
                observer.clear();
                scroll={};
                // A transient native cursor must not erase recent motion.
                running=redraw=false;
            }
        }
        // A cursor notification changes the artwork only. Query the same
        // root pointer on every frame, after any cursor image processing.
        int x,y;
        if(!pointerPosition(d,root,x,y)) break;
        now=clockMs();
        if(now-beat>=400) {
            if(!XGetSelectionOwner(d,cm) || write(STDOUT_FILENO,".\n",2)!=2) break;
            beat=now;
            if(hidden) XRaiseWindow(d,win);
        }
        const bool wasEye=eye.active();
        float nativeProgress=overview.pollProgress();
        int closeClick=overview.takeCloseClick();
        double clickedMs=overview.takeClick();
        bool input=reports || buttonEvent || x!=lastX || y!=lastY || closeClick || clickedMs>0;
        bool inactive=idle.inactive(d,now,input || progress<1 || nativeProgress<1);
        redraw |= eye.idle(now,inactive);
        float nextProgress=eye.selectionProgress(nativeProgress,now,clickedMs,closeClick==2);
        redraw |= eye.selecting();
        if(nextProgress!=progress) {
            const Shape& native=supported ? animation.at(now) : fallback;
            if(native.styled || wasEye) {
                eye.set(nextProgress,now,native);
                progress=nextProgress;
                redraw=true;
            }
        }
        redraw |= eye.closeHover(overview.closeHover(now),now,closeClick!=0);
        if(wasEye!=eye.active()) {
            nextEyeFrame=now;
            click.releaseAll(now);
            observer.clear();
            displayedBlur={};
            if(!eye.active()) {
                if(supported) animation.resumeFrom(eye.draw(now),now,settings.tween);
                else {
                    restore();
                    running=redraw=false;
                }
            }
        }
        Point current={float(x),float(y)};
        history.pushFrame(current,now,intermediate);
        if(supported || eye.active()) {
            redraw |= eye.pose(now).changed(previousPupil);
            Point shift=eye.active() ? Point{} : observer.observe(d,root,x,y,now,displayedBlur);
            if(shift.x || shift.y) {
                scroll.push(shift*(1.f/Scroll::pixelsPerUnit),now);
                redraw=true;
            }
            bool moved=x!=lastX || y!=lastY;
            if(animation.active(now)) {
                if((current-Point{float(lastX),float(lastY)}).length()>512) animation.finish();
                else if(history.fast(now)) animation.hurry(now);
            }
            redraw |= moved || dirty;
            bool due=eye.active() ? now>=nextEyeFrame : dirty || now-lastFrame>=frameMs;
            if((redraw || running) && due) {
                bool pulling=eye.active() && eye.move(history,now);
                previousPupil=eye.pose(now);
                const Shape& base=eye.active() ? eye.draw(now) : animation.at(now);
                float desktop=eye.desktopWeight();
                ClickPose pose=click.at(now);
                pose.press*=desktop;
                pose.light*=desktop;
                if(pose.visible()) pressed=pressedShape(base,pose);
                const Shape& glyph=pose.visible() ? pressed : base;
                Point motion=scroll.at(now)*desktop;
                displayedBlur=scroll.blurOffset(now)*desktop;
                bool deform=motion.length()>.001f || displayedBlur.length()>=.05f;
                float fill=settings.solidAmount(now);
                auto sampleTrails=[&](double time) {
                    if(!glyph.eyeTrail)
                        return Trails::desktop(glyph,history,time,fill,settings.tail,settings.whiteTail);
                    Trails t;
                    t.whiteMix=1;
                    t.white=eye.trail(history,time,mix(float(settings.whiteTail),float(settings.tail),fill));
                    return t;
                };
                Trails trails=sampleTrails(now);
                // Both trail layers and the scroll exposures share one silhouette.
                if(trails.roundness>0) rounded=roundedHead(glyph,trails);
                const Shape& moving=trails.roundness>0 ? rounded : glyph;
                float swing=click.swing(now)*desktop;
                if(swing) swung=swungShape(moving,swing);
                const Shape& posed=swing ? swung : moving;
                if(deform) scrolled=scrollFrame(posed,motion,scroll,now,desktop);
                const Shape& head=deform ? scrolled : posed;
                auto update=[&](int px,int py,bool restage) {
                    double time=clockMs();
                    history.push({float(px),float(py)},time);
                    if(restage) trails=sampleTrails(time);
                };
                if(!hidden) XMapRaised(d,win);
                int shownX=x,shownY=y;
                if(!frames.present(im,renderer,head,trails,shownX,shownY,update)) break;
                if(!hidden) {
                    XFixesHideCursor(d,root);
                    hidden=true;
                } else if(dirty) XRaiseWindow(d,win);
                XFlush(d);
                // A late wake-up must not shift every subsequent eye frame.
                // After an idle gap start a fresh schedule, without catching up.
                if(eye.active()) {
                    if(now-nextEyeFrame>=eyeFrameMs) nextEyeFrame=now;
                    nextEyeFrame+=eyeFrameMs;
                }
                lastFrame=now;
                running=animation.active(now) || click.active(now) || scroll.active() || pulling || trails.active();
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
