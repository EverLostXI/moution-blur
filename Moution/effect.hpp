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
constexpr int maxSprite = 96, origin = 192, side = 2 * origin;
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
    bool visible=false, styled=false;
    std::string name;
    const Cell& at(int px, int py) const {
        static const Cell outside;
        int i=px-x, j=py-y;
        return i<0 || i>=w || j<0 || j>=h ? outside : grid[j*w+i];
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

class Transition {
    Shape start, goal, frame;
    double since=0, duration=0;
public:
    bool active(double now) const { return duration>0 && now<since+duration; }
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
            if((last.p-p).length()>155 || now-observed>180) clear(); // warp or resume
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
    struct Mask { float ink, solid; };
    std::vector<Mask> mask;

    // Capture the full outline in all directions. The interior of the swept
    // area must stay solid even for split resize glyphs and thin I-beams.
    void footprint(const Shape& s,float stroke) {
        mask.resize(s.grid.size());
        for(size_t i=0;i<mask.size();++i) mask[i]={s.grid[i].ink,1000};
        for(int k=0;k<24;++k) {
            float angle=k*(6.283185307f/24);
            Point n={std::cos(angle),std::sin(angle)};
            float edge=-1000;
            for(int j=0;j<s.h;++j) for(int i=0;i<s.w;++i) {
                float d=s.grid[j*s.w+i].outer;
                if(d>=0 && d<1.5f)
                    edge=std::max(edge,i*n.x+j*n.y+d);
            }
            for(int j=0;j<s.h;++j) for(int i=0;i<s.w;++i) {
                float& distance=mask[j*s.w+i].solid;
                distance=std::min(distance,edge-stroke-i*n.x-j*n.y);
            }
        }
    }

    // Sweep the cursor's own ink silhouette. Each stamp uses the same
    // hotspot displacement as the corresponding X11 pointer position.
    // Only the cross section tapers: the path itself is never deformed.
    void stamp(const Shape& s, Point offset, float u, Bounds& box) {
        float t=unit((u-.20f)/.80f);
        float size=1-.78f*t*(.6f+.4f*t);
        float roundness=unit((u-.78f)/.22f);
        float cap=2.4f*s.scale;
        float solid=unit(offset.length()/(10*s.scale));
        Point center=Point{origin,origin}+offset+s.center;
        float margin=2*s.scale+1;
        float rx=std::max(s.extent.x*.5f*size,cap)+margin;
        float ry=std::max(s.extent.y*.5f*size,cap)+margin;
        Bounds rect;
        rect.include(std::floor(center.x-rx),std::floor(center.y-ry),
                     std::ceil(center.x+rx)+1,std::ceil(center.y+ry)+1);
        box.include(rect.x0,rect.y0,rect.x1,rect.y1);
        float inverse=1/size;
        auto sample=[&](int i) { return mix(mask[i].ink,mask[i].solid,solid); };
        for(int y=rect.y0;y<rect.y1;++y) {
          float sy=s.center.y-s.y+(y-center.y)*inverse;
          int j=std::floor(sy);
          for(int x=rect.x0;x<rect.x1;++x) {
            float& ink=field[y*side+x];
            if(ink>=.5f) continue;
            Point delta={x-center.x,y-center.y};
            float sx=s.center.x-s.x+delta.x*inverse;
            int i=std::floor(sx);
            float d=-8;
            if(i>=0 && i+1<s.w && j>=0 && j+1<s.h) {
                int p=j*s.w+i;
                d=mix(mix(sample(p),sample(p+1),sx-i),
                      mix(sample(p+s.w),sample(p+s.w+1),sx-i),sy-j)*size;
            }
            if(roundness>0) d=mix(d,cap-delta.length(),roundness);
            ink=std::max(ink,d);
          }
        }
    }

    void sweep(const Shape& s,const std::vector<Point>& points,float stroke,Bounds& box) {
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
            float part=std::min(fraction(a.x,b.x),fraction(a.y,b.y));
            length+=part*(b-a).length();
            if(part<1) break;
        }
        footprint(s,stroke);
        float walked=0;
        for(size_t i=1;i<points.size() && walked<length;++i) {
            Point a=points[i-1],v=points[i]-a;
            float distance=v.length();
            if(distance<.001f) continue;
            float segment=std::min(distance,length-walked);
            // Preserve every original vertex, including reversals. Insert
            // samples only on that segment to keep fast strokes continuous.
            int steps=std::ceil(segment/.75f);
            for(int j=1;j<=steps;++j) {
                float d=segment*j/steps;
                stamp(s,a+v*(d/distance),(walked+d)/std::max(length,10*s.scale),box);
            }
            walked+=segment;
        }
    }
public:
    std::vector<Pixel> pixels=std::vector<Pixel>(side*side);
    Bounds draw(const Shape& s, const std::vector<Point>& points) {
        for(int y=previous.y0;y<previous.y1;++y) {
            std::fill_n(field.data()+y*side+previous.x0,previous.width(),-1000.f);
            std::fill_n(pixels.data()+y*side+previous.x0,previous.width(),0);
        }
        Bounds box;
        box.include(origin+s.x,origin+s.y,origin+s.x+s.w,origin+s.y+s.h);
        float stroke=1.82f*s.scale;
        if(s.styled && points.size()>1) sweep(s,points,stroke,box);
        for(int y=box.y0;y<box.y1;++y) for(int x=box.x0;x<box.x1;++x) {
            int i=y*side+x;
            const Cell& c=s.at(x-origin,y-origin);
            float d=field[i];
            if(d < -stroke-.5f || (c.ink>=d && c.outer>=d+stroke)) {
                pixels[i]=c.pixel;
            } else {
                float fill=std::max(c.ink,d);
                float outline=std::max(c.outer,d+stroke);
                pixels[i]=paint(s.color,fill,outline,c.accent);
            }
        }
        Bounds dirty=box;
        dirty.include(previous.x0,previous.y0,previous.x1,previous.y1);
        previous=box;
        return dirty;
    }
};
} // namespace trail
