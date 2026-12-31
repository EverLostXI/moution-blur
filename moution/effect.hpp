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
// A close contact shadow and a wider, downward falloff. Keep both offsets
// in screen space even when the eye stretches or changes direction.
constexpr float eyeShadowRadius=3.8f, eyeShadowOffset=1.3f;
constexpr float eyeShadowReach=eyeShadowRadius+eyeShadowOffset;
inline float eyeShadow(float distance,float inwardY,float scale) {
    float d=distance/scale;
    float contact=.30f*ease(.5f+(d-.25f*inwardY)/4.5f);
    float soft=.42f*ease(.5f+(d-eyeShadowOffset*inwardY)/(2*eyeShadowRadius));
    return contact+(1-contact)*soft;
}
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
    static constexpr int padding=5;
    int x=0, y=0, w=0, h=0;
    std::vector<Cell> grid;
    Point center, extent;
    Color color;
    float scale=1, canvasScale=1;
    float eyeTrail=0;
    Point eyeLag;
    bool preserveFace=false;
    float discMix=0; // Transition from a fitted shoulder to an exact circular sweep.
    float textMix=0, trailOpacity=1;
    bool visible=false, styled=false;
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
        constexpr int pad=padding;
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
            // Icons in a theme share a canvas even when the artwork varies.
            s.canvasScale=std::clamp(std::max(width,height)/32.f,.5f,2.5f);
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
        // Flood from the padding through non-ink pixels. Enclosed white
        // belongs to the artwork (e.g. a lens), not the joinable rim.
        std::vector<bool> outside(s.grid.size());
        std::vector<int> pending{0};
        outside[0]=true;
        while(!pending.empty()) {
            int k=pending.back();
            pending.pop_back();
            for(int next : {k-1,k+1,k-s.w,k+s.w}) {
                if(next<0 || next>=s.w*s.h || outside[next] || s.grid[next].ink>-.2f) continue;
                outside[next]=true;
                pending.push_back(next);
            }
        }
        for(int k=0;k<s.w*s.h;++k) {
            if(!outside[k] && s.grid[k].outer>.4f && s.grid[k].ink<-.4f) {
                s.preserveFace=true;
                break;
            }
        }
        s.textMix=s.isTextCursor() ? 1.f : 0.f;
        s.distance(&Cell::ink);
        s.distance(&Cell::outer);
        s.styled=std::any_of(s.grid.begin(),s.grid.end(),[](const Cell& c){ return c.ink>0; });
        return s;
    }

    Cell sample(Point p) const {
        int i=std::floor(p.x),j=std::floor(p.y);
        float u=p.x-i,v=p.y-j;
        auto interpolate=[&](const Cell& a,const Cell& b,const Cell& c,const Cell& d) {
            auto channel=[&](float Cell::*f) {
                return mix(mix(a.*f,b.*f,u),mix(c.*f,d.*f,u),v);
            };
            return Cell{0,channel(&Cell::ink),channel(&Cell::outer),channel(&Cell::accent)};
        };
        if(i>=x && i+1<x+w && j>=y && j+1<y+h) {
            const Cell* row=&grid[(j-y)*w+i-x];
            return interpolate(row[0],row[1],row[w],row[w+1]);
        }
        return interpolate(at(i,j),at(i+1,j),at(i,j+1),at(i+1,j+1));
    }
};

// XFixes can announce the same artwork under different cursor IDs.
// Compare all inputs to Shape::read before reusing its distance fields.
class CursorCache {
    std::array<Shape,8> recent;
    size_t next=0;
public:
    template<class T>
    Shape read(const T* pixels,int w,int h,int hx,int hy,const char* name) {
        for(const auto& s:recent) {
            if(!s.styled || s.w!=w+2*Shape::padding || s.h!=h+2*Shape::padding ||
               s.x!=-hx-Shape::padding || s.y!=-hy-Shape::padding ||
               s.name!=(name ? name : "")) continue;
            bool same=true;
            for(int y=0;y<h && same;++y) for(int x=0;x<w;++x) {
                if(s.at(x-hx,y-hy).pixel!=Pixel(pixels[y*w+x])) {
                    same=false;
                    break;
                }
            }
            if(same) return s;
        }
        Shape result=Shape::read(pixels,w,h,hx,hy,name);
        if(result.styled) {
            recent[next]=result;
            next=(next+1)%recent.size();
        }
        return result;
    }
};

// Register both shapes to a moving bounding box before interpolating their
// signed distances. Interpolating alpha would show two ghost images instead.
inline Shape morph(const Shape& a,const Shape& b,float t) {
    if(t<=0) return a;
    if(t>=1) return b;
    Shape m;
    m.visible=m.styled=true;
    m.preserveFace=a.preserveFace || b.preserveFace;
    m.textMix=mix(a.textMix,b.textMix,t);
    m.extent=mix(a.extent,b.extent,t);
    m.center=mix(a.center,b.center,t);
    m.scale=mix(a.scale,b.scale,t);
    m.canvasScale=mix(a.canvasScale,b.canvasScale,t);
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
    if(a==b) return a;
    if(t>=1) return b;
    Pixel result=0;
    for(int shift=0;shift<32;shift+=8) {
        float from=(a>>shift)&255, to=(b>>shift)&255;
        result|=Pixel(mix(from,to,t)+.5f)<<shift;
    }
    return result;
}

// Limit recent travel before smoothing. A burst can reach the same
// plateau as ordinary browsing, but cannot shorten the easing time.
class Scroll {
    struct Push { double time; Point delta; };
    std::deque<Push> pushes;
    static constexpr double window=76, ramp=72, exposure=48;
    static Point target(Point travel) {
        float n=travel.length();
        if(n<.0001f) return {};
        // One observed pixel earns half tilt. Ease below it so nearly
        // cancelling reports cannot amplify floating-point residue.
        float tilt=.36f*(ease(n*pixelsPerUnit)+ease(n/.42f));
        return travel*(tilt/n);
    }
public:
    static constexpr float pixelsPerUnit=28.f;
    void push(Point delta,double now) {
        if(!delta.x && !delta.y) return;
        if(!pushes.empty() && now-pushes.back().time<2)
            pushes.back().delta=pushes.back().delta+delta;
        else pushes.push_back({now,delta});
    }
    Point sample(double now) const {
        // Integrate the capped target over a smooth time kernel. Each
        // report enters and leaves the window once, independently of FPS.
        Point travel,result;
        size_t first=0,last=0;
        float remaining=1;
        while(first<pushes.size()) {
            double expiry=pushes[first].time+window;
            bool enter=last<pushes.size() && pushes[last].time<=expiry;
            double time=enter ? pushes[last].time : expiry;
            if(time>=now) break;
            float weight=ease((now-time)/ramp);
            if(weight<remaining) result=result+target(travel)*(remaining-weight);
            remaining=weight;
            if(enter) travel=travel+pushes[last++].delta;
            else travel=travel-pushes[first++].delta;
        }
        return result+target(travel)*remaining;
    }
    // Integrate actual page pixels over the same smoothing kernel, without
    // passing through the tilt limiter. Project 14 ms of travel at this speed.
    Point blurOffset(double now) const {
        Point pixels;
        for(auto p:pushes) {
            double age=now-p.time;
            float weight=ease(age/ramp)-ease((age-window)/ramp);
            pixels=pixels+p.delta*(pixelsPerUnit*weight);
        }
        return pixels*(14.f/window);
    }
    Point at(double now) {
        while(!pushes.empty() && now-pushes.front().time>=window+ramp+exposure)
            pushes.pop_front();
        return sample(now);
    }
    bool active() const { return !pushes.empty(); }
};

inline Pixel samplePixel(const Shape& s,Point p) {
    int x=std::floor(p.x),y=std::floor(p.y);
    if(x<s.x-1 || y<s.y-1 || x>=s.x+s.w || y>=s.y+s.h) return 0;
    if(x>=s.x && x+1<s.x+s.w && y>=s.y && y+1<s.y+s.h) {
        const Cell* a=&s.grid[(y-s.y)*s.w+x-s.x];
        if(!(a[0].pixel|a[1].pixel|a[s.w].pixel|a[s.w+1].pixel)) return 0;
        return blend(blend(a[0].pixel,a[1].pixel,p.x-x),
                     blend(a[s.w].pixel,a[s.w+1].pixel,p.x-x),p.y-y);
    }
    auto row=[&](int r) { return blend(s.at(x,r).pixel,s.at(x+1,r).pixel,p.x-x); };
    return blend(row(y),row(y+1),p.y-y);
}

inline Shape scrolledShape(const Shape& s,Point motion,bool pixelsOnly=false) {
    float amount=motion.length();
    if(amount<.001f) return s;
    Point axis=motion*(1/amount);
    float angle=.55f*std::min(amount,1.f);
    float cs=std::cos(angle);
    float camera=std::max(1.3f*std::max(s.extent.x,s.extent.y),1.5f*s.center.length());
    float depth=std::sin(angle)/camera;

    // Tilt a flat sprite about its centre. The edge in the direction
    // of page travel comes closer, so its projected width increases.
    auto project=[&](Point p) {
        float t=p.dot(axis);
        return (p+axis*((cs-1)*t))*(1/(1-depth*t));
    };
    // Translate the projected plane so the click point stays at (0,0).
    Point anchor=project(s.center*(-1));
    Point lo{},hi{};
    for(float x:{-.5f,.5f}) for(float y:{-.5f,.5f}) {
        Point corner=project({x*s.extent.x,y*s.extent.y});
        lo={std::min(lo.x,corner.x),std::min(lo.y,corner.y)};
        hi={std::max(hi.x,corner.x),std::max(hi.y,corner.y)};
    }
    Shape out=s;
    out.discMix=0; // A tilted disc needs the projected outline again.
    out.center=(lo+hi)*.5f-anchor;
    out.extent=hi-lo;
    int pad=int(std::ceil(6*s.scale))+2;
    out.x=int(std::floor(lo.x-anchor.x))-pad;
    out.y=int(std::floor(lo.y-anchor.y))-pad;
    out.w=int(std::ceil(hi.x-anchor.x))+pad-out.x+1;
    out.h=int(std::ceil(hi.y-anchor.y))+pad-out.y+1;
    out.grid.assign(out.w*out.h,Cell{});
    for(int j=0;j<out.h;++j) for(int i=0;i<out.w;++i) {
        // Inverse perspective sampling keeps the plane free of gaps.
        Point q=Point{float(out.x+i),float(out.y+j)}+anchor;
        float t=q.dot(axis),denom=cs+depth*t;
        if(denom<=.01f) continue;
        Point p=s.center+(q*cs+axis*((1-cs)*t))*(1/denom);
        Cell& c=out.grid[j*out.w+i];
        // Prior exposures contribute colour only. Their distance fields are
        // never used for hit geometry or the movement trail.
        if(!pixelsOnly) c=s.sample(p);
        // Interpolate native premultiplied colours, including white artwork.
        c.pixel=samplePixel(s,p);
    }
    return out;
}

struct ExposurePixel {
    float a=0,r=0,g=0,b=0;
    void add(Pixel p,float w) {
        a+=(p>>24)*w;
        r+=((p>>16)&255)*w;
        g+=((p>>8)&255)*w;
        b+=(p&255)*w;
    }
};

inline void expose(std::vector<ExposurePixel>& layers,const Shape& head,
                   const Shape& echo,Point offset,float weight) {
    int x=std::floor(offset.x),y=std::floor(offset.y);
    float u=offset.x-x,v=offset.y-y;
    float tl=weight*(1-u)*(1-v),tr=weight*u*(1-v);
    float bl=weight*(1-u)*v,br=weight*u*v;
    int left=echo.x+x-head.x,top=echo.y+y-head.y;
    for(int j=std::max(0,-top);j<std::min(echo.h,head.h-top-1);++j)
        for(int i=std::max(0,-left);i<std::min(echo.w,head.w-left-1);++i) {
            Pixel p=echo.grid[j*echo.w+i].pixel;
            if(!p) continue;
            ExposurePixel* dst=&layers[(top+j)*head.w+left+i];
            dst[0].add(p,tl);
            if(tr) dst[1].add(p,tr);
            if(bl) dst[head.w].add(p,bl);
            if(br) dst[head.w+1].add(p,br);
        }
}

// Keep the current silhouette sharp. Earlier tilts contribute only colour
// behind it, never geometry for the mouse movement trail.
inline Shape scrollFrame(const Shape& glyph,Point motion,const Scroll& scroll,double now,float visibility=1) {
    Shape sharp=scrolledShape(glyph,motion);
    Point travel=scroll.blurOffset(now)*visibility;
    float distance=travel.length();
    if(distance<.05f) return sharp;

    // Grow only the colour canvas in the direction of travel. The outline
    // and the bounds used for the ordinary pointer trail stay unchanged.
    Shape head=sharp;
    int dx=std::ceil(std::abs(travel.x)),dy=std::ceil(std::abs(travel.y));
    if(travel.x<0) head.x-=dx;
    if(travel.y<0) head.y-=dy;
    head.w+=dx; head.h+=dy;
    head.grid.assign(head.w*head.h,Cell{});
    for(int j=0;j<sharp.h;++j)
        std::copy_n(sharp.grid.begin()+j*sharp.w,sharp.w,
                    head.grid.begin()+(j+sharp.y-head.y)*head.w+sharp.x-head.x);

    // Integrate in floating point so weak samples survive on long sweeps.
    // Each interval grows from zero weight instead of redistributing all
    // the existing samples when the blur crosses a pixel boundary.
    std::vector<ExposurePixel> layers(head.grid.size());
    float strength=distance/(distance+1.f);
    Shape previous;
    Point lastTilt;
    for(int step=0;step<6;++step) {
        Point past=scroll.sample(now-8*step-4)*visibility;
        float change=(past-motion).length();
        if(change>.42f) past=motion+(past-motion)*(.42f/change);
        // A steady scroll often repeats the same projection across samples.
        bool tilted=change>.005f;
        if(tilted && (previous.grid.empty() || past.x!=lastTilt.x || past.y!=lastTilt.y)) {
            previous=scrolledShape(glyph,past,true);
            lastTilt=past;
        }
        const Shape& echo=tilted ? previous : sharp;

        // Distribute each nontransparent source pixel bilinearly. This
        // avoids scanning the enlarged canvas for every exposure sample.
        for(float start=0;start<distance/6;start+=1) {
            float span=std::min(1.f,distance/6-start);
            float t=step/6.f+(start+.5f*span)/distance;
            float weight=(1.85f-1.45f*ease(t))*strength*span/(255*distance);
            Point offset=travel*t;
            expose(layers,head,echo,offset,weight);
        }
    }

    // Match visible opacity across silhouettes. A narrow I-beam exposes
    // less blur than a palm. Measure only what the foreground leaves visible.
    float energy=0;
    for(size_t i=0;i<layers.size();++i) {
        auto& layer=layers[i];
        if(!layer.a || (head.grid[i].pixel>>24)==255) continue;
        float visible=1-(head.grid[i].pixel>>24)/255.f;
        float alpha=visible*(-std::expm1(-layer.a));
        energy+=alpha*alpha;
    }
    // Reference is a 32 px cursor canvas. A long exposure spreads a finite
    // silhouette over more pixels, so the reference also fades with speed.
    float relative=distance/(38*glyph.canvasScale);
    float reference=4.6f*glyph.canvasScale*distance*strength*strength/(1+relative*relative);
    float gain=std::clamp(std::sqrt(reference/std::max(energy,.001f)),.8f,1.45f);
    for(size_t i=0;i<layers.size();++i) {
        const auto& layer=layers[i];
        Pixel& front=head.grid[i].pixel;
        if(!layer.a || (front>>24)==255) continue;
        float alpha=-std::expm1(-layer.a*gain);
        // Roll off only dense overlaps so a thin glyph never leaves a
        // second, nearly opaque pointer behind it.
        if(alpha>.60f) alpha=.60f+.10f*(-std::expm1(-10*(alpha-.60f)));
        float factor=(255-(front>>24))*alpha/layer.a;
        auto channel=[&](float c){return Pixel(c*factor+.5f);};
        front+=(channel(layer.a)<<24)|(channel(layer.r)<<16)|(channel(layer.g)<<8)|channel(layer.b);
    }
    if(head.x<=0 && head.y<=0 && -head.x<head.w && -head.y<head.h)
        head.grid[-head.y*head.w-head.x].pixel=sharp.at(0,0).pixel;
    return head;
}

struct ClickPose {
    float press=0, light=0;
    bool visible() const { return press!=0 || light!=0; }
};

// The secondary button has its own clock so a menu click can overlap the
// last part of the swing without restarting or holding the primary press.
class RightClick {
    static constexpr double attack=68, settle=166, rebound=92, echo=170, end=246;
    bool held=false, started=false;
    double since=0, up=0, lift=0;
    float initial=0;
    float lean(double age) const {
        float from=initial;
        if(lift>0) {
            from=mix(initial,.28f,ease(age/lift));
            if(age<lift) return from;
            age-=lift;
        }
        if(age<attack) return mix(from,1.f,ease(age/attack));
        return mix(1.f,.54f,ease((age-attack)/(settle-attack)));
    }
public:
    float at(double now) const {
        if(!started) return 0;
        if(held || now<up) return lean(now-since);
        double age=now-up;
        if(age>=end) return 0;
        float peak=lean(up-since);
        if(age<rebound) return peak*mix(1.f,-.40f,ease(age/rebound));
        if(age<echo) return peak*mix(-.40f,.12f,ease((age-rebound)/(echo-rebound)));
        return peak*.12f*(1-ease((age-echo)/(end-echo)));
    }
    bool active(double now) const {
        return started && now<(held ? since+lift+settle : up+end);
    }
    void button(bool down,double now) {
        if(down==held) return;
        if(down) {
            initial=at(now);
            lift=initial>.5f ? 32 : 0;
            started=true;
            since=now;
        } else {
            // Even a one-report tap gets a complete wind-up.
            up=std::max(now,since+lift+attack);
        }
        held=down;
    }
};

// All times are relative to the input report, independent of frame rate.
class Click {
    RightClick right;
    unsigned held=0;
    int previous=0;
    double since=0, released=0, lift=0;
    ClickPose initial;
    float peak=0;
    static constexpr double attack=48, settle=144, release=184;
public:
    float swing(double now) const { return right.at(now); }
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
        return right.active(now) || (peak && now<(held ? since+lift+settle :
                            std::max(released,since+lift+attack)+release));
    }
    void releaseAll(double now) {
        right.button(false,now);
        if(held) { held=0; released=now; }
    }
    void button(int id,bool down,double now) {
        if(id==3) return right.button(down,now);
        if(id<1 || id>2) return;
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

// Pivot at the actual hotspot. Let the body squash a little as it tilts
// upright and stretch on the backswing, keeping its area constant.
inline Shape swungShape(const Shape& s,float swing) {
    if(!swing) return s;
    float cs=std::cos(.29f*swing),sn=std::sin(.29f*swing);
    float width=1+.065f*swing*(1-s.discMix);
    Shape out=s;
    Point u={cs*width,sn*width},v={-sn/width,cs/width};
    out.center=u*s.center.x+v*s.center.y;
    Point span={std::abs(u.x)*s.extent.x+std::abs(v.x)*s.extent.y,
                std::abs(u.y)*s.extent.x+std::abs(v.y)*s.extent.y};
    out.extent=mix(span,s.extent,s.discMix);
    // A rotated tail or fingertip can extend past the original sprite.
    int pad=int(std::ceil(4*s.scale))+2;
    out.x=int(std::floor(out.center.x-span.x*.5f))-pad;
    out.y=int(std::floor(out.center.y-span.y*.5f))-pad;
    out.w=int(std::ceil(out.center.x+span.x*.5f))+pad+1-out.x;
    out.h=int(std::ceil(out.center.y+span.y*.5f))+pad+1-out.y;
    out.grid.resize(out.w*out.h);
    float crisp=ease(std::abs(swing)*8);
    for(int j=0;j<out.h;++j) for(int i=0;i<out.w;++i) {
        int x=out.x+i,y=out.y+j;
        Point p={v.y*x-v.x*y,u.x*y-u.y*x};
        Cell& c=out.grid[j*out.w+i];
        c=s.sample(p);
        Pixel native=samplePixel(s,p);
        // Preserve enclosed artwork, shadows and the exact contact pixel.
        if(s.preserveFace || (!x && !y) || c.outer<=-1.5f) c.pixel=native;
        else c.pixel=blend(native,paint(s.color,c.ink,c.outer,c.accent),crisp*ease(c.outer+1.5f));
    }
    return out;
}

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
    static bool same(const Shape& a,const Shape& b) {
        return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h && a.textMix==b.textMix &&
               std::equal(a.grid.begin(),a.grid.end(),b.grid.begin(),
                          [](Cell l,Cell r){return l.pixel==r.pixel;});
    }
public:
    bool active(double now) const { return duration>0 && now<since+duration; }
    void finish() { duration=0; }
    // Retain the current pose, even when a flick speeds up the morph.
    void hurry(double now) {
        if(!active(now) || duration<=52) return;
        since=now-(now-since)*52/duration;
        duration=52;
    }
    const Shape& at(double now) {
        if(!active(now)) return goal;
        frame=morph(start,goal,ease((now-since)/duration));
        return frame;
    }
    // The desktop under the pointer may have changed while the overview
    // owned the cursor. Resume from the actual last shape of the transition.
    void resumeFrom(const Shape& shown,double now,double ms) {
        if(!goal.styled || !shown.styled) return;
        Shape target=std::move(goal);
        goal=shown;
        finish();
        set(std::move(target),now,ms);
    }
    void set(Shape next, double now, double ms) {
        // An animated native spinner has many frames of the same cursor.
        // Preserve those frames and never continually restart the tween.
        bool animated=next.name=="watch" || next.name=="wait" ||
                      next.name=="progress" || next.name=="left_ptr_watch";
        if(goal.styled && next.styled && !animated && ms>0) {
            if(same(next,goal)) return;
            if(active(now) && same(next,start)) {
                // Retrace the same two distance fields when crossing back.
                // Repeatedly resampling an intermediate glyph erodes thin stems.
                std::swap(start,goal);
                since=now-(duration-(now-since));
                return;
            }
            start=at(now); // retarget from the displayed geometry, even mid-morph
            duration=ms;
        } else duration=0;
        goal=std::move(next);
        since=now;
    }
};

class History {
public:
    struct Sample { Point p; double t; };
private:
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
    // Motion history is supplemental. Validate each batch against the
    // two live pointer queries before it can bend a trail or reset a stroke.
    void pushFrame(Point current,double now,const std::vector<Sample>& reports) {
        if(!reports.empty() && !samples.empty() && now-observed<=180) {
            Point start=samples.back().p;
            // Allow real corners between queries, with extra room if a
            // frame was delayed. A long straight flick has no speed limit.
            float slack=std::clamp(float(now-observed)*4,24.f,96.f);
            auto within=[slack](float p,float a,float b) {
                return p>=std::min(a,b)-slack && p<=std::max(a,b)+slack;
            };
            for(auto sample:reports) {
                if(sample.t<observed || sample.t>now) continue;
                if(!within(sample.p.x,start.x,current.x) ||
                   !within(sample.p.y,start.y,current.y)) continue;
                push(sample.p,sample.t);
            }
        }
        push(current,now);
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
    // Measure speed over a fixed interval, independent of the tail slider.
    // Arc length keeps the nose round through a fast turn or reversal.
    float roundness(double now,double ms) const {
        if(!active(now,ms)) return 0;
        constexpr double window=32;
        double last=samples.back().t, grace=std::min(8.,ms*.2), duration=std::min(ms,40.);
        float release=ease((duration-(now-last))/(duration-grace));
        if(!release) return 0;
        float travel=0;
        for(size_t i=samples.size()-1;i>0;--i) {
            const auto& a=samples[i];
            const auto& b=samples[i-1];
            double span=a.t-b.t;
            float part=span>0 ? unit((a.t-last+window)/span) : 1;
            travel+=(a.p-b.p).length()*part;
            if(b.t<=last-window) break;
        }
        constexpr float start=.28f, full=1.5f; // px/ms
        return release*ease((travel/float(window)-start)/(full-start));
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
    std::vector<Point> trailPath(double now, double ms, float scale, bool anchorLatest=true) const {
        if(!active(now,ms)) return {};
        // Retract the last stroke by distance, independent of whether its
        // motion arrived in one report or was spread over the full window.
        double last=samples.back().t;
        // Anchor both transitioning styles to the same report. Otherwise
        // the white layer shortens between reports while the solid one holds.
        auto points=path(anchorLatest ? last : now,ms);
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

// The solid and white trails can have different lifetimes, lengths and
// clipping rules. Sample both from the same history during a transition.
struct Trails {
    std::vector<Point> solid,white;
    float whiteMix=0,roundness=0;
    bool active() const { return !solid.empty() || !white.empty(); }

    static Trails desktop(const Shape& head,const History& history,double now,
                          float solidAmount,double solidMs,double whiteMs) {
        Trails t;
        t.whiteMix=1-solidAmount*(1-head.textMix);
        if(head.trailOpacity>0) {
            if(t.whiteMix<1) t.solid=history.trailPath(now,solidMs,head.scale);
            if(!t.solid.empty())
                t.roundness=history.roundness(now,solidMs)*(1-t.whiteMix)*head.trailOpacity;
            if(t.whiteMix>0) {
                if(t.whiteMix<1 && whiteMs==solidMs) t.white=t.solid;
                else t.white=history.trailPath(now,whiteMs,head.scale);
            }
        }
        return t;
    }
};

// Round the leading edge first. Use a short tangent from the same path as
// the sweep, so individual mouse reports cannot turn the nose independently.
inline Shape roundedHead(const Shape& s,const Trails& trails) {
    Point front;
    float reach=10*s.scale, remaining=reach;
    for(size_t i=1;i<trails.solid.size() && remaining>0;++i) {
        Point delta=trails.solid[i-1]-trails.solid[i];
        float d=delta.length();
        if(d>0) front=front+delta*std::min(1.f,remaining/d);
        remaining-=d;
    }
    float t=trails.roundness*ease((reach-remaining)/(6*s.scale));
    if(t<=0) return s;
    front=front*(1/std::max(reach,front.length()));
    float radius=.435f*std::max(s.extent.x,s.extent.y);
    float stroke=1.82f*s.scale;
    Shape out=s;
    out.discMix=ease((t-.6f)/.4f);
    out.extent=mix(s.extent,Point{2*radius,2*radius},t);
    int pad=int(std::ceil(radius))+2;
    out.x=std::min(s.x,int(std::floor(s.center.x))-pad);
    out.y=std::min(s.y,int(std::floor(s.center.y))-pad);
    out.w=std::max(s.x+s.w,int(std::ceil(s.center.x))+pad+1)-out.x;
    out.h=std::max(s.y+s.h,int(std::ceil(s.center.y))+pad+1)-out.y;
    out.grid.resize(out.w*out.h);
    for(int j=0;j<out.h;++j) for(int i=0;i<out.w;++i) {
        int x=i+out.x,y=j+out.y;
        Point p={x-s.center.x,y-s.center.y};
        float edge=radius-p.length();
        Cell& c=out.grid[j*out.w+i];
        if(t==1 && !s.preserveFace) {
            c={paint(s.color,edge-stroke,edge),edge-stroke,edge};
            continue;
        }
        float bias=2*ease(.5f+.65f*p.dot(front)/radius)-1;
        float weight=t+t*(1-t)*bias;
        const Cell& src=s.at(x,y);
        // Retain the white interior and marks of a magnifying glass.
        float ink=s.preserveFace ? std::min(src.ink,edge-stroke) : edge-stroke;
        c.outer=mix(src.outer,edge,weight);
        c.ink=mix(src.ink,ink,weight);
        c.accent=src.accent*(1-weight);
        if(s.preserveFace && (src.pixel>>24)==255 && edge>=stroke+.5f)
            c.pixel=src.pixel;
        else
            c.pixel=blend(src.pixel,paint(s.color,c.ink,c.outer,c.accent),ease(weight*4));
    }
    return out;
}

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
    std::vector<Pixel> solidTile;
    // A diagonal stroke can cover only a small fraction of its bounding
    // box. Keep the upload rectangle intact but composite touched rows only.
    struct Span {
        int begin=side,end=0;
        void include(int l,int r) { begin=std::min(begin,l); end=std::max(end,r); }
    };
    std::array<Span,side> touched;
    void touch(const Bounds& b) {
        for(int y=b.y0;y<b.y1;++y) touched[y].include(b.x0,b.x1);
    }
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
        float amount=ease((length/s.scale-12)/26)*(1-s.discMix);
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
        touch(rect);
        // Evaluate a row at a time so independent distances can use SIMD.
        // Preserve the original dot product and plane order for each pixel.
        std::array<float,side> distances;
        for(int y=rect.y0;y<rect.y1;++y) {
            std::fill_n(distances.data()+rect.x0,rect.width(),1000.f);
            for(const auto& plane:planes) {
                float vertical=plane.p.y*(y-center.y);
                for(int x=rect.x0;x<rect.x1;++x) {
                    float d=plane.distance-(plane.p.x*(x-center.x)+vertical);
                    distances[x]=std::min(distances[x],d);
                }
            }
            for(int x=rect.x0;x<rect.x1;++x) {
                float& ink=field[y*side+x];
                float d=distances[x];
                if(ink>=.5f || d<=-stroke-.5f) continue;
                float base=std::max(ink,s.at(x-origin,y-origin).ink);
                if(d>base) ink=mix(base,d,amount);
            }
        }
    }

    // The rescaled stamps only use ink. Pack that channel once, with two
    // outside samples on each side so a bilinear lookup can miss entirely.
    std::vector<float> inkPlane;
    struct Column { int index; float u,dx,limit; };
    std::array<Column,side> columns;
    void prepareInk(const Shape& s) {
        const int stride=s.w+4;
        inkPlane.assign(stride*(s.h+4),Cell{}.ink);
        for(int y=0;y<s.h;++y) for(int x=0;x<s.w;++x)
            inkPlane[(y+2)*stride+x+2]=s.grid[y*s.w+x].ink;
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
        if(s.discMix>0) {
            roundness=mix(roundness,1.f,s.discMix);
            radius=mix(radius,root.radius*nativeSize,(1-shapeMix)*s.discMix);
            inset*=1-s.discMix;
        }
        Point shift=root.shift*roundness;
        Point center=Point{origin,origin}+offset+s.center+shift;
        float margin=stroke+1;
        float w=(roundness<1 ? std::max(radius,s.extent.x*.5f+std::abs(shift.x)) : radius)+margin;
        float h=(roundness<1 ? std::max(radius,s.extent.y*.5f+std::abs(shift.y)) : radius)+margin;
        Bounds rect;
        rect.include(std::floor(center.x-w),std::floor(center.y-h),
                     std::ceil(center.x+w)+1,std::ceil(center.y+h)+1);
        box.include(rect.x0,rect.y0,rect.x1,rect.y1);
        touch(rect);
        if(roundness==1) {
            // Most long strokes consist entirely of circular sections.
            for(int y=rect.y0;y<rect.y1;++y) {
                float dy=y-center.y;
                float* row=field.data()+y*side;
                for(int x=rect.x0;x<rect.x1;++x) {
                    float dx=x-center.x;
                    float d=radius-std::sqrt(dx*dx+dy*dy);
                    row[x]=row[x]>=.5f ? row[x] : std::max(row[x],d-inset);
                }
            }
            return;
        }
        const float invSize=1/nativeSize;
        const int stride=s.w+4;
        for(int x=rect.x0;x<rect.x1;++x) {
            float dx=x-center.x, local=shift.x+dx;
            float px=s.center.x+local*invSize;
            int i=std::floor(px);
            columns[x]={std::clamp(i-s.x+2,0,s.w+2),px-i,dx,
                        s.extent.x*.5f*nativeSize-std::abs(local)};
        }
        for(int y=rect.y0;y<rect.y1;++y) {
            float dy=y-center.y, local=shift.y+dy;
            float py=s.center.y+local*invSize;
            int j=std::floor(py);
            float v=py-j,limit=s.extent.y*.5f*nativeSize-std::abs(local);
            auto row=inkPlane.data()+std::clamp(j-s.y+2,0,s.h+2)*stride;
            for(int x=rect.x0;x<rect.x1;++x) {
                float& ink=field[y*side+x];
                if(ink>=.5f) continue;
                auto c=columns[x];
                auto p=row+c.index;
                float native=mix(mix(p[0],p[1],c.u),mix(p[stride],p[stride+1],c.u),v)*nativeSize;
                // Beyond the source grid its constant outside value is
                // unreliable after scaling. Bound it by the scaled glyph.
                native=std::min({native,c.limit,limit});
                float d=native;
                if(roundness>0) d=mix(native,radius-std::sqrt(c.dx*c.dx+dy*dy),roundness);
                ink=std::max(ink,d-inset);
            }
        }
    }

    // A translated stamp has the same fractional offset at every pixel.
    // Pack only the outer distance plane once per frame, then interpolate
    // contiguous rows instead of sampling three shape channels per pixel.
    std::vector<float> contour;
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
            for(int row=std::max(0,j-1);row<=j;++row) spans[row].include(i-1,i+1);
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
            touched[y].include(start,start+count);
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
        if(!solid && !s.eyeTrail) prepareFringe(s);
        return length;
    }

    // Sweep two soft masks along the same curve, starting inside the
    // stretched eye. A maximum keeps overlapping samples and bends smooth.
    float eyeSweep(const Shape& s,float length,Bounds& box,int tx,int ty) {
        float scale=s.scale;
        int steps=int(curve.size())-1;
        // Anchor just inside the rear edge, biased toward the latest turn.
        Point tangent=curve[std::min(steps,int(std::ceil(12*scale*steps/length)))];
        Point anchor=s.center+s.eyeLag+tangent*(8*scale/std::max(12*scale,tangent.length()));
        Point root=Point{float(origin-tx),float(origin-ty)}+anchor;
        int stride=std::max(1,int(2.2f*scale*steps/length));
        for(int j=0;j<steps;j+=stride) {
            float t=float(j)/steps;
            float opacity=1-ease((t-.1f)/.9f);
            float radius=(10.f-8.f*ease(t))*scale;
            float feather=.95f+(.35f+1.45f*t)*scale;
            Point p=root+curve[j];
            float r=radius+std::max(feather,eyeShadowReach*scale);
            float inv=.5f/feather;
            Bounds b;
            b.include(std::floor(p.x-r),std::floor(p.y-r),std::ceil(p.x+r)+1,std::ceil(p.y+r)+1);
            if(!b.width() || !b.height()) continue;
            box.include(b.x0,b.y0,b.x1,b.y1);
            touch(b);
            // The two masks both reach zero at r. Evaluate contiguous rows
            // together, letting max discard samples under an earlier stamp.
            for(int y=b.y0;y<b.y1;++y) {
                float dy=y-p.y;
                Pixel* alphaRow=pixels.data()+y*side;
                float* whiteRow=field.data()+y*side;
                for(int x=b.x0;x<b.x1;++x) {
                    float dx=x-p.x;
                    float distance=std::sqrt(dx*dx+dy*dy);
                    float d=radius-distance;
                    float white=opacity*ease(.5f+d*inv);
                    float alpha=white+(opacity-white)*.6f*eyeShadow(d,-dy/std::max(.01f,distance),scale);
                    alphaRow[x]=std::max(alphaRow[x],Pixel(int(255*alpha+.5f)));
                    whiteRow[x]=std::max(whiteRow[x],white);
                }
            }
        }
        return s.eyeTrail*.85f*ease(length/(18*scale));
    }

    float sweep(const Shape& s,float length,float stroke,Bounds& box,bool solid,int tx,int ty) {
        int steps=int(curve.size())-1;
        if(!solid && s.eyeTrail) return eyeSweep(s,length,box,tx,ty);
        if(!solid) {
            for(int i=1;i<=steps;++i)
                fringe(s,curve[i]-Point{float(tx),float(ty)},1-ease(float(i)/steps),box);
            return .82f*ease(length/(5*s.scale));
        }
        // A disc is its own cross section. Sweep the exact arc straight
        // from the centre without a polygonal join or a resampled outline.
        Section root{{},s.extent.x*.5f-stroke};
        if(s.discMix<1) {
            Section fitted=shoulder(s,stroke);
            root={fitted.shift*(1-s.discMix),mix(fitted.radius,root.radius,s.discMix)};
            prepareInk(s);
        }
        for(int i=1;;) {
            float d=length*(float(i)/steps);
            stamp(s,root,curve[i],d,length,stroke,box);
            if(i==steps) break;
            // Adjacent full circular sections overlap almost completely.
            // Keep native spacing at the join, on thin shapes and at the cap.
            bool wide=length>=44*s.scale && d>14*s.scale && root.radius>=7 && i<.72f*steps;
            i=std::min(steps,i+(wide ? 2 : 1));
        }
        if(s.discMix<1) join(s,root,stroke,length,box);
        return ease(length/(6*s.scale));
    }
    Bounds tile(const Shape& s,float length,bool solid,int tx,int ty) {
        for(int y=previous.y0;y<previous.y1;++y) {
            // All writes, including the transition blend, stay inside these spans.
            auto& row=touched[y];
            if(row.begin>=row.end) continue;
            std::fill_n(field.data()+y*side+row.begin,row.end-row.begin,-1000.f);
            std::fill_n(pixels.data()+y*side+row.begin,row.end-row.begin,0);
            row={};
        }
        Bounds box;
        if(tx==0 && ty==0) box.include(origin+s.x,origin+s.y,origin+s.x+s.w,origin+s.y+s.h);
        touch(box);
        if(length==0) {
            // No trail: copy the premultiplied face without compositing.
            for(int y=box.y0;box.width() && y<box.y1;++y) {
                const Cell* row=&s.grid[(y-origin-s.y)*s.w+box.x0-origin-s.x];
                for(int x=box.x0;x<box.x1;++x)
                    pixels[y*side+x]=row[x-box.x0].pixel;
            }
            previous=box;
            return box;
        }
        float stroke=1.82f*s.scale;
        float strength=s.trailOpacity*sweep(s,length,stroke,box,solid,tx,ty);
        for(int y=box.y0;y<box.y1;++y) for(int x=touched[y].begin;x<touched[y].end;++x) {
            int i=y*side+x;
            const Cell& c=s.at(x-origin+tx,y-origin+ty);
            float d=field[i];
            if(d<=-1000 && !c.pixel) continue;
            if(!solid && s.eyeTrail) {
                float weight=(255-(c.pixel>>24))*strength;
                Pixel alpha=Pixel(pixels[i]*(weight/255)+.5f);
                Pixel white=std::min(alpha,Pixel(unit(d)*weight+.5f));
                pixels[i]=c.pixel+(alpha<<24)+white*0x010101u;
            } else if(!solid) {
                // Premultiplied source-over with the untouched cursor on top.
                Pixel white=Pixel((255-(c.pixel>>24))*strength*unit(d)+.5f);
                pixels[i]=c.pixel+white*0x01010101u;
            } else if(d < -stroke-.5f) {
                pixels[i]=c.pixel;
            } else if(s.preserveFace) {
                // Composite the solid trail behind the premultiplied glyph.
                Pixel tail=paint(s.color,d,d+stroke);
                pixels[i]=c.pixel+blend(0,tail,strength*(255-(c.pixel>>24))/255.f);
            } else if(c.ink>=d && c.outer>=d+stroke) {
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

    // The staging pixmap is cleared before upload. For large diagonal
    // trails omit transparent margins, keeping small uploads in one request.
    template<class Upload>
    void uploadBands(Bounds box,Upload upload) const {
        constexpr int rows=32;
        if(box.width()*box.height()<=16384 || box.height()<=rows) {
            upload(box);
            return;
        }
        for(int top=box.y0;top<box.y1;top+=rows) {
            Bounds band;
            for(int y=top;y<std::min(top+rows,box.y1);++y) {
                auto span=touched[y];
                if(span.begin<span.end) band.include(span.begin,y,span.end,y+1);
            }
            if(band.width()) upload(band);
        }
    }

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

    template<class Upload>
    void renderTrails(const Shape& s,const Trails& t,Upload upload) {
        if(t.whiteMix>=1) return render(s,t.white,false,upload);
        if(t.whiteMix<=0 || !t.active()) return render(s,t.solid,true,upload);

        // Save just the solid footprint. The white sweep may span several
        // tiles; composite each once, including any longer solid-only tip.
        Bounds saved=draw(s,t.solid,true);
        const auto solidRows=touched;
        solidTile.clear();
        for(int y=saved.y0;y<saved.y1;++y) {
            auto row=solidRows[y];
            if(row.begin>=row.end) continue;
            auto start=pixels.begin()+y*side;
            solidTile.insert(solidTile.end(),start+row.begin,start+row.end);
        }
        // Blend pairs of premultiplied channels together. The weights
        // sum to 256, so channel sums including rounding fit in 16 bits.
        unsigned w=std::lround(t.whiteMix*256);
        auto pair=[w](Pixel a,Pixel b) {
            return ((a&0xff00ff)*(256-w)+(b&0xff00ff)*w+0x800080)&0xff00ff00;
        };
        render(s,t.white,false,[&](Bounds box,int tx,int ty) {
            bool centre=tx==0 && ty==0;
            if(centre) box.include(saved.x0,saved.y0,saved.x1,saved.y1);
            size_t offset=0;
            for(int y=box.y0;y<box.y1;++y) {
                Span solid=centre ? solidRows[y] : Span{};
                auto& row=touched[y];
                row.include(solid.begin,solid.end);
                for(int x=row.begin;x<row.end;++x) {
                    Pixel a=x>=solid.begin && x<solid.end ? solidTile[offset++] : 0;
                    Pixel& b=pixels[y*side+x];
                    if(a!=b) b=(pair(a,b)>>8)|pair(a>>8,b>>8);
                }
            }
            previous=box;
            upload(box,tx,ty);
        });
    }

    Bounds draw(const Shape& s,const std::vector<Point>& points,bool solid=true) {
        float length=s.styled && points.size()>1 ? prepareCurve(s,points,solid) : 0;
        return tile(s,length,solid,0,0);
    }
};
} // namespace trail
