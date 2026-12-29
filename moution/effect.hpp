#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace trail {
using Pixel = uint32_t; // XFixes and the ARGB visual both use premultiplied ARGB.
constexpr int maxSprite = 96, origin = 384, side = 2 * origin;
inline float unit(float x) { return std::clamp(x, 0.f, 1.f); }
inline float ease(float x) { x = unit(x); return x*x*(3-2*x); }
template<class T> T mix(T a, T b, float t) { return a + (b-a)*t; }

struct Point {
    float x=0, y=0;
    Point operator+(Point b) const { return {x+b.x, y+b.y}; }
    Point operator-(Point b) const { return {x-b.x, y-b.y}; }
    Point operator*(float f) const { return {x*f, y*f}; }
    float dot(Point b) const { return x*b.x + y*b.y; }
    float length() const { return std::sqrt(dot(*this)); }
};

struct Color { float r=0, g=0, b=0; };
inline Pixel paint(Color color, float ink, float outer, float accent=0) {
    float alpha = unit(outer + .5f);
    float fill = std::min(alpha, unit(ink + .5f));
    auto channel = [&](float c) { return Pixel(255*alpha - (255-c*(1-accent))*fill + .5f); };
    return (Pixel(255*alpha+.5f)<<24) | (channel(color.r)<<16) |
           (channel(color.g)<<8) | channel(color.b);
}

// Positive inside. Keep antialiased boundary samples at their original
// subpixel offsets and extend them into the two regions with a chamfer sweep.
struct Cell {
    Pixel pixel=0;
    float ink=-8, outer=-8;
    float accent=0; // Black alignment marks on coloured corner cursors.
};
struct Shape {
    int x=0, y=0, w=0, h=0;
    std::vector<Cell> grid;
    Point center, extent;
    Color color;
    float scale=1;
    bool visible=false, styled=false, textCursor=false;
    std::string name;
    const Cell& at(int px, int py) const {
        static const Cell outside;
        int i=px-x, j=py-y;
        return i<0 || i>=w || j<0 || j>=h ? outside : grid[j*w+i];
    }
    bool isTextCursor() const {
        if(name=="xterm" || name=="text" || name=="ibeam" || name=="IBeam" ||
           name=="i-beam" || name=="text-cursor") return true;
        // XFixes often returns an unnamed image. Look for a centered stem
        // with flat end bars. Resize arrows widen further in from the ends.
        if(extent.x>.65f*extent.y || std::abs(center.x)>2*scale ||
           std::abs(center.y)>2*scale) return false;
        int first=h,last=-1,widest=0;
        std::vector<int> widths(h);
        for(int j=0;j<h;++j) {
            for(int i=0;i<w;++i) widths[j]+=grid[j*w+i].ink>0;
            if(!widths[j]) continue;
            first=std::min(first,j);
            last=j;
            widest=std::max(widest,widths[j]);
        }
        if(last-first<6) return false;
        int middle=(first+last)/2;
        if(extent.x<.28f*extent.y) return widths[middle]>0;
        int endRows=std::max(1,int((last-first+1)*.12f));
        auto wide=[&](int j) { return widths[j]>=.85f*widest; };
        for(int j=first+2*endRows;j<=last-2*endRows;++j)
            if(!widths[j] || widths[j]>.55f*widest) return false;
        bool top=false,bottom=false;
        for(int i=0;i<endRows;++i) {
            top|=wide(first+i);
            bottom|=wide(last-i);
        }
        return top && bottom;
    }
    void distance(float Cell::*field) {
        std::vector<float> dist(w*h, 1000.f);
        for(int i=0; i<w*h; ++i) {
            float a=std::abs(grid[i].*field);
            if(a < .48f) dist[i]=a;
        }
        auto relax=[&](int i, int j, float step) {
            float a=grid[i].*field, b=grid[j].*field;
            float d=(a<0)!=(b<0) ? step*std::abs(a/(a-b)) : dist[j]+step;
            dist[i]=std::min(dist[i],d);
        };
        for(int sign : {1,-1}) {
            for(int k=0; k<w*h; ++k) {
                int i=sign>0 ? k : w*h-1-k;
                bool left=sign>0 ? i%w>0 : i%w<w-1;
                bool right=sign>0 ? i%w<w-1 : i%w>0;
                if(left) relax(i,i-sign,1);
                int j=i-sign*w;
                if(j<0 || j>=w*h) continue;
                relax(i,j,1);
                if(left) relax(i,j-sign,1.414214f);
                if(right) relax(i,j+sign,1.414214f);
            }
        }
        for(int i=0; i<w*h; ++i) {
            float& a=grid[i].*field;
            a=std::copysign(dist[i],a);
        }
    }

    // Coordinates are relative to the actual click hotspot, not the image
    // centre. This also keeps off-centre window resize cursors registered.
    template<class T>
    static Shape read(const T* pixels, int width, int height, int hx, int hy,
                      const char* label="") {
        Shape s;
        if(width<1 || height<1 || width>maxSprite || height>maxSprite ||
           hx<0 || hy<0 || hx>=width || hy>=height) return s;
        s.name=label ? label : "";
        constexpr int pad=5;
        s.x=-hx-pad; s.y=-hy-pad;
        s.w=width+2*pad; s.h=height+2*pad;
        s.grid.resize(s.w*s.h, {0,-.5f,-.5f});
        int left=width, right=-1, top=height, bottom=-1;
        int mode=0, count=0, whites=0;
        unsigned hues=0;
        std::array<int,4096> bins{};
        for(int i=0; i<width*height; ++i) {
            Pixel v=pixels[i];
            int a=v>>24, r=(v>>16)&255, g=(v>>8)&255, b=v&255;
            s.visible |= a>0;
            if(a<128) continue;
            left=std::min(left,i%width); right=std::max(right,i%width);
            top=std::min(top,i/width); bottom=std::max(bottom,i/width);
            int low=std::min({r,g,b});
            if(low>0.85f*a) ++whites;
            if(a<235 || low>185) continue;
            if(std::max({r,g,b})-low>90)
                hues|=1u<<(r>g && r>b ? 0 : g>b ? 1 : 2);
            int bin=((r>>4)<<8)|((g>>4)<<4)|(b>>4);
            if(++bins[bin]>count) { count=bins[bin]; mode=bin; }
        }
        if(right>=left) {
            s.extent={float(right-left+1),float(bottom-top+1)};
            s.center={(left+right)*.5f-hx,(top+bottom)*.5f-hy};
            s.scale=std::clamp(std::max(s.extent.x,s.extent.y)/28.f,.5f,2.5f);
        }
        // Sample the dominant interior colour, including Bibata's coloured
        // corner triangles. Never recolour an arbitrary custom cursor.
        // Multi-colour spinners often arrive without a cursor name. Let X
        // play the original animation instead of morphing its individual frames.
        s.styled=whites>=5 && count>=5 && (hues & (hues-1))==0;
        std::array<int,3> sum{};
        int n=0;
        for(int i=0; i<width*height; ++i) {
            Pixel v=pixels[i];
            int r=(v>>16)&255,g=(v>>8)&255,b=v&255;
            if((v>>24)>=250 && (((r>>4)<<8)|((g>>4)<<4)|(b>>4))==mode) {
                sum[0]+=r; sum[1]+=g; sum[2]+=b; ++n;
            }
        }
        if(n) s.color={float(sum[0]/n),float(sum[1]/n),float(sum[2]/n)};
        float contrast=255-std::min({s.color.r,s.color.g,s.color.b});
        float chroma=std::max({s.color.r,s.color.g,s.color.b})+contrast-255;
        for(int j=0;j<height;++j) for(int i=0;i<width;++i) {
            Pixel v=pixels[j*width+i];
            float a=v>>24, low=std::min({(v>>16)&255,(v>>8)&255,v&255});
            float ink=unit((a-low)/contrast)*ease((a-100)/120);
            float high=std::max({(v>>16)&255,(v>>8)&255,v&255});
            float accent=chroma>90 && ink>.1f ? 1-unit((high-low)/(ink*chroma)) : 0;
            s.grid[(j+pad)*s.w+i+pad]={v,ink-.5f,a/255-.5f,accent};
        }
        if(!s.styled) return s;
        s.textCursor=s.isTextCursor();
        s.distance(&Cell::ink);
        s.distance(&Cell::outer);
        s.styled=std::any_of(s.grid.begin(),s.grid.end(),[](const Cell& c){ return c.ink>0; });
        return s;
    }

    Cell sample(Point p) const {
        int i=std::floor(p.x),j=std::floor(p.y);
        float u=p.x-i,v=p.y-j;
        auto interp=[&](float Cell::*f) {
            return mix(mix(at(i,j).*f,at(i+1,j).*f,u),
                       mix(at(i,j+1).*f,at(i+1,j+1).*f,u),v);
        };
        return {0,interp(&Cell::ink),interp(&Cell::outer),interp(&Cell::accent)};
    }
};

// Register both shapes to a moving bounding box before interpolating their
// signed distances. Interpolating alpha would show two ghost images instead.
inline Shape morph(const Shape& a,const Shape& b,float t) {
    if(t<=0) return a;
    if(t>=1) return b;
    Shape m;
    m.visible=m.styled=true;
    m.extent=mix(a.extent,b.extent,t);
    m.center=mix(a.center,b.center,t);
    m.scale=mix(a.scale,b.scale,t);
    m.color={mix(a.color.r,b.color.r,t),mix(a.color.g,b.color.g,t),mix(a.color.b,b.color.b,t)};
    m.x=std::floor(m.center.x-m.extent.x*.5f)-5;
    m.y=std::floor(m.center.y-m.extent.y*.5f)-5;
    m.w=int(std::ceil(m.extent.x))+12;
    m.h=int(std::ceil(m.extent.y))+12;
    m.grid.resize(m.w*m.h);
    auto warp=[&](const Shape& s,Point q) {
        return s.sample(s.center+Point{q.x*s.extent.x,q.y*s.extent.y});
    };
    for(int j=0;j<m.h;++j) for(int i=0;i<m.w;++i) {
        Point q={(i+m.x-m.center.x)/m.extent.x,(j+m.y-m.center.y)/m.extent.y};
        Cell l=warp(a,q),r=warp(b,q);
        Cell& cell=m.grid[j*m.w+i];
        cell.ink=mix(l.ink,r.ink,t);
        cell.outer=mix(l.outer,r.outer,t);
        cell.accent=mix(l.accent,r.accent,t);
        cell.pixel=paint(m.color,cell.ink,cell.outer,cell.accent);
    }
    return m;
}

inline Pixel blend(Pixel a,Pixel b,float t) {
    if(t>=1) return b;
    Pixel result=0;
    for(int shift=0;shift<32;shift+=8) {
        float from=(a>>shift)&255, to=(b>>shift)&255;
        result|=Pixel(mix(from,to,t)+.5f)<<shift;
    }
    return result;
}

struct ClickPose {
    float press=0, light=0;
    bool visible() const { return press!=0 || light!=0; }
};

// All times are relative to the input report, independent of frame rate.
class Click {
    unsigned held=0;
    int previous=0;
    double since=0, released=0, lift=0;
    ClickPose initial;
    float peak=0;
    static constexpr double attack=48, settle=144, release=184;
public:
    ClickPose at(double now) const {
        if(!peak) return {};
        double age=now-since;
        ClickPose from=initial;
        // Give two closely spaced taps a discernible lift between them.
        if(lift>0) {
            float t=ease(age/lift);
            from={initial.press*(1-.55f*t),initial.light*(1-.60f*t)};
            if(age<lift) return from;
            age-=lift;
        }
        float press=mix(from.press,peak,ease(age/attack));
        auto lightAt=[&](double t) {
            return mix(from.light,peak,ease(t/30)) *
                   (1-.36f*ease((t-30)/(settle-30)));
        };
        double up=std::max(attack,released-since-lift);
        if(held || age<up) return {press,lightAt(age)};
        double elapsed=age-up;
        if(elapsed>=release) return {};
        // A quicker rebound followed by a softer return to native size.
        constexpr double rebound=88;
        constexpr float overshoot=.25f;
        float spring=elapsed<rebound ? mix(1.f,-overshoot,ease(elapsed/rebound))
                                     : -overshoot*(1-ease((elapsed-rebound)/(release-rebound)));
        return {peak*spring,lightAt(up)*(1-ease(elapsed/98))};
    }
    bool active(double now) const {
        return peak && now<(held ? since+lift+settle :
                            std::max(released,since+lift+attack)+release);
    }
    void button(int id,bool down,double now) {
        if(id<1 || id>3) return;
        unsigned bit=1u<<id;
        if(down) {
            if(held&bit) return;
            initial=at(now);
            bool twice=!held && previous==id && now-since<=350;
            lift=twice && initial.press>.55f ? 26 : 0;
            peak=twice ? 1.26f : 1.f;
            previous=twice ? 0 : id;
            since=now;
            held|=bit;
        } else if(held&bit) {
            held&=~bit;
            if(!held) released=now;
        }
    }
};

// Scale around the click hotspot so pressing never shifts the pointer tip.
inline Shape pressedShape(const Shape& s,ClickPose pose) {
    Shape out=s;
    float size=1-.14f*pose.press;
    out.center=s.center*size;
    out.extent=s.extent*size;
    out.scale=s.scale*size;
    auto brighten=[&](float c) { return mix(c,255.f,.40f*pose.light); };
    out.color={brighten(s.color.r),brighten(s.color.g),brighten(s.color.b)};
    float weight=ease(std::abs(pose.press)/.22f);
    for(int j=0;j<s.h;++j) for(int i=0;i<s.w;++i) {
        Cell& c=out.grid[j*s.w+i];
        Pixel native=c.pixel;
        c=s.sample(Point{float(s.x+i),float(s.y+j)}*(1/size));
        c.ink*=size;
        c.outer*=size;
        // Preserve the original antialiasing at both ends of the motion.
        Pixel lit=paint(out.color,c.ink,c.outer,c.accent);
        c.pixel=blend(native,lit,weight);
    }
    return out;
}

class Transition {
    Shape start, goal, frame;
    double since=0, duration=0;
public:
    // The interpolated frame has no X11 name. Follow the target from the
    // first frame on entry and keep the outgoing I-beam white until it fades.
    bool whiteOnly(double now) const {
        return goal.textCursor || (active(now) && start.textCursor);
    }
    bool active(double now) const { return duration>0 && now<since+duration; }
    // Finish a transition permanently so a partial glyph cannot reappear
    // when the pointer slows down after crossing several controls.
    void finish() { duration=0; }
    const Shape& at(double now) {
        if(!active(now)) return goal;
        frame=morph(start,goal,ease((now-since)/duration));
        return frame;
    }
    void set(Shape next, double now, double ms) {
        // An animated native spinner has many frames of the same cursor.
        // Preserve those frames and never continually restart the tween.
        bool animated=next.name=="watch" || next.name=="wait" ||
                      next.name=="progress" || next.name=="left_ptr_watch";
        if(goal.styled && next.styled && !animated && ms>0) {
            if(next.x==goal.x && next.y==goal.y && next.w==goal.w && next.h==goal.h &&
               std::equal(next.grid.begin(),next.grid.end(),goal.grid.begin(),
                          [](Cell a,Cell b){return a.pixel==b.pixel;})) return;
            start=at(now); // retarget from the displayed geometry, even mid-morph
            duration=ms;
        } else duration=0;
        goal=std::move(next);
        since=now;
    }
};

class History {
    struct Sample { Point p; double t; };
    std::deque<Sample> samples;
    double observed=0;
public:
    void clear() { samples.clear(); }
    void push(Point p, double now) {
        if(!samples.empty()) {
            Sample last=samples.back();
            now=std::max(now,observed);
            // A fast flick can cross the old 155 px limit in one report.
            if((last.p-p).length()>512 || now-observed>180) clear();
            else if(last.p.x==p.x && last.p.y==p.y) {
                observed=now;
                return;
            } else if(now-last.t>24 && observed>last.t) {
                // Start a new stroke at the last position actually observed
                // during the pause, without assuming an input report rate.
                samples.push_back({last.p,observed});
            }
        }
        observed=now;
        samples.push_back({p,now});
        while(samples.size()>2 && samples[1].t<now-180) samples.pop_front();
    }
    bool active(double now, double ms) const {
        return ms>0 && samples.size()>1 && now<samples.back().t+ms;
    }
    // Use recent travel, not the length of the user-configurable trail.
    bool fast(double now) const {
        float distance=0;
        for(size_t i=samples.size();i>1 && samples[i-1].t>now-20;--i) {
            distance+=(samples[i-1].p-samples[i-2].p).length();
            if(distance>=20) return true;
        }
        return false;
    }
    // Keep the real, accelerated pointer path. Clip inside the oldest
    // segment so the cap retracts continuously even with slow input reports.
    std::vector<Point> path(double now, double ms) const {
        if(!active(now,ms)) return {};
        std::vector<Point> points{{}};
        Point head=samples.back().p;
        for(size_t i=samples.size()-1;i>0;--i) {
            Sample a=samples[i],b=samples[i-1];
            bool end=b.t<=now-ms;
            Point p=end && a.t>b.t ? mix(a.p,b.p,unit((a.t-now+ms)/(a.t-b.t))) : b.p;
            p=p-head;
            if(p.x!=points.back().x || p.y!=points.back().y) points.push_back(p);
            if(end) break;
        }
        return points;
    }

    // Trim from the oldest end by arc length. Keep the hotspot and every
    // intervening turn fixed as the trail grows out of slow motion.
    std::vector<Point> trailPath(double now, double ms, float scale, bool solid=true) const {
        if(!active(now,ms)) return {};
        // Retract the last stroke by distance, independent of whether its
        // motion arrived in one report or was spread over the full window.
        double last=samples.back().t;
        // The white gradient never includes samples older than its time window.
        auto points=path(solid ? last : now,ms);
        float length=0;
        for(size_t i=1;i<points.size();++i)
            length+=(points[i]-points[i-1]).length();
        float threshold=std::max(3.f,float(ms)*.22f)*scale;
        if(length<=threshold) return {};
        // Cubic Hermite ramp: zero slope at rest, unit slope at full speed.
        float keep=length;
        if(length<4*threshold) {
            float t=(length-threshold)/(3*threshold);
            keep=threshold*t*t*(9-5*t);
        }
        // Allow for the normal interval between reports from a 125 Hz mouse.
        double grace=std::min(8.,ms*.2);
        keep*=ease((last+ms-now)/(ms-grace));
        if(keep>=length) return points;
        if(keep<.01f) return {};
        for(size_t i=1;i<points.size();++i) {
            Point v=points[i]-points[i-1];
            float d=v.length();
            if(keep<=d) {
                points[i]=points[i-1]+v*(keep/d);
                points.resize(i+1);
                break;
            }
            keep-=d;
        }
        return points;
    }
};

struct Bounds {
    int x0=side, y0=side, x1=0, y1=0;
    void include(int l,int t,int r,int b) {
        x0=std::max(0,std::min(x0,l)); y0=std::max(0,std::min(y0,t));
        x1=std::min(side,std::max(x1,r)); y1=std::min(side,std::max(y1,b));
    }
    int width() const { return std::max(0,x1-x0); }
    int height() const { return std::max(0,y1-y0); }
};

class Renderer {
    std::vector<float> field=std::vector<float>(side*side,-1000);
    Bounds previous;
    // Equal spacing gives dense and sparse mouse reports the same weight.
    // Reflect across the endpoints to preserve both the hotspot and the cap.
    std::vector<Point> curve, scratch;
    void smooth(int radius) {
        int last=int(curve.size())-1;
        radius=std::min(radius,last);
        scratch.resize(curve.size());
        auto get=[&](int i) {
            if(i<0) return curve.front()*2-curve[-i];
            if(i>last) return curve.back()*2-curve[2*last-i];
            return curve[i];
        };
        Point sum=curve.front()*float(2*radius+1);
        scratch.front()=curve.front();
        for(int i=1;i<last;++i) {
            sum=sum+(get(i+radius)-get(i-radius-1));
            scratch[i]=sum*(1.f/(2*radius+1));
        }
        scratch.back()=curve.back();
        curve.swap(scratch);
    }

    struct Section { Point shift; float radius; };
    // Project the visible cursor onto the normal of the initial tangent.
    // An arrow's diagonal span is rarely centered on its bounding box.
    Section shoulder(const Shape& s,float stroke) {
        outline.clear();
        Point v=curve[std::min(curve.size()-1,size_t(12*s.scale))];
        float len=v.length();
        Point radii={s.extent.x*.5f-stroke,s.extent.y*.5f-stroke};
        if(len<1) return {{},std::min(radii.x,radii.y)};
        Point n={-v.y/len,v.x/len};
        float lo=1000,hi=-1000;
        for(int j=0;j<s.h;++j) for(int i=0;i<s.w;++i) {
            const Cell& c=s.grid[j*s.w+i];
            if(c.outer<0 || c.outer>1.5f) continue;
            Point edge=Point{float(i+s.x),float(j+s.y)}-s.center;
            outline.push_back({edge,c.outer});
            float p=edge.dot(n);
            lo=std::min(lo,p-c.outer);
            hi=std::max(hi,p+c.outer);
        }
        if(hi<=lo) return {{},std::min(radii.x,radii.y)};
        return {n*((hi+lo)*.5f),(hi-lo)*.5f-stroke};
    }

    // Connect the exposed corners to the first full cross section with
    // common tangents. Only the join is convex, so turns stay on the path.
    struct Edge { Point p; float distance; };
    std::vector<Edge> outline;
    void join(const Shape& s,Section root,float stroke,float length,Bounds& box) {
        float amount=ease((length/s.scale-12)/26);
        if(amount<=0 || outline.empty()) return;
        float reach=std::min(.3f*length,13*s.scale);
        Point end=curve[std::lround((curve.size()-1)*reach/length)]+root.shift;
        float r=root.radius-(1-amount)*std::max(0.f,root.radius-3*s.scale);
        constexpr int count=32;
        std::array<Edge,count> planes;
        for(int i=0;i<count;++i) {
            float angle=i*(6.283185307f/count);
            Point n={std::cos(angle),std::sin(angle)};
            float h=end.dot(n)+r;
            for(auto e:outline) h=std::max(h,e.p.dot(n)+e.distance-stroke);
            planes[i]={n,h};
        }
        Point center=Point{origin,origin}+s.center;
        float margin=r+stroke+2;
        Bounds rect;
        rect.include(origin+s.x,origin+s.y,origin+s.x+s.w,origin+s.y+s.h);
        rect.include(std::floor(center.x+end.x-margin),std::floor(center.y+end.y-margin),
                     std::ceil(center.x+end.x+margin)+1,std::ceil(center.y+end.y+margin)+1);
        box.include(rect.x0,rect.y0,rect.x1,rect.y1);
        for(int y=rect.y0;y<rect.y1;++y) for(int x=rect.x0;x<rect.x1;++x) {
            float& ink=field[y*side+x];
            if(ink>=.5f) continue;
            Point p={x-center.x,y-center.y};
            float d=1000;
            for(auto plane:planes) d=std::min(d,plane.distance-plane.p.dot(p));
            if(d<=-stroke-.5f) continue;
            float base=std::max(ink,s.at(x-origin,y-origin).ink);
            if(d>base) ink=mix(base,d,amount);
        }
    }

    void stamp(const Shape& s, Section root, Point offset, float travel, float length,
               float stroke, Bounds& box) {
        // A full ellipse overwhelms a short stroke. Sweep a progressively
        // smaller copy of the native silhouette until there is enough room
        // for a full-width shoulder and a separate rounded tip.
        float shapeMix=ease((length/s.scale-14)/30);
        float nativeSize=1-.68f*(1-shapeMix)*ease(travel/(36*s.scale));
        float u=travel/std::max(length,34*s.scale);
        float t=unit((u-.31f)/.69f);
        float cap=3.6f*s.scale;
        float radius=mix(std::max(cap,root.radius),cap,t*t);
        float roundness=shapeMix*ease((travel/s.scale-6)/7);
        // Once the tangent join covers the root, retire the individual
        // stamps there. Their corners can poke through a straight edge.
        float inset=std::max(0.f,13*s.scale-travel)*ease((length/s.scale-34)/10);
        Point shift=root.shift*roundness;
        Point center=Point{origin,origin}+offset+s.center+shift;
        float margin=stroke+1;
        float w=(roundness<1 ? std::max(radius,s.extent.x*.5f+std::abs(shift.x)) : radius)+margin;
        float h=(roundness<1 ? std::max(radius,s.extent.y*.5f+std::abs(shift.y)) : radius)+margin;
        Bounds rect;
        rect.include(std::floor(center.x-w),std::floor(center.y-h),
                     std::ceil(center.x+w)+1,std::ceil(center.y+h)+1);
        box.include(rect.x0,rect.y0,rect.x1,rect.y1);
        for(int y=rect.y0;y<rect.y1;++y) {
            float dy=y-center.y;
            for(int x=rect.x0;x<rect.x1;++x) {
                float& ink=field[y*side+x];
                if(ink>=.5f) continue;
                float dx=x-center.x;
                float d=radius-std::sqrt(dx*dx+dy*dy);
                if(roundness<1) {
                    Point local=shift+Point{dx,dy};
                    float native=s.sample(s.center+local*(1/nativeSize)).ink*nativeSize;
                    // Beyond the source grid its constant outside value is
                    // unreliable after scaling. Bound it by the scaled glyph.
                    native=std::min({native,s.extent.x*.5f*nativeSize-std::abs(local.x),
                                            s.extent.y*.5f*nativeSize-std::abs(local.y)});
                    d=mix(native,d,roundness);
                }
                ink=std::max(ink,d-inset);
            }
        }
    }

    // A translated stamp has the same fractional offset at every pixel.
    // Pack only the outer distance plane once per frame, then interpolate
    // contiguous rows instead of sampling three shape channels per pixel.
    std::vector<float> contour;
    struct Span { int begin,end; };
    std::vector<Span> spans;
    void prepareFringe(const Shape& s) {
        contour.resize(s.grid.size());
        spans.assign(s.h,{s.w,0});
        // A bilinear sample can contribute only when at least one of the
        // four corners has nonzero coverage. Skip the rest of each row.
        for(int j=0;j<s.h;++j) for(int i=0;i<s.w;++i) {
            int k=j*s.w+i;
            contour[k]=s.grid[k].outer;
            if(contour[k]<=-.5f) continue;
            for(int row=std::max(0,j-1);row<=j;++row) {
                spans[row].begin=std::min(spans[row].begin,i-1);
                spans[row].end=std::max(spans[row].end,i+1);
            }
        }
    }
    void fringe(const Shape& s,Point offset,float opacity,Bounds& box) {
        float left=origin+s.x+offset.x,top=origin+s.y+offset.y;
        int x0=std::ceil(left),y0=std::ceil(top);
        float u=x0-left,v=y0-top;
        // The shape grid includes transparent padding on all four sides.
        Bounds rect;
        rect.include(x0,y0,x0+s.w-1,y0+s.h-1);
        if(!rect.width() || !rect.height()) return;
        box.include(rect.x0,rect.y0,rect.x1,rect.y1);
        for(int y=rect.y0;y<rect.y1;++y) {
            Span span=spans[y-y0];
            int start=std::max(rect.x0,x0+span.begin);
            int count=std::min(rect.x1,x0+span.end)-start;
            if(count<=0) continue;
            const float* row=contour.data()+(y-y0)*s.w+(start-x0);
            const float* below=row+s.w;
            float* dst=field.data()+y*side+start;
            for(int x=0;x<count;++x) {
                float d=mix(mix(row[x],row[x+1],u),mix(below[x],below[x+1],u),v);
                dst[x]=std::max(dst[x],opacity*unit(d+.5f));
            }
        }
    }

    float prepareCurve(const Shape& s,const std::vector<Point>& points,bool solid) {
        // Bound the coordinates, not the travelled distance. Long turns
        // and reversals can fit entirely inside the overlay.
        float margin=std::max(std::abs(s.center.x)+s.extent.x*.5f,
                              std::abs(s.center.y)+s.extent.y*.5f)+4*s.scale;
        float limit=origin-margin, length=0;
        auto fraction=[limit](float a,float b) {
            return std::abs(b)<=limit ? 1.f : (std::copysign(limit,b)-a)/(b-a);
        };
        for(size_t i=1;i<points.size();++i) {
            Point a=points[i-1],b=points[i];
            float part=solid ? std::min(fraction(a.x,b.x),fraction(a.y,b.y)) : 1.f;
            length+=part*(b-a).length();
            if(part<1) break;
        }
        if(length<=0) return 0;
        float spacing=solid ? .85f : .85f+.55f*ease((length-240)/240);
        int steps=std::ceil(length/spacing);
        curve.resize(steps+1);
        curve[0]={};
        float walked=0;
        int next=1;
        for(size_t i=1;i<points.size() && next<=steps;++i) {
            Point a=points[i-1],v=points[i]-a;
            float distance=v.length();
            if(distance==0) continue;
            while(next<=steps) {
                float target=length*(float(next)/steps);
                if(target>walked+distance && i+1<points.size()) break;
                curve[next++]=a+v*unit((target-walked)/distance);
            }
            walked+=distance;
        }
        int radius=std::lround(10*s.scale);
        smooth(radius);
        smooth(radius);
        if(!solid) prepareFringe(s);
        return length;
    }

    float sweep(const Shape& s,float length,float stroke,Bounds& box,bool solid,int tx,int ty) {
        int steps=int(curve.size())-1;
        if(!solid) {
            for(int i=1;i<=steps;++i)
                fringe(s,curve[i]-Point{float(tx),float(ty)},1-ease(float(i)/steps),box);
            return .82f*ease(length/(5*s.scale));
        }
        Section root=shoulder(s,stroke);
        for(int i=1;i<=steps;++i) {
            float d=length*(float(i)/steps);
            stamp(s,root,curve[i],d,length,stroke,box);
        }
        join(s,root,stroke,length,box);
        return ease(length/(6*s.scale));
    }
    Bounds tile(const Shape& s,float length,bool solid,int tx,int ty) {
        for(int y=previous.y0;y<previous.y1;++y) {
            std::fill_n(field.data()+y*side+previous.x0,previous.width(),-1000.f);
            std::fill_n(pixels.data()+y*side+previous.x0,previous.width(),0);
        }
        Bounds box;
        if(tx==0 && ty==0) box.include(origin+s.x,origin+s.y,origin+s.x+s.w,origin+s.y+s.h);
        float stroke=1.82f*s.scale;
        float strength=length>0 ? sweep(s,length,stroke,box,solid,tx,ty) : 0;
        for(int y=box.y0;y<box.y1;++y) for(int x=box.x0;x<box.x1;++x) {
            int i=y*side+x;
            const Cell& c=s.at(x-origin+tx,y-origin+ty);
            float d=field[i];
            if(!solid) {
                // Premultiplied source-over with the untouched cursor on top.
                Pixel white=Pixel((255-(c.pixel>>24))*strength*unit(d)+.5f);
                pixels[i]=c.pixel+white*0x01010101u;
            } else if(d < -stroke-.5f || (c.ink>=d && c.outer>=d+stroke)) {
                pixels[i]=c.pixel;
            } else {
                float fill=std::max(c.ink,d);
                float outline=std::max(c.outer,d+stroke);
                Pixel swept=paint(s.color,fill,outline,c.accent);
                // Fade only the added coverage near the motion threshold.
                pixels[i]=blend(c.pixel,swept,strength);
            }
        }
        previous=box;
        return box;
    }
public:
    std::vector<Pixel> pixels=std::vector<Pixel>(side*side);

    // Sample once for the entire time window. Continue the same curve and
    // opacity ramp across tile boundaries, using one reusable pixel buffer.
    template<class Upload>
    void render(const Shape& s,const std::vector<Point>& points,bool solid,Upload upload) {
        float length=s.styled && points.size()>1 ? prepareCurve(s,points,solid) : 0;
        int left=0,right=0,top=0,bottom=0;
        if(!solid && length>0) {
            auto index=[](float v) { return int(std::floor((origin+v)/side)); };
            for(Point p:curve) {
                left=std::min(left,index(p.x+s.x));
                right=std::max(right,index(p.x+s.x+s.w));
                top=std::min(top,index(p.y+s.y));
                bottom=std::max(bottom,index(p.y+s.y+s.h));
            }
        }
        for(int j=top;j<=bottom;++j) for(int i=left;i<=right;++i) {
            Bounds box=tile(s,length,solid,i*side,j*side);
            if(box.width() && box.height()) upload(box,i*side,j*side);
        }
    }

    Bounds draw(const Shape& s,const std::vector<Point>& points,bool solid=true) {
        float length=s.styled && points.size()>1 ? prepareCurve(s,points,solid) : 0;
        return tile(s,length,solid,0,0);
    }
};
} // namespace trail
