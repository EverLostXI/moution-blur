#include "effect.hpp"
#include <X11/Xcursor/Xcursor.h>
#include <cassert>
#include <cstdio>

using namespace trail;
static Shape load(const char* name,int size=31,bool styled=true) {
    XcursorImage* image=XcursorLibraryLoadImage(name,"Bibata-Modern-Classic",size);
    assert(image);
    Shape s=Shape::read(image->pixels,image->width,image->height,
                        image->xhot,image->yhot,name);
    XcursorImageDestroy(image);
    assert(s.visible && s.styled==styled);
    return s;
}

static void test() {
    Shape arrow=load("left_ptr"), text=load("xterm"), edge=load("top_side");
    Transition animation;
    animation.set(arrow,0,120);
    animation.set(text,10,120);
    assert(animation.active(10));
    Shape mid=animation.at(70);
    assert(mid.center.x!=arrow.center.x && mid.center.x!=text.center.x);
    animation.set(edge,70,120);
    Shape restart=animation.at(70);
    assert(restart.grid.size()==mid.grid.size());
    for(size_t i=0;i<mid.grid.size();i++) assert(mid.grid[i].pixel==restart.grid[i].pixel);
    assert(!animation.active(190));
    assert(animation.at(190).name=="top_side");

    Renderer renderer;
    auto at=[&](int dx,int dy) { return renderer.pixels[(origin+dy)*side+origin+dx]; };
    History history;
    for(int i=0;i<=10;++i) history.push({float(i*10),0},i*8);
    renderer.draw(arrow,history.path(80,80));
    int y=std::lround(arrow.center.y), x=std::lround(arrow.center.x);
    int tip=0;
    for(int i=-origin;i<x;++i) if(at(i,y)>>24) {tip=i;break;}
    assert(tip<x-65 && tip>x-110);
    for(int i=tip+2;i<=x;++i) {
        assert((at(i,y)>>24)==255);
        if(i>=tip+4) assert((at(i,y)&255)<30); // no white seam
    }
    auto thickness=[&](int dx) {
        int n=0;
        for(int i=-origin;i<origin;++i) n+=(at(dx,i)>>24)>=128;
        return n;
    };
    // Horizontal travel sweeps the full height, vertical travel the full
    // width. Allow one pixel of rounding at an antialiased extremity.
    assert(std::abs(thickness(-8)-arrow.extent.y)<=1);
    assert(thickness(x-20)>thickness(x-60));
    assert(thickness(x-60)>=6 && thickness(tip+3)>=5);
    renderer.draw(arrow,{{},{0,-100}});
    int width=0;
    for(int i=-origin;i<origin;++i) width+=(at(i,-6)>>24)>=128;
    assert(std::abs(width-arrow.extent.x)<=1);
    renderer.draw(text,{{},{-100,0}});
    assert(std::abs(thickness(-12)-text.extent.y)<=1);
    for(int i=-8;i<=8;++i) assert(at(-20,i)==0xff000000);
    renderer.draw(arrow,history.path(132,80));
    assert(at(x-50,y)==0 && at(x-20,y)>>24);
    renderer.draw(arrow,history.path(160,80));
    for(int j=-origin;j<origin;++j) for(int i=-origin;i<origin;++i)
        assert(at(i,j)==arrow.at(i,j).pixel);
    history.push({501,501},170);
    assert(history.path(170,80).empty());
    assert(history.path(170,0).empty());
    History turn;
    turn.push({0,0},0);
    turn.push({56,0},10);
    turn.push({56,48},20);
    turn.push({55,48},21);
    turn.push({56,48},22);
    auto path=turn.path(22,44);
    assert(path.size()==5);
    assert(path[1].x==-1 && path[2].x==0); // one-pixel reversal
    assert(path[3].x==0 && path[3].y==-48);
    assert(path[4].x==-56 && path[4].y==-48);
    renderer.draw(arrow,path);
    assert(at(x,y-48)==0xff000000);
    assert(at(x-56,y-48)==0xff000000); // cap at actual first sample
    assert(!at(x-25,y-24)); // never cut diagonally across a corner
    renderer.draw(arrow,{{},{-110,0},{-110,94},{0,94}});
    assert(at(x,y+94)==0xff000000 && !at(x-55,y+47));
    auto clipped=turn.path(49,44);
    assert(clipped.back().x==-28 && clipped.back().y==-48);
    assert(turn.path(66,44).empty());
    turn.push({56,48},400);
    turn.push({56,48},420);
    turn.push({72,48},424);
    auto resumed=turn.path(424,44);
    assert(resumed.size()==2 && resumed.back().x==-16);
    Pixel blank=0;
    assert(!Shape::read(&blank,1,1,0,0).visible);
    assert(!Shape::read(&blank,maxSprite+1,1,0,0).styled);
    auto spinner=load("watch",31,false);
    animation.set(spinner,200,120);
    assert(!animation.active(200));
    auto corner=load("bottom_right_corner");
    renderer.draw(corner,{{},{0,16},{24,24}});
    int black=0;
    for(int j=-8;j<4;++j) for(int i=-8;i<4;++i)
        black+=at(i,j)==0xff000000;
    assert(black>0);
    for(int size : {22,32,48,96}) {
        for(auto name : {"xterm","hand2","top_side","bottom_right_corner","sb_h_double_arrow"}) {
            Shape goal=load(name,size);
            for(int i=1;i<=10;++i) {
                Shape s=morph(arrow,goal,i*.1f);
                Bounds box=renderer.draw(s,{{},{-15,38},{-140,90},{-155,160}});
                assert(box.width()>0 && box.height()>0);
                for(Pixel p : renderer.pixels)
                    assert(std::max({p&255,(p>>8)&255,(p>>16)&255}) <= p>>24);
            }
        }
    }
}
int main() { test(); puts("MouseTrail tests passed"); return 0; }
