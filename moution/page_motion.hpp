#pragma once
#include "effect.hpp"

namespace trail {
// Compare fixed screen coordinates. Never compare crops made at different
// pointer positions as that would turn pointer motion into page motion.
struct PagePatch {
    static constexpr int side=416;
    std::vector<uint8_t> gray=std::vector<uint8_t>(side*side);
    int cursorX=0,cursorY=0;
    Point blur;
    // Native little-endian 32 bpp ZPixmap. Use the same integer weights
    // as the XGetPixel fallback, including truncation before comparison.
    void readBGRX(const unsigned char* data,int stride) {
        for(int y=0;y<side;++y) {
            auto row=data+y*stride;
            for(int x=0;x<side;++x)
                gray[y*side+x]=(row[4*x]+2*row[4*x+1]+row[4*x+2])/4;
        }
    }
    bool usable(int x,int y) const {
        return x>=6 && y>=6 && x<side-6 && y<side-6 &&
               (x<cursorX-72+std::min(0.f,blur.x) || x>cursorX+72+std::max(0.f,blur.x) ||
                y<cursorY-72+std::min(0.f,blur.y) || y>cursorY+72+std::max(0.f,blur.y));
    }

    Point displacement(const PagePatch& before,Point direction) const {
        // Vote only with changed, textured patches. Flat backgrounds,
        // fixed toolbars and an isolated blinking caret give no evidence.
        struct Feature { int x,y,i,value; };
        std::vector<Feature> features;
        // The sample grid is row ordered. For any proposed vertical shift,
        // only a contiguous range can still have a full neighbourhood.
        std::array<int,side+1> first{};
        for(int y=7;y<side-6;y+=9) for(int x=7;x<side-6;x+=9) {
            int i=y*side+x;
            if(std::abs(gray[i]-before.gray[i])<12) continue;
            if(!usable(x,y) || !before.usable(x,y)) continue;
            if(std::abs(gray[i]-gray[i+3])+std::abs(gray[i]-gray[i+3*side])>=16)
                features.push_back({x,y,i,gray[i]});
        }
        if(features.size()<8) return {};
        int count=0;
        for(int y=0;y<=side;++y) {
            while(count<int(features.size()) && features[count].y<y) ++count;
            first[y]=count;
        }
        // Only discard scores below the relative threshold. On sparse
        // frames even a score below eight can trigger the 80% early stop.
        int minimum=int(std::ceil(.12f*features.size()));
        int best=0;
        Point result;
        auto check=[&](int dx,int dy) {
            int begin=first[std::max(0,6+dy)],end=first[std::min(side,side-6+dy)];
            int needed=std::max(minimum,best+1);
            if(end-begin<needed) return;
            int votes=0,left=side,top=side,right=0,bottom=0;
            int delta=dy*side+dx;
            for(int index=begin;index<end;++index) {
                if(!(index&31) && votes+end-index<needed) return;
                const auto& f=features[index];
                int x=f.x-dx;
                if(unsigned(x-6)>=side-12) continue;
                int i=f.i,j=i-delta;
                if(std::abs(f.value-before.gray[j])>14) continue;
                if(!before.usable(x,f.y-dy)) continue;
                int error=0;
                for(int k:{3,3*side,-4,-4*side,5*side+5,-5*side-5}) {
                    error+=std::abs(gray[i+k]-before.gray[j+k]);
                    if(error>64) break;
                }
                if(error>64) continue;
                ++votes;
                left=std::min(left,f.x); right=std::max(right,f.x);
                top=std::min(top,f.y); bottom=std::max(bottom,f.y);
            }
            if(votes>best && right-left>=36 && bottom-top>=36) {
                best=votes;
                result={float(dx),float(dy)};
            }
        };
        float major=std::max(std::abs(direction.x),std::abs(direction.y));
        if(!major) return {};
        Point unit=direction*(1/major);
        for(int d=1;d<=280;++d) {
            int dx=std::lround(unit.x*d),dy=std::lround(unit.y*d);
            check(dx,dy);
            if(dx && dy) {
                // Applications frequently lock a diagonal gesture to one axis.
                check(dx>0 ? d : -d,0);
                check(0,dy>0 ? d : -d);
            }
            if(best>.8f*features.size()) break;
        }
        return best>=8 && best>=.12f*features.size() ? result : Point{};
    }
};
}
