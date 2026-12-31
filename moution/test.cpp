#include "page_motion.hpp"
#include "overview_eye.hpp"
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

static void testPupilMotion() {
    // Count landings from actual stationary poses, and measure the time
    // from returning to centre to the first motion of the next scan.
    PupilMotion motion(93),sparse(93);
    PupilPose prev{};
    float deformation=0;
    bool active=false;
    int stop=0,start=0,first=0,looks=0,counts=0,sides=0;
    int fastest=1000,slowest=0,shortest=7000,longest=0;
    for(int ms=0;ms<900000;++ms) {
        auto p=motion.at(ms);
        if(ms%913==0) assert(!p.changed(sparse.at(ms)));
        assert((p.position-prev.position).length()<.05f);
        assert((p.stretch-prev.stretch).length()<.02f);
        deformation=std::max(deformation,p.stretch.length());
        bool centre=!p.position.dot(p.position) && !p.stretch.dot(p.stretch);
        if(!active && !centre) {
            if(stop) {
                int gap=ms-1-stop;
                assert(gap>=3000 && gap<=6000);
                shortest=std::min(shortest,gap);
                longest=std::max(longest,gap);
            }
            active=true;
            start=ms-1;
            first=looks=0;
            sides|=p.position.x<0 ? 1 : 2;
        }
        if(active && centre) {
            assert(looks>=1 && looks<=4);
            counts|=1<<looks;
            active=false;
            stop=ms;
        }
        if(active && p.position.length()>.8f && !p.stretch.dot(p.stretch)) {
            if(!first) {
                fastest=std::min(fastest,ms-start);
                slowest=std::max(slowest,ms-start);
            }
            if(!first || ms-first>200) ++looks;
            first=ms;
        }
        prev=p;
    }
    assert(sides==3 && counts==30 && deformation>.07f);
    assert(slowest-fastest>55 && shortest<3300 && longest>5700);
    auto arrow=load("left_ptr");
    // Pause an animated pupil mid-gesture and restore the entire pose.
    OverviewEye interrupted(1);
    interrupted.set(1,0,arrow);
    auto moving=interrupted.pose(844);
    interrupted.set(.9f,844,arrow);
    assert(!interrupted.pose(1480).changed(moving.scaled(.5f)));
    interrupted.set(1,1900,arrow);
    assert(!interrupted.pose(1900).changed(moving));
    interrupted.selectionProgress(1,1900,300);
    assert(!interrupted.pose(1900).changed(moving));
    assert(!interrupted.pose(1935).changed({}));
}

static void testOverviewEye() {
    auto same=[](const Shape& a,const Shape& b) {
        assert(a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h);
        for(size_t i=0;i<a.grid.size();++i) assert(a.grid[i].pixel==b.grid[i].pixel);
    };
    Renderer renderer;
    for(int size : {22,31,48,96}) {
        auto arrow=load("left_ptr",size);
        float scale=arrow.canvasScale;
        OverviewEye eye(1);
        assert(!eye.active());
        eye.set(.25f,10,arrow);
        Shape partial=eye.draw(10);
        assert(partial.trailOpacity>0 && partial.trailOpacity<1);
        same(partial,eye.draw(1000));
        assert(arrow.center.length()>0);
        for(float p:{.1f,.2f,.4f,.6f,.8f}) {
            eye.set(p,1200,arrow);
            const Shape& pose=eye.draw(1200);
            assert((pose.center-arrow.center*(1-p/.8f)).length()<.001f);
            Point expected=mix(arrow.extent,Point{31*scale,31*scale},p/.8f);
            assert((pose.extent-expected).length()<.001f);
        }
        Shape plain=eye.draw(1200);
        assert(!plain.trailOpacity && !plain.eyeTrail);
        eye.set(.9f,1400,arrow);
        Shape halfway=eye.draw(1400);
        same(halfway,eye.draw(3000));
        eye.set(1,3400,arrow);
        Shape resting=eye.draw(3400);
        constexpr int cx=0,cy=0;
        assert(resting.center.length()==0);
        // Fall asleep during a glance. Only the pupil changes; the outer
        // disc, shadow and the full span of the closing lid stay fixed.
        OverviewEye nap(1);
        nap.set(1,0,arrow);
        constexpr double bedtime=OverviewEye::idleMs;
        assert(!nap.idle(bedtime-1,false));
        Shape beforeSleep=nap.draw(bedtime);
        assert(nap.idle(bedtime,true));
        same(beforeSleep,nap.draw(bedtime));
        for(int age:{450,790,930,1400,1660}) {
            auto interrupted=nap;
            double now=bedtime+age;
            Shape partialLid=interrupted.draw(now);
            assert(interrupted.idle(now,false));
            same(partialLid,interrupted.draw(now));
            interrupted.idle(now+100,false);
            same(resting,interrupted.draw(now+100));
        }
        float previous=resting.at(0,0).ink;
        float low=0;
        for(int ms=300;ms<=1750;ms+=10) {
            double now=bedtime+ms;
            assert(nap.idle(now,true));
            const auto& s=nap.draw(now);
            float width=0;
            for(int x=s.x;x<s.x+s.w;++x) width+=unit(s.at(x,0).ink+.5f);
            assert(std::abs(width-2*resting.at(0,0).ink)<.4f);
            float height=s.at(0,0).ink;
            // Only the small effort to stay awake lifts the upper lid.
            if(ms>790 && ms<=1020) assert(height>=previous-.001f);
            else assert(height<=previous+.001f);
            assert(std::abs(height-previous)<.25f*scale);
            if(ms==790) {
                int y=std::lround(7*scale);
                assert(s.at(0,-y).pixel==0xffffffff && s.at(0,y).pixel==0xff000000);
                low=height;
            }
            if(ms==1010) assert(height>low+1.8f*scale && height<low+2.4f*scale);
            previous=height;
            for(size_t i=0;i<s.grid.size();++i)
                assert((s.grid[i].pixel>>24)==(resting.grid[i].pixel>>24));
        }
        const Shape shutEye=nap.draw(bedtime+1750);
        assert(std::abs(shutEye.at(0,0).ink-1.33f*scale)<.001f);
        assert(!nap.idle(90000,true));
        same(shutEye,nap.draw(90000));
        OverviewEye clickToWake=nap;
        int wakeBlinks=0;
        bool wasClosed=true;
        for(int ms=0;ms<=560;ms+=4) {
            double now=90000+ms;
            assert(nap.idle(now,false));
            const auto& s=nap.draw(now);
            if(!ms) same(shutEye,s);
            if(ms==100 || ms==560) same(resting,s);
            bool closed=s.at(0,0).ink<2*scale;
            if(!wasClosed && closed) ++wakeBlinks;
            wasClosed=closed;
        }
        assert(wakeBlinks==2 && !nap.idle(90564,false));
        // A window selection should perform the same two blinks just once.
        wakeBlinks=0;
        wasClosed=true;
        for(int ms=0;ms<=400;ms+=2) {
            double now=90000+ms;
            clickToWake.idle(now,false);
            float p=clickToWake.selectionProgress(unit(1-ms/240.f),now,ms ? 0 : 240);
            clickToWake.set(p,now,arrow);
            clickToWake.closeHover(0,now);
            if(p!=1) continue;
            bool closed=clickToWake.draw(now).at(0,0).ink<2*scale;
            if(!wasClosed && closed) ++wakeBlinks;
            wasClosed=closed;
        }
        assert(wakeBlinks==2 && !clickToWake.active());
        // A soft shadow fades in below the eye without tinting the sclera
        // or expanding the artwork bounds during the last gesture phase.
        assert((resting.extent-plain.extent).length()<.001f);
        int above=0,below=0,peak=0,penumbra=0,edge=0;
        for(size_t i=0;i<resting.grid.size();++i) {
            int a=plain.grid[i].pixel>>24,b=resting.grid[i].pixel>>24;
            int mid=halfway.grid[i].pixel>>24;
            assert(std::abs(2*mid-a-b)<=1);
            assert(b>=a);
            peak=std::max(peak,b-a);
            if(plain.grid[i].outer<-2*scale && b>a) ++penumbra;
            if(a>0 && a<255) ++edge;
            if(plain.grid[i].outer<=0)
                assert((plain.grid[i].pixel&255)==(resting.grid[i].pixel&255));
            int y=resting.y+int(i)/resting.w;
            (y<resting.center.y ? above : below)+=b-a;
        }
        assert(above>0 && below>2*above);
        // Check both the diffuse falloff and the antialiased edge itself.
        assert(peak>60 && peak<110);
        assert(penumbra>120*scale*scale);
        assert(edge>160*scale);
        assert(eye.gaze(3400+800).x<-.9f && eye.gaze(3400+2020).x>.8f);
        const float pupil=resting.at(cx,cy).ink;
        assert(std::abs(2*pupil/resting.extent.x-.693f)<.0001f);
        assert(std::abs(plain.at(cx,cy).ink+resting.at(cx,cy).ink-2*halfway.at(cx,cy).ink)<.001f);
        for(auto [start,end]:{std::pair{800,1690},{2020,2740},{3020,3430},
                              {3660,4570}}) {
            Point fixed=eye.gaze(3400+start);
            for(int t=start;t<=end;t+=10)
                assert((eye.gaze(3400+t)-fixed).length()<.0001f);
        }
        // Move decisively, then correct once without drifting during the hold.
        auto scan=[](float t){return PupilMotion(1).at(t).position;};
        assert(scan(579).x<-.65f);
        assert(scan(648).x<scan(800).x);
        assert(scan(1850).x>scan(2020).x);
        assert(scan(1770).y<0);
        same(resting,eye.draw(3400+3750));
        same(resting,eye.draw(3400+4570));
        Shape fixation=eye.draw(3400+800);
        same(fixation,eye.draw(3400+1500));
        for(int t : {0,665,800,1690,1850,2020,2690,3020,3430}) {
            auto& pose=eye.draw(3400+t);
            bool touchesEdge=false;
            for(size_t i=0;i<pose.grid.size();++i) {
                const auto& c=pose.grid[i];
                assert((c.pixel>>24)==(resting.grid[i].pixel>>24));
                if(c.ink>=0 && c.outer>=0 && c.outer<1 && (c.pixel&255)==0) touchesEdge=true;
                if(c.ink>=1.1f) assert(c.pixel==0xff000000);
                if(c.ink<=-1.1f && plain.grid[i].outer>=1.1f) assert(c.pixel==0xffffffff);
                assert(c.ink<=c.outer);
            }
            assert(touchesEdge==(t!=0));
        }
        // Enter from a side glance, reverse mid-morph, then settle on the
        // real hotspot. The four round tips stay black and the gaps white.
        OverviewEye close(1);
        close.set(1,0,arrow);
        assert(close.closeHover(.5f,800));
        same(fixation,close.draw(800));
        assert(close.closeHover(0,846));
        Shape mid=close.draw(846);
        assert(mid.center.length()==0);
        assert(close.closeHover(.5f,878));
        assert(close.draw(878).extent.x>mid.extent.x);
        assert(close.closeHover(1,950));
        Shape disc=close.draw(950);
        assert(disc.center.length()==0);
        assert(std::abs(disc.extent.x-27*scale)<.001f);
        int tip=std::lround(5*scale),gap=std::lround(7*scale);
        assert(disc.at(0,gap).pixel==0xff000000);
        assert(close.closeHover(1,1058));
        Shape mark=close.draw(1058);
        assert(mark.center.length()==0 && mark.trailOpacity==1);
        assert(mark.grid.size()==disc.grid.size());
        for(size_t i=0;i<mark.grid.size();++i)
            assert((mark.grid[i].pixel>>24)==(disc.grid[i].pixel>>24));
        assert(mark.at(0,0).pixel==0xff000000);
        for(int x:{-tip,tip}) for(int y:{-tip,tip})
            assert(mark.at(x,y).pixel==0xff000000);
        for(int i:{-gap,gap})
            assert(mark.at(i,0).pixel==0xffffffff && mark.at(0,i).pixel==0xffffffff);
        assert(!close.closeHover(1,1100));
        same(mark,close.draw(1100));

        // The cross flexes with the eye, leaves a trail and settles at
        // exactly the original shape and hotspot after an inward correction.
        History nudge;
        for(int t=0;t<=32;t+=8) {
            nudge.push({(t/2.f-16)*scale,0},1100+t);
            close.move(nudge,1100+t);
        }
        Shape bent=close.draw(1132);
        assert(bent.extent.x>mark.extent.x*1.2f && bent.extent.y<mark.extent.y);
        assert(bent.center.x<0 && bent.center.y==0);
        assert(!close.trail(nudge,1132,44).empty());
        int wide=std::lround(bent.center.x-5*bent.extent.x/27);
        int high=std::lround(5*bent.extent.y/27);
        assert(bent.at(wide,high).ink>0 && mark.at(wide,high).ink<0);
        for(int t=1140;t<=1500;t+=8) close.move(nudge,t);
        same(mark,close.draw(1500));
        assert(close.closeHover(0,1660));
        assert(close.closeHover(0,1748));
        const auto& opening=close.draw(1748);
        assert(opening.center.length()==0);
        assert(opening.extent.x>mark.extent.x && opening.extent.x<resting.extent.x);
        assert(opening.at(std::lround(opening.center.x),std::lround(opening.center.y)).ink>9*scale);
        assert(close.closeHover(0,1788));
        same(resting,close.draw(1788));
        close.closeHover(1,1800);
        close.closeHover(1,2000);
        close.set(0,2050,arrow);
        close.set(1,2100,arrow);
        same(resting,close.draw(2100));

        // A native close click survives immediate loss of hover. The pupil
        // closes once, draws tighter during the hold, then opens gently.
        OverviewEye squeeze(1);
        squeeze.set(1,0,arrow);
        squeeze.closeHover(1,0);
        squeeze.closeHover(1,250);
        int shuts=0,heldMs=0;
        bool wasShut=false;
        for(int ms=0;ms<=472;ms+=4) {
            double now=600+ms;
            bool changed=squeeze.closeHover(0,now,ms==0);
            assert(changed==(ms<=468));
            const auto& pose=squeeze.draw(now);
            if(!ms) same(mark,pose);
            assert(pose.center.length()==0);
            if(ms<=306) {
                assert(pose.grid.size()==disc.grid.size());
                for(size_t i=0;i<pose.grid.size();++i)
                    assert((pose.grid[i].pixel>>24)==(disc.grid[i].pixel>>24));
            } else {
                float lift=ease((ms-306)/112.f);
                assert(std::abs(pose.extent.x-(27+4*lift)*scale)<.001f);
            }
            // Measure the whole horizontal ink span, including both round
            // caps, through compression, the hold and the return to a disc.
            if(ms>=56) {
                float width=0;
                int y=std::lround(pose.center.y);
                for(int x=pose.x;x<pose.x+pose.w;++x)
                    width+=unit(pose.at(x,y).ink+.5f);
                assert(std::abs(width-2*pupil)<.4f);
            }
            float centreInk=pose.at(std::lround(pose.center.x),std::lround(pose.center.y)).ink;
            // A cross also has a thin waist, but no horizontal bar.
            bool shut=centreInk<1.9f*scale && pose.at(tip,0).ink>0;
            if(shut && !wasShut) ++shuts;
            if(shut) heldMs+=4;
            wasShut=shut;
            if(ms==56) assert(std::abs(centreInk-pupil)<.001f);
            if(ms==112) assert(pose.at(gap,0).ink>1.3f*scale);
            if(ms>=148 && ms<=280) {
                assert(std::abs(centreInk-1.33f*scale)<.001f);
                assert(std::abs(pose.at(gap,0).ink-centreInk)<.001f);
                for(int i=-tip;i<=tip;++i)
                    assert(std::abs(pose.at(i,0).ink-centreInk)<.001f);
            }
            if(ms==360) assert(centreInk>4*scale && centreInk<8*scale);
        }
        assert(shuts==1 && heldMs>=192);
        same(resting,squeeze.draw(1072));
        // A gesture that interrupts the squeeze must restore its own pose.
        squeeze.closeHover(1,1200);
        squeeze.closeHover(1,1400,true);
        squeeze.closeHover(0,1560);
        squeeze.set(.8f,1564,arrow);
        squeeze.closeHover(0,1564);
        same(plain,squeeze.draw(1564));

        // The last close may remove the whole overview before the blink.
        OverviewEye lastClose(1);
        lastClose.set(1,0,arrow);
        lastClose.closeHover(1,0);
        lastClose.closeHover(1,250);
        for(int ms=0;ms<=548;ms+=4) {
            double now=800+ms;
            float p=lastClose.selectionProgress(unit(1-ms/160.f),now,0,ms==0);
            lastClose.set(p,now,arrow);
            lastClose.closeHover(0,now,ms==0);
            assert(!lastClose.selecting());
            if(ms<=468) assert(p==1);
            else if(ms<548) assert(p>0 && p<1);
            if(ms==272) assert(std::abs(lastClose.draw(now).at(0,0).ink-1.33f*scale)<.001f);
        }
        assert(!lastClose.active());
        same(arrow,lastClose.draw(1348));

        // A thumbnail click gets exactly two blinks before the morph.
        // Even if the shell reaches zero early, the outer alpha is fixed.
        OverviewEye pick(1);
        pick.set(1,0,arrow);
        int closures=0;
        bool closed=false;
        for(int ms=0;ms<=300;ms+=2) {
            double now=800+ms;
            float p=pick.selectionProgress(unit(1-ms/200.f),now,ms==0 ? 200 : 0);
            pick.set(p,now,arrow);
            const Shape& pose=pick.draw(now);
            if(ms<=234) {
                assert(p==1 && pick.selecting());
                assert(pose.grid.size()==resting.grid.size());
                int ink=0;
                for(size_t i=0;i<pose.grid.size();++i) {
                    assert((pose.grid[i].pixel>>24)==(resting.grid[i].pixel>>24));
                    if(pose.grid[i].ink>0) ++ink;
                }
                bool shut=ink<135*scale*scale;
                if(shut && !closed) ++closures;
                closed=shut;
                if(ms==44 || ms==178) {
                    assert(shut && ink>30*scale*scale);
                    int span=std::floor(8*scale);
                    for(int x=cx-span;x<=cx+span;++x) {
                        assert(pose.at(x,cy).ink==pose.at(cx,cy).ink);
                        assert(pose.at(x,cy).pixel==pose.at(cx,cy).pixel);
                    }
                }
                if(ms==100 || ms==220) {
                    float extra=pose.at(cx,cy).ink-resting.at(cx,cy).ink;
                    assert(extra>.35f*scale && extra<.7f*scale);
                }
                if(ms==132 || ms==234) same(resting,pose);
            } else if(ms<300) assert(p>0 && p<1);
        }
        assert(closures==2 && !pick.active() && !pick.selecting());
        same(arrow,pick.draw(1100));
        pick.set(1,1200,arrow);
        assert(pick.selectionProgress(.5f,1300)==.5f && !pick.selecting());
        pick.selectionProgress(.8f,1400,200);
        assert(pick.selectionProgress(1,1440)==1 && !pick.selecting());

        // Slow drifts and tiny reversals must not reset the cycle.
        OverviewEye fine(1);
        fine.set(1,0,arrow);
        PupilMotion uninterrupted(1);
        History precise;
        for(int t=0;t<=4800;t+=8) {
            precise.push({float(t/8)*scale,(t%16 ? 1.f : -1.f)*scale},t);
            fine.move(precise,t);
            assert(!fine.pose(t).changed(uninterrupted.at(t)));
        }
        // A fast sweep centres the pupil through brief gaps. Slowing
        // down releases it even when the pointer never stops completely.
        OverviewEye focus(1);
        focus.set(1,0,arrow);
        History drag;
        drag.push({},800);
        drag.push({12*scale,0},808);
        assert(focus.gaze(808).x<-.9f);
        focus.move(drag,808);
        assert(focus.gaze(820).x<-.4f && focus.gaze(820).x>-.6f);
        for(int t=832;t<=1632;t+=8) {
            drag.push({(t-800)*scale,0},t);
            focus.move(drag,t);
            assert(focus.gaze(t).length()==0);
        }
        assert(focus.move(drag,1680));
        assert(focus.gaze(1680).length()==0);
        for(int t=1688;t<=2536;t+=8) {
            drag.push({(832+(t-1680)/8)*scale,0},t);
            focus.move(drag,t);
            if(t==2104) assert(focus.gaze(t).length()==0);
        }
        assert(focus.gaze(2536).length()==0);
        int resumed=2536;
        while(resumed<8000 && focus.gaze(resumed).length()<.6f) resumed+=8;
        assert(resumed>4600 && resumed<8000);

        // Stretch and trail distances are relative to the artwork centre.
        auto tug=[&](Point step) {
            OverviewEye moving(1);
            moving.set(1,0,arrow);
            History history;
            for(int i=0;i<=12;++i) {
                history.push(step*(i*scale),120+i*8);
                moving.move(history,120+i*8);
            }
            Shape pulled=moving.draw(216);
            assert(pulled.at(cx,cy).pixel==0xff000000);
            auto& centre=pulled.at(std::lround(pulled.center.x),std::lround(pulled.center.y));
            assert(std::abs(centre.ink-pupil)<1.f);
            assert(std::abs(centre.outer-centre.ink-(resting.at(cx,cy).outer-pupil))<.001f);
            assert(moving.move(history,224));
            for(int t=232;t<480;t+=8) moving.move(history,t);
            assert(!moving.move(history,480));
            same(resting,moving.draw(480));
            return pulled;
        };
        Shape right=tug({32,0}),down=tug({0,32}),reverse=tug({-32,0});
        Shape cruising=tug({4,0});
        assert(cruising.extent.x>resting.extent.x*1.28f);
        assert(right.extent.x>resting.extent.x*1.65f);
        assert(right.extent.x<=resting.extent.x*1.721f);
        int rear=std::lround(34*scale);
        assert(right.at(cx-rear,cy).pixel && !right.at(cx+rear,cy).pixel);
        assert(down.at(cx,cy-rear).pixel && !down.at(cx,cy+rear).pixel);
        assert(reverse.at(cx+rear,cy).pixel && !reverse.at(cx-rear,cy).pixel);
        assert(!right.at(cx,cy+std::lround(17*scale)).pixel);
        assert(right.at(cx-std::lround(18*scale),cy).pixel==0xff000000);
        renderer.draw(right,{},false);
        assert(renderer.pixels[(origin+cy)*side+origin+cx-std::lround(46*scale)]==0);
        assert(renderer.pixels[(origin+cy)*side+origin+cx]==0xff000000);

        // A fast sweep is continuous behind the eye, narrows, then fades
        // without painting over the pupil or leaving a stamp at the tip.
        History streak;
        for(int i=0;i<=12;++i) streak.push({i*40*scale,0},120+i*8);
        auto trail=eye.trail(streak,216,44);
        assert(std::abs(trail.back().length()-140*scale)<.01f);
        renderer.draw(right,trail,false);
        auto sample=[&](int x,int y=0) {
            return renderer.pixels[(origin+cy+std::lround(y*scale))*side+origin+cx+std::lround(x*scale)];
        };
        for(int x=0;x<=140;++x) assert(sample(-x)>>24);
        assert((sample(-55)>>24)>(sample(-120)>>24));
        assert((sample(-55)&255)>150);
        assert((sample(-55,10)>>24)>(sample(-55,10)&255));
        assert((sample(-55,9)>>24)>(sample(-120,9)>>24));
        assert(!sample(-180) && !sample(30));
        assert(sample(0)==0xff000000);
        assert(eye.trail(streak,216,0).empty());
        assert(eye.trail(streak,261,44).empty());
        renderer.draw(resting,{{},{-60*scale,0},{-60*scale,65*scale}},false);
        assert(sample(-66,35) && !sample(-66,-35));
        renderer.draw(resting,{},false);
        assert(!sample(-66,35) && !sample(-55));

        // Repeat the same reversal and release at different frame intervals.
        auto reversal=[&](int interval) {
            OverviewEye moving(1);
            moving.set(1,0,arrow);
            History history;
            std::vector<float> lag;
            for(int t=0;t<=384;t+=interval) {
                int x=t<=96 ? t : std::max(192-t,0);
                history.push({x*scale,0},120+t);
                moving.move(history,120+t);
                if(t%16==0) lag.push_back(moving.draw(120+t).eyeLag.x/scale);
            }
            assert(lag[6]<-7 && lag[12]>7 && lag.back()==0);
            return lag;
        };
        auto fast=reversal(4),slow=reversal(16);
        for(size_t i=0;i<fast.size();++i) assert(std::abs(fast[i]-slow[i])<1.3f);

        Shape left=eye.draw(4200);
        Point beforeExit=eye.gaze(4200);
        eye.set(.90f,4200,arrow);
        assert((eye.gaze(7050)-beforeExit*.5f).length()<.001f);
        Shape returning=eye.draw(7050);
        eye.set(.25f,7250,arrow);
        same(partial,eye.draw(7250));
        eye.set(.90f,7350,arrow);
        same(returning,eye.draw(7350));
        eye.set(1,7500,arrow);
        same(left,eye.draw(7500));
        eye.set(.25f,7699,arrow);
        same(partial,eye.draw(7699));
        eye.set(0,7700,arrow);
        assert(!eye.active());
        same(arrow,eye.draw(7816));
        Transition desktop;
        auto text=load("xterm",size);
        // An off-centre native hotspot must not make the circle drift as
        // the magnet engages, reverses, settles or releases.
        for(const Shape* native:{&arrow,&text}) {
            OverviewEye zoom(1);
            zoom.set(1,0,*native);
            for(int t=0;t<=400;t+=4) {
                zoom.closeHover(t<44 || (t>=72 && t<248),t);
                const Shape& pose=zoom.draw(t);
                assert(pose.center.length()==0);
                int r=std::lround(pose.extent.x/2);
                assert(pose.at(-r,0).outer==pose.at(r,0).outer);
                assert(pose.at(0,-r).outer==pose.at(0,r).outer);
            }
        }
        desktop.set(text,0,90);
        desktop.resumeFrom(eye.draw(7828),7828,90);
        same(arrow,desktop.at(7828));
        same(text,desktop.at(7918));
        desktop.resumeFrom(text,7920,90);
        assert(!desktop.active(7920));
        eye.set(1,8000,arrow);
        same(resting,eye.draw(8128));
        // Reversing onto the same progress restores the same pixels.
        OverviewEye cancel(1);
        cancel.set(.25f,0,arrow);
        cancel.set(.68f,40,arrow);
        cancel.set(.25f,60,arrow);
        same(partial,cancel.draw(60));
        cancel.set(0,61,arrow);
        same(arrow,cancel.draw(61));
    }
}

static void testRoundedHead() {
    auto stroke=[](Point velocity,int interval=4) {
        History h;
        for(int t=0;t<=80;t+=interval) h.push(velocity*float(t),t);
        return h;
    };
    Shape arrow=load("left_ptr");
    auto up=stroke({0,-.875f}), down=stroke({0,.875f});
    auto fast=stroke({0,-1.5f});
    assert(stroke({.25f,0}).roundness(80,44)==0);
    assert(up.roundness(80,44)==stroke({0,-.875f},8).roundness(80,160));
    assert(up.roundness(80,44)>0 && up.roundness(80,44)<1);
    assert(fast.roundness(80,44)==1 && fast.roundness(88,44)==1);
    assert(fast.roundness(104,44)>0 && fast.roundness(104,44)<1);
    assert(fast.roundness(120,160)==0);
    assert(!Trails::desktop(arrow,fast,80,0,44,44).roundness);
    assert(!Trails::desktop(arrow,fast,80,1,0,44).roundness);
    assert(!Trails::desktop(load("xterm"),fast,80,1,44,44).roundness);
    auto left=Trails::desktop(morph(arrow,load("xterm"),.5f),fast,80,1,44,44);
    assert(left.roundness==.5f);

    // At intermediate speeds only the leading half should be close to a disc.
    Shape rising=roundedHead(arrow,Trails::desktop(arrow,up,80,1,44,44));
    Shape falling=roundedHead(arrow,Trails::desktop(arrow,down,80,1,44,44));
    Shape ball=roundedHead(arrow,Trails::desktop(arrow,fast,80,1,44,44));
    for(int sign:{-1,1}) {
        int x=std::lround(arrow.center.x),y=std::lround(arrow.center.y+sign*11);
        float target=ball.at(x,y).outer;
        float a=std::abs(rising.at(x,y).outer-target);
        float b=std::abs(falling.at(x,y).outer-target);
        assert(sign<0 ? a<b : a>b);
    }
    Renderer renderer;
    for(int size:{22,31,48,96}) {
        auto s=load("left_ptr",size);
        auto paths=Trails::desktop(s,fast,80,1,44,44);
        Shape head=roundedHead(s,paths);
        assert(head.discMix==1 && head.extent.x==head.extent.y);
        assert((head.center-s.center).length()==0);
        renderer.draw(head,paths.solid);
        for(int j=0;j<head.h;++j) for(int i=0;i<head.w;++i) {
            int x=head.x+i,y=head.y+j;
            Point q={x-head.center.x,y-head.center.y};
            assert(std::abs(head.at(x,y).outer-(head.extent.x*.5f-q.length()))<.001f);
            if(q.y<0) assert(renderer.pixels[(origin+y)*side+origin+x]==head.at(x,y).pixel);
        }
        // Crossing the speed limit on a sharp turn must not change the join.
        paths.solid={{},{-9,0},{-9,60}};
        renderer.draw(head,paths.solid);
        auto atLimit=renderer.pixels;
        paths.roundness=.99999f;
        renderer.draw(roundedHead(s,paths),paths.solid);
        for(size_t i=0;i<atLimit.size();++i) {
            assert(std::abs(int(atLimit[i]>>24)-int(renderer.pixels[i]>>24))<=1);
            assert(std::abs(int(atLimit[i]&255)-int(renderer.pixels[i]&255))<=1);
        }
        assert(scrolledShape(head,{0,.5f}).discMix==0);
        auto lens=load("zoom-in",size);
        Shape zoom=roundedHead(lens,Trails::desktop(lens,fast,80,1,44,44));
        assert(zoom.preserveFace && zoom.at(0,0).pixel==lens.at(0,0).pixel);
    }
}

static void testRightClick() {
    Click tap;
    tap.button(3,true,0);
    tap.button(3,false,4);
    assert(tap.active(0) && tap.swing(0)==0 && !tap.at(48).visible());
    assert(tap.swing(68)==1 && tap.swing(160)<0 && tap.swing(238)>0);
    assert(!tap.active(314) && tap.swing(314)==0);

    // Restart from the visible angle, including on the reverse swing.
    for(double repeat:{54.,90.,160.,225.}) {
        Click again=tap;
        again.button(3,true,repeat);
        assert(again.swing(repeat)==tap.swing(repeat));
        assert(again.swing(repeat+200)>0 && !again.active(repeat+200));
        again.releaseAll(repeat+200);
        assert(again.active(repeat+201) && again.swing(repeat+300)<0);
        assert(!again.active(repeat+450) && again.swing(repeat+450)==0);
    }
    Click both=tap;
    both.button(1,true,50);
    assert(both.at(98).press==1 && both.swing(98)==tap.swing(98));
    assert(!both.active(400) && both.at(400).press==1 && !both.swing(400));
    both.button(3,true,400);
    both.button(1,false,420);
    assert(both.swing(468)==1 && both.at(468).press<1);
    both.button(3,false,600);
    assert(!both.active(900) && !both.at(900).visible() && !both.swing(900));

    Renderer renderer;
    History h;
    h.push({},0);
    h.push({80,0},32);
    for(int size:{22,31,48,96}) for(auto name:{"left_ptr","hand2","zoom-in","xterm","bottom_right_corner"}) {
        auto original=load(name,size);
        for(double ms:{36.,68.,160.,238.}) {
            auto s=swungShape(original,tap.swing(ms));
            assert(s.at(0,0).pixel==original.at(0,0).pixel);
            assert(s.textMix==original.textMix && s.preserveFace==original.preserveFace);
            if(s.name=="left_ptr")
                assert((s.center.x<original.center.x)==(tap.swing(ms)>0));
            for(int j=0;j<s.h;++j) for(int i=0;i<s.w;++i) {
                Pixel p=s.grid[j*s.w+i].pixel;
                if(!i || !j || i==s.w-1 || j==s.h-1) assert(!p);
                for(int k:{0,8,16}) assert(((p>>k)&255)<=(p>>24));
            }
        }
        auto paths=Trails::desktop(original,h,32,1,44,44);
        auto head=swungShape(roundedHead(original,paths),tap.swing(68));
        if(head.discMix==1) assert(head.extent.x==head.extent.y);
        renderer.renderTrails(scrolledShape(head,{0,.4f}),paths,[](Bounds b,int,int) {
            assert(b.width()>0 && b.height()>0);
        });
    }
}

static void testReuse() {
    CursorCache cache;
    auto im=XcursorLibraryLoadImage("left_ptr","Bibata-Modern-Classic",31);
    assert(im);
    auto read=[&](int hx,const char* name) {
        return cache.read(im->pixels,im->width,im->height,hx,im->yhot,name);
    };
    Shape arrow=read(im->xhot,nullptr);
    assert(arrow.styled && !arrow.textMix);
    assert(read(im->xhot,"text").textMix==1);
    assert(read(im->xhot+1,nullptr).x==arrow.x-1);
    im->pixels[0]^=0xff000000;
    assert(read(im->xhot,nullptr).at(-im->xhot,-im->yhot).pixel==im->pixels[0]);
    im->pixels[0]^=0xff000000;
    assert(read(im->xhot,nullptr).at(-im->xhot,-im->yhot).pixel==im->pixels[0]);
    XcursorImageDestroy(im);

    Renderer renderer;
    Trails t;
    t.solid={{},{-270,250}};
    t.white={{},{300,-320},{540,-490}};
    for(float mix:{0.f,.45f,1.f}) {
        t.whiteMix=mix;
        renderer.renderTrails(arrow,t,[&](Bounds box,int,int) {
            std::vector<Pixel> staged(side*side);
            renderer.uploadBands(box,[&](Bounds b) {
                assert(b.x0>=box.x0 && b.y0>=box.y0 && b.x1<=box.x1 && b.y1<=box.y1);
                for(int y=b.y0;y<b.y1;++y)
                    std::copy_n(&renderer.pixels[y*side+b.x0],b.width(),&staged[y*side+b.x0]);
            });
            assert(staged==renderer.pixels);
        });
        renderer.draw(arrow,{});
        for(int y=0;y<side;++y) for(int x=0;x<side;++x)
            assert(renderer.pixels[y*side+x]==arrow.at(x-origin,y-origin).pixel);
    }
}

static void test() {
    testReuse();
    testPupilMotion();
    testOverviewEye();
    testRoundedHead();
    testRightClick();
    Shape arrow=load("left_ptr"), text=load("xterm"), edge=load("top_side");
    for(int size : {22,31,48,96}) {
        assert(load("xterm",size).textMix==1);
        for(auto name : {"xterm","sb_v_double_arrow","left_ptr","hand2","top_side"}) {
            auto glyph=load(name,size);
            glyph.name.clear();
            assert(glyph.isTextCursor()==(std::string(name)=="xterm"));
        }
    }
    Transition cursor;
    cursor.set(arrow,0,120);
    assert(cursor.at(0).textMix==0);
    cursor.set(text,10,120);
    assert(cursor.at(10).textMix==0);
    assert(cursor.at(70).textMix==.5f);
    assert(cursor.at(150).textMix==1);
    cursor.set(arrow,160,120);
    assert(cursor.at(160).textMix==1);
    assert(cursor.at(220).textMix==.5f);
    assert(cursor.at(280).textMix==0);
    cursor.set(text,300,0);
    assert(cursor.at(300).textMix==1 && !cursor.active(300));
    PagePatch page;
    page.cursorX=page.cursorY=208;
    constexpr int n=PagePatch::side;
    // The direct image reader must ignore row padding and the unused byte.
    constexpr int stride=n*4+12;
    std::vector<unsigned char> packed(n*stride);
    for(size_t i=0;i<packed.size();++i) packed[i]=(i*31+i/19)%256;
    page.readBGRX(packed.data(),stride);
    for(int y=0;y<n;++y) for(int x=0;x<n;++x) {
        auto p=&packed[y*stride+4*x];
        assert(page.gray[y*n+x]==(p[0]+2*p[1]+p[2])/4);
    }
    for(int y=0;y<n;++y) for(int x=0;x<n;++x)
        page.gray[y*n+x]=(x*73+y*53+x*y)%251;
    for(Point step:{Point{0,-1},Point{0,86},Point{-124,0},Point{3,5},Point{0,-280},Point{0,280}}) {
        PagePatch shifted=page;
        for(int y=0;y<n;++y) for(int x=0;x<n;++x)
            shifted.gray[y*n+x]=page.gray[((y+n-int(step.y))%n)*n+(x+n-int(step.x))%n];
        assert((shifted.displacement(page,step)-step).length()==0);
        // Additional input at either limit must not generate motion.
        assert(shifted.displacement(shifted,step).length()==0);
    }
    PagePatch local=page;
    for(int y=160;y<255;++y) for(int x=160;x<255;++x)
        local.gray[y*n+x]=page.gray[(y-10)*n+x];
    assert(local.displacement(page,{0,1}).length()==0);
    // Even isolated one-pixel steps should visibly tilt the cursor.
    Scroll slowScroll;
    for(int t:{0,300,600}) {
        Point step=t==300 ? Point{-1,0} : Point{0,1};
        slowScroll.push(step*(1.f/Scroll::pixelsPerUnit),t);
        assert(slowScroll.at(t).length()==0);
        assert(slowScroll.at(t+72).dot(step)>=.35f);
        assert((slowScroll.blurOffset(t+72)-step*(14.f/76)).length()<.0001f);
        assert(slowScroll.at(t+196).length()==0 && !slowScroll.active());
    }
    Scroll cancelled;
    cancelled.push({0,1.f/Scroll::pixelsPerUnit},0);
    cancelled.push({0,-1.f/Scroll::pixelsPerUnit},0);
    assert(cancelled.at(72).length()==0);
    Scroll scroll;
    scroll.push({0,-1},0);
    assert(scroll.at(0).length()==0 && scroll.active());
    Point peak=scroll.at(72);
    assert(peak.y<-.5f && peak.x==0);
    // A square makes perspective measurable independent of arrow artwork.
    std::vector<Pixel> square(32*32,0xffffffff);
    for(int y=2;y<30;++y) for(int x=2;x<30;++x) square[y*32+x]=0xff000000;
    auto plane=Shape::read(square.data(),32,32,16,16);
    for(Point motion : {peak,peak*(-1),Point{peak.y,0},Point{-peak.y,0}}) {
        auto tilted=scrolledShape(plane,motion);
        auto span=[&](int distance) {
            int n=0;
            for(int i=-32;i<=32;++i) {
                int along=(motion.x+motion.y)>0 ? distance : -distance;
                auto& cell=motion.x ? tilted.at(along,i) : tilted.at(i,along);
                n+=(cell.pixel>>24)>=128;
            }
            return n;
        };
        assert(span(9)>span(-9)+3);
        float projected=motion.x ? tilted.extent.x : tilted.extent.y;
        assert(projected>30 && projected<31);
        // With steady tilt the echo extends along actual content motion.
        Scroll steadyScroll;
        steadyScroll.push(motion*3,0);
        steadyScroll.push(motion*3,60);
        auto echo=scrollFrame(plane,motion,steadyScroll,124);
        Point edge=motion*(21/motion.length());
        assert((echo.at(std::lround(edge.x),std::lround(edge.y)).pixel>>24)>0);
        assert(echo.at(std::lround(-edge.x),std::lround(-edge.y)).pixel==0);
        auto pointer=scrolledShape(arrow,motion);
        assert(pointer.at(0,0).pixel==arrow.at(0,0).pixel);
    }
    // Faster content keeps extending the blur beyond the old sprite
    // padding, while the projected face stays at exactly the same tilt.
    int end=0;
    for(float speed : {1.f,2.f,4.f,8.f,16.f}) {
        Scroll flow;
        flow.push({speed,0},0);
        Point tilt=flow.at(72);
        assert(std::abs(tilt.x-.72f)<.0001f);
        assert(std::abs(flow.blurOffset(72).x-speed*28*14/76)<.001f);
        Shape frame=scrollFrame(plane,tilt,flow,72);
        int last=0;
        for(int x=0;x<frame.x+frame.w;++x)
            if(frame.at(x,0).pixel>>24) last=x;
        assert(last>end);
        end=last;
    }
    assert(end>90);
    // The fading echo must not alter opaque artwork or expand the
    // distance fields used by either mode of the pointer trail.
    for(auto glyph : {arrow,load("zoom-in")}) {
        Scroll flow;
        flow.push({0,-2},0);
        Point motion=flow.sample(72);
        Shape sharp=scrolledShape(glyph,motion);
        Shape blurred=scrollFrame(glyph,motion,flow,72);
        assert(blurred.at(0,0).pixel==sharp.at(0,0).pixel);
        int added=0;
        for(size_t i=0;i<sharp.grid.size();++i) {
            auto a=sharp.grid[i],b=blurred.at(sharp.x+int(i)%sharp.w,sharp.y+int(i)/sharp.w);
            assert(a.ink==b.ink && a.outer==b.outer);
            if((a.pixel>>24)==255) assert(a.pixel==b.pixel);
            int gain=int(b.pixel>>24)-int(a.pixel>>24);
            assert(gain>=0 && gain<=180);
            if(!a.pixel && gain>110) ++added;
        }
        assert(added>5);
    }
    // At a common page speed the visible opacity should be comparable,
    // despite the very different coverage of a palm, a lens and an I-beam.
    Scroll steadyPage;
    for(int t=0;t<=300;t+=10) steadyPage.push({0,10.f/Scroll::pixelsPerUnit},t);
    Point tilt=steadyPage.at(300);
    auto visibleEnergy=[](const Shape& head,const Shape& sharp) {
        float energy=0;
        for(int j=0;j<head.h;++j) for(int i=0;i<head.w;++i) {
            Pixel p=head.grid[j*head.w+i].pixel;
            Pixel q=sharp.at(i+head.x,j+head.y).pixel;
            int a=p>>24;
            for(int k:{0,8,16}) assert(int((p>>k)&255)<=a);
            float added=(a-int(q>>24))/255.f;
            assert(added>=0 && added<=.71f);
            energy+=added*added;
        }
        return energy;
    };
    float low=1e6f,high=0;
    for(auto name:{"left_ptr","hand2","xterm","zoom-in","sb_v_double_arrow"}) {
        Shape glyph=load(name);
        float energy=visibleEnergy(scrollFrame(glyph,tilt,steadyPage,300),
                                   scrolledShape(glyph,tilt));
        low=std::min(low,energy);
        high=std::max(high,energy);
    }
    assert(low>0 && high<1.35f*low);
    // No step in opacity when the number of blur samples changes.
    for(int length:{6,12,24,48}) {
        Shape frames[2];
        for(int k=0;k<2;++k) {
            Scroll flow;
            flow.push({0,(length+(k ? .001f : -.001f))*76/(28*14)},0);
            frames[k]=scrollFrame(arrow,flow.at(72),flow,72);
        }
        for(int y=-50;y<110;++y) for(int x=-40;x<40;++x)
            assert(std::abs(int(frames[0].at(x,y).pixel>>24)-
                            int(frames[1].at(x,y).pixel>>24))<=2);
    }
    // Reverse direction during a shape switch. Preserve the registered tip.
    steadyPage.push({0,-6},301);
    for(int t=301;t<=460;t+=4) {
        Shape glyph=morph(arrow,text,ease((t-301)/90.f));
        Point motion=steadyPage.at(t);
        Shape frame=scrollFrame(glyph,motion,steadyPage,t);
        auto sharp=scrolledShape(glyph,motion);
        assert(frame.at(0,0).pixel==sharp.at(0,0).pixel);
        visibleEnergy(frame,sharp);
    }
    assert(scroll.at(76).y==peak.y);
    float last=peak.y;
    for(int ms=76;ms<=148;++ms) {
        float y=scroll.at(ms).y;
        assert(y>=last && y<=0 && y-last<.016f);
        last=y;
    }
    assert(scroll.at(196).length()==0 && !scroll.active());
    auto rested=scrollFrame(arrow,{},scroll,196);
    for(size_t i=0;i<arrow.grid.size();++i) assert(rested.grid[i].pixel==arrow.grid[i].pixel);
    Scroll browsing;
    for(int ms=0;ms<=800;ms+=10) {
        browsing.push({0,ms%20 ? .05f : .08f},ms);
        Point tilt=browsing.at(ms);
        if(ms>=240) assert(std::abs(tilt.y-.72f)<.0001f);
    }
    // Uneven touchpad reports and wheel bursts must share one plateau.
    for(int ms=0;ms<=1000;ms+=10) {
        scroll.push({ms%140==0 ? 1.f : .07f,0},ms);
        Point sustained=scroll.at(ms);
        assert(sustained.x<=.72001f && sustained.y==0);
        if(ms>=100) assert(sustained.x>.7199f);
    }
    scroll.push({-8,0},1010);
    assert(scroll.at(1010).x>.7199f);
    assert(scroll.at(1082).x<-.7199f);
    assert(scroll.at(1330).length()==0);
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
    assert(restart.textMix==.5f && animation.at(130).textMix==.25f);
    assert(pressedShape(restart,{.6f,.5f}).textMix==.5f);
    assert(scrollFrame(restart,peak,scroll,72).textMix==.5f);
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
    for(int size : {22,31,48,96}) for(auto name : {"zoom-in","zoom-out"}) {
        Shape lens=load(name,size);
        for(Point end : {Point{-180,0},Point{0,180},Point{150,-150}}) {
            renderer.draw(lens,{{},end});
            for(int j=0;j<lens.h;++j) for(int i=0;i<lens.w;++i) {
                Pixel source=lens.grid[j*lens.w+i].pixel;
                if((source>>24)==255) assert(at(lens.x+i,lens.y+j)==source);
            }
            assert(at(std::lround(lens.center.x+end.x/2),
                      std::lround(lens.center.y+end.y/2))==paint(lens.color,1,1));
        }
    }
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

    // Mix the actual outputs, including differences in duration and tiles.
    Shape half=morph(arrow,text,.5f);
    auto mixed=Trails::desktop(half,faster,80,1,16,80);
    assert(mixed.whiteMix==.5f && mixed.solid.back().x==-256 && mixed.white.back().x==-1280);
    assert(Trails::desktop(half,faster,80,0,16,80).solid.empty());
    auto readTrail=[&](const Shape& shape,const Trails& paths,int distance,int row) {
        Pixel value=0;
        renderer.renderTrails(shape,paths,[&](Bounds box,int tx,int ty) {
            int x=origin-distance-tx,y=origin+row-ty;
            if(x>=box.x0 && x<box.x1 && y>=box.y0 && y<box.y1)
                value=renderer.pixels[y*side+x];
        });
        return value;
    };
    int row=std::lround(half.center.y);
    for(int distance:{40,245,500,1000}) {
        Trails dark=mixed,light=mixed;
        dark.whiteMix=0;
        light.whiteMix=1;
        Pixel black=readTrail(half,dark,distance,row);
        Pixel white=readTrail(half,light,distance,row);
        assert(white && white==(white>>24)*0x01010101u);
        assert(readTrail(half,mixed,distance,row)==blend(black,white,.5f));
    }
    auto longDark=Trails::desktop(half,steady,80,1,40,0);
    assert(readTrail(half,longDark,200,row)==0x80000000);
    assert(readTrail(half,{},200,row)==0);

    // Fast reversals must retain both geometry and colour at the switch,
    // without baking successively blurrier intermediate shapes into the next.
    Transition crossing;
    crossing.set(arrow,0,130);
    crossing.set(text,10,130);
    crossing.hurry(10);
    for(int i=0;i<32;++i) {
        double now=36+i*12;
        Shape before=crossing.at(now);
        assert(std::abs(before.textMix-(i%2 ? ease(14.f/52) : .5f))<.0001f);
        auto paths=Trails::desktop(before,steady,80,1,44,44);
        int line=std::lround(before.center.y);
        Pixel tail=readTrail(before,paths,60,line);
        crossing.set(i%2 ? text : arrow,now,130);
        crossing.hurry(now);
        const auto& after=crossing.at(now);
        assert(crossing.active(now));
        assert(std::abs(before.textMix-after.textMix)<.0001f);
        assert((before.center-after.center).length()<.0001f);
        assert((before.extent-after.extent).length()<.0001f);
        assert(tail==readTrail(after,Trails::desktop(after,steady,80,1,44,44),60,line));
        assert((tail&255)>0 && (tail&255)<(tail>>24));
    }
    assert(!crossing.active(470) && crossing.at(470).textMix==1);
    assert(crossing.at(470).name=="xterm");
    crossing.set(arrow,480,130);
    Shape moving=crossing.at(512);
    crossing.hurry(512);
    assert(std::abs(moving.textMix-crossing.at(512).textMix)<.0001f);
    assert(crossing.at(570).textMix==0);

    // Neither layer may retract during the normal gap between motion
    // reports. Reversing the morph must preserve the shared path.
    for(int gap=0;gap<=8;++gap) {
        auto shared=Trails::desktop(half,steady,80+gap,1,44,44);
        assert(shared.solid.back().x==-352);
        assert(shared.white.back().x==shared.solid.back().x);
        auto light=Trails::desktop(text,steady,80+gap,1,44,44);
        assert(light.white.back().x==shared.solid.back().x);
    }
    assert(!Trails::desktop(half,steady,124,1,44,44).active());
    // Late pointer updates during a frame can exceed the pixmap padding.
    // Both layers must cover the old position and keep going on the next frame.
    for(int dx:{120,128,129,145,192,240}) {
        History late;
        late.push({200,250},0);
        late.push({400,250},8);
        late.push({float(400+dx),250},12);
        auto paths=Trails::desktop(half,late,12,1,44,44);
        assert(paths.solid.back().x==-200-dx && paths.white.back().x==-200-dx);
        renderer.renderTrails(half,paths,[&](Bounds,int tx,int ty) {
            if(tx || ty) return;
            for(int d=15;d<=dx;++d) assert(at(-d,row)>>24);
        });
        late.pushFrame({float(420+dx),250},16,{});
        assert(late.path(16,44).back().x==-220-dx);
    }

    // One bad intermediate coordinate must not turn a horizontal stroke
    // into a vertical trail, even in the middle of a glyph change.
    History horizontal;
    for(int i=0;i<=6;++i) horizontal.push({400.f+20*i,272},i*4);
    horizontal.pushFrame({540,272},28,{{{526,272},25},{{530,0},26},{{534,272},27}});
    auto straight=horizontal.path(28,44);
    assert(straight.size()==10 && straight.back().x==-140);
    for(auto p:straight) assert(p.y==0);
    for(float t:{0.f,.25f,.5f,.75f,1.f}) {
        auto glyph=morph(arrow,text,t);
        auto trails=Trails::desktop(glyph,horizontal,28,1,44,44);
        bool visible=false;
        renderer.renderTrails(glyph,trails,[&](Bounds b,int tx,int ty) {
            for(int y=b.y0;y<b.y1;++y) for(int x=b.x0;x<b.x1;++x) {
                if(!(renderer.pixels[y*side+x]>>24)) continue;
                assert(std::abs(y+ty-origin)<48);
                visible|=x+tx<origin-60;
            }
        });
        assert(visible);
    }
    // Also reject stale, out-of-order and opposite-axis history without
    // mistaking a real corner or a fast move to the screen edge for a glitch.
    History vertical;
    vertical.push({270,500},100);
    vertical.pushFrame({270,300},108,{{{280,495},99},{{0,410},102},{{270,400},104},
                                    {{280,370},103},{{270,320},110}});
    auto line=vertical.path(108,44);
    assert(line.size()==3 && line[1].x==0 && line[1].y==100);
    vertical.pushFrame({0,0},116,{{{270,0},112}});
    auto edgePath=vertical.path(116,44);
    assert(edgePath[1].x==270 && edgePath[1].y==0 && edgePath[2].y==300);
    History flickAcross;
    flickAcross.push({0,200},0);
    flickAcross.pushFrame({960,200},12,{{{320,200},4},{{640,200},8}});
    assert(flickAcross.path(12,44).back().x==-960);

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
