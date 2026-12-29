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
    for(int size : {22,31,48,96}) {
        assert(load("xterm",size).textCursor);
        for(auto name : {"xterm","sb_v_double_arrow","left_ptr","hand2","top_side"}) {
            auto glyph=load(name,size);
            glyph.name.clear();
            assert(glyph.isTextCursor()==(std::string(name)=="xterm"));
        }
    }
    Transition cursor;
    cursor.set(arrow,0,120);
    assert(!cursor.whiteOnly(0));
    cursor.set(text,10,120);
    assert(cursor.whiteOnly(10) && cursor.whiteOnly(70) && cursor.whiteOnly(150));
    cursor.set(arrow,160,120);
    assert(cursor.whiteOnly(160) && !cursor.whiteOnly(280));
    Click click;
    click.button(4,true,0);
    assert(!click.active(0));
    click.button(1,true,0);
    click.button(1,false,5);
    assert(click.at(30).light>click.at(30).press);
    assert(click.at(48).press==1 && click.at(100).press<1);
    auto bounce=click.at(136);
    assert(std::abs(pressedShape(arrow,bounce).scale-1.035f*arrow.scale)<.001f);
    assert(click.at(120).press>bounce.press && click.at(156).press>bounce.press);
    assert(click.at(156).press<0 && click.at(156).light==0);
    assert(!click.at(232).visible() && !click.active(232));
    click.button(1,true,400);
    click.button(1,false,448);
    auto before=click.at(460);
    click.button(1,true,460);
    assert(click.at(460).press==before.press);
    assert(click.at(486).press<before.press && click.at(534).press>1);
    assert(click.at(900).press==click.at(534).press && !click.active(900));
    assert(click.at(900).light>0 && click.at(900).light<click.at(534).light);
    click.button(1,false,900);
    assert(!click.at(1100).visible());
    auto small=pressedShape(arrow,{1,1});
    assert(std::abs(small.extent.x-.86f*arrow.extent.x)<.001f);
    assert(small.color.r==mix(arrow.color.r,255.f,.40f));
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
    // Slow movement must preserve the source image, including its antialiasing.
    History slow;
    for(int i=0;i<=20;++i) slow.push({float(i),0},i*8);
    auto shortPath=slow.trailPath(160,44,arrow.scale);
    assert(shortPath.empty());
    renderer.draw(arrow,shortPath);
    for(int j=-origin;j<origin;++j) for(int i=-origin;i<origin;++i)
        assert(at(i,j)==arrow.at(i,j).pixel);

    History flick;
    flick.push({0,0},0);
    flick.push({280,0},8);
    auto fast=flick.trailPath(8,44,arrow.scale);
    assert(fast.size()==2 && fast.back().x==-280);
    renderer.draw(arrow,fast);
    for(int i=-280;i<=0;++i)
        assert(at(i+std::lround(arrow.center.x),std::lround(arrow.center.y))==0xff000000);
    // Even a one-report flick should retract smoothly instead of dropping
    // its entire length as the report expires.
    assert(flick.trailPath(16,44,arrow.scale).back().x==-280);
    assert(std::abs(flick.trailPath(34,44,arrow.scale).back().x+140)<.01f);
    for(int i=17;i<52;++i) {
        auto before=flick.trailPath(i-1,44,arrow.scale);
        auto after=flick.trailPath(i,44,arrow.scale);
        float step=after.back().x-before.back().x;
        assert(step>0 && step<12);
    }
    // Switching off solid fill must immediately clear any previous black
    // stroke. Only translucent white may be added behind the source glyph.
    auto glow=flick.trailPath(8,44,arrow.scale,false);
    assert(glow.size()==2 && glow.back().length()==280);
    renderer.draw(arrow,glow,false);
    int whites=0;
    for(int j=-origin;j<origin;++j) for(int i=-origin;i<origin;++i) {
        Pixel source=arrow.at(i,j).pixel, result=at(i,j);
        assert((result>>24)>=(source>>24));
        Pixel added=(result>>24)-(source>>24);
        assert(result==source+added*0x01010101u);
        if(!source && added) {
            assert(added<255);
            ++whites;
        }
    }
    assert(whites>0);
    int midY=std::lround(arrow.center.y);
    assert((at(-30,midY)>>24)>(at(-150,midY)>>24));
    assert(at(-40,midY)>0);
    History steady, faster;
    for(int i=0;i<=10;++i) {
        steady.push({float(i*64),0},i*8);
        faster.push({float(i*128),0},i*8);
    }
    assert(steady.trailPath(80,40,1,false).back().x==-320);
    assert(steady.trailPath(80,80,1,false).back().x==-640);
    assert(faster.trailPath(80,40,1,false).back().x==-640);
    assert(steady.trailPath(88,40,1,false).back().x==-256);
    assert(steady.trailPath(80,0,1,false).empty());
    // Crossing the backing image boundary should not reset or cut the fade.
    auto longPath=faster.trailPath(80,80,1,false);
    std::vector<int> alpha(1280);
    renderer.render(arrow,longPath,false,[&](Bounds box,int tx,int ty) {
        for(int i=box.x0;i<box.x1;++i) {
            int distance=origin-i-tx;
            if(distance>=0 && distance<1280)
                alpha[distance]=at(i-origin,midY-ty)>>24;
        }
    });
    for(int i=30;i<1210;++i) {
        assert(alpha[i]>0);
        assert(alpha[i]<=alpha[i-1]+1);
    }
    assert(alpha[40]>alpha[390] && alpha[390]>alpha[1100]);
    renderer.draw(arrow,fast);
    assert(at(-40,midY)==0xff000000);
    renderer.draw(arrow,flick.trailPath(52,44,arrow.scale,false),false);
    for(int j=-origin;j<origin;++j) for(int i=-origin;i<origin;++i)
        assert(at(i,j)==arrow.at(i,j).pixel);
    assert(flick.trailPath(52,44,arrow.scale).empty());
    assert(flick.trailPath(8,0,arrow.scale).empty());
    assert(!slow.fast(160) && flick.fast(8) && !flick.fast(29));

    // Cross controls faster than a morph completes, with maximum white
    // trail length. The complete new head must survive every redraw.
    Transition crossing;
    crossing.set(arrow,0,130);
    History rapid;
    rapid.push({},0);
    for(int i=1;i<=16;++i) {
        double now=i*12;
        const Shape& target=i%2 ? text : arrow;
        rapid.push({float(i%2*310),float((i*53)%130)},now);
        crossing.set(target,now,130);
        assert(rapid.fast(now));
        crossing.finish();
        assert(!crossing.active(now+1));
        auto p=rapid.trailPath(now,50,target.scale,false);
        renderer.draw(crossing.at(now),p,false);
        for(int j=0;j<target.h;++j) for(int k=0;k<target.w;++k) {
            Pixel source=target.grid[j*target.w+k].pixel;
            if((source>>24)==255) assert(at(k+target.x,j+target.y)==source);
        }
    }

    History accelerating;
    float previous=0;
    for(int i=1;i<=40;++i) {
        accelerating.clear();
        accelerating.push({},0);
        accelerating.push({float(i),0},44);
        auto p=accelerating.trailPath(44,44,1);
        float length=p.empty()?0:p.back().length();
        assert(length>=previous && length<=i && length-previous<3);
        previous=length;
    }
    assert(previous==40);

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
    // A short stroke towards the arrow tip should stay pointed. Check
    // both slow input and a fast movement with an 8 ms history window.
    for(int ms : {44,8}) {
        History shortStroke;
        shortStroke.push({ms==44 ? 22.f : 12.f,0},0);
        shortStroke.push({},ms);
        auto points=shortStroke.trailPath(ms,ms,arrow.scale);
        assert(points.size()==2 && points.back().x>9 && points.back().x<=12);
        renderer.draw(arrow,points);
        int nearTip=thickness(x+15);
        assert(nearTip>0 && nearTip<arrow.extent.y*.65f);
    }
    // Pixel-scale wobble should barely change the stroke's centerline.
    auto centerY=[&](int dx) {
        float weight=0,sum=0;
        for(int j=-origin;j<origin;++j) {
            float alpha=at(dx,j)>>24;
            sum+=alpha*j;
            weight+=alpha;
        }
        return sum/weight;
    };
    std::vector<Point> jitter{{}};
    for(int i=1;i<=40;++i) jitter.push_back({float(-4*i),i%2 ? 1.f : -1.f});
    renderer.draw(arrow,jitter);
    for(int i=25;i<135;++i)
        assert(std::abs(centerY(x-i)-arrow.center.y)<.25f);
    // The shoulder should stay level at the join, then narrow continuously.
    renderer.draw(arrow,{{},{100,0}});
    auto coverage=[&](int dx) {
        float total=0;
        for(int j=-origin;j<origin;++j) total+=float(at(dx,j)>>24)/255;
        return total;
    };
    for(int i=0;i<=29;++i)
        assert(std::abs(coverage(x+i)-coverage(x+25))<.6f);
    for(int i=31;i<=100;++i)
        assert(coverage(x+i)<=coverage(x+i-1)+.15f);
    renderer.draw(arrow,history.path(80,80));
    // Horizontal travel sweeps the full height, vertical travel the full
    // width. Allow one pixel of rounding at an antialiased extremity.
    assert(std::abs(thickness(-8)-arrow.extent.y)<=1);
    assert(std::abs(thickness(x-32)-arrow.extent.y)<=1);
    assert(thickness(x-50)>=.9f*arrow.extent.y);
    assert(thickness(x-20)>thickness(x-60));
    assert(thickness(x-60)>=6 && thickness(tip+3)>=5);
    renderer.draw(arrow,{{},{0,-100}});
    int width=0;
    for(int i=-origin;i<origin;++i) width+=(at(i,-6)>>24)>=128;
    assert(std::abs(width-arrow.extent.x)<=1);
    width=0;
    for(int i=-origin;i<origin;++i) width+=(at(i,y-50)>>24)>=128;
    assert(width>=.9f*arrow.extent.x);
    // Both edges must line up on diagonal strokes, even for an asymmetric arrow.
    for(int sign : {1,-1}) {
        renderer.draw(arrow,{{},{-120,float(sign*120)}});
        int low=side,high=-side,left=side,right=-side;
        for(int i=-100;i<=100;++i) for(int j=-100;j<=100;++j) {
            int normal=i+sign*j, along=i-sign*j;
            if((arrow.at(i,j).pixel>>24)>=128) {
                low=std::min(low,normal);
                high=std::max(high,normal);
            }
            if(along>=-55 && along<=-45 && (at(i,j)>>24)>=128) {
                left=std::min(left,normal);
                right=std::max(right,normal);
            }
        }
        assert(std::abs(left-low)<=2 && std::abs(right-high)<=2);
    }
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
int main() { test(); puts("moution tests passed"); return 0; }
