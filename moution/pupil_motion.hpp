#pragma once
#include "effect.hpp"
#include <random>

namespace trail {

// Deformations are relative to the neutral disc. The two stretch components
// describe an oriented ellipse without an angle that can wrap at a reversal.
struct PupilPose {
    Point position,stretch;
    PupilPose scaled(float weight) const {
        return {position*weight,stretch*weight};
    }
    bool changed(const PupilPose& other) const {
        auto distance=[](Point a,Point b) {Point d=a-b; return d.dot(d);};
        return distance(position,other.position)>1e-8f ||
               distance(stretch,other.stretch)>1e-8f;
    }
};

class PupilMotion {
public:
    static constexpr int minPause=3000, maxPause=6000;
    static constexpr float eyeRadius=15.5f;
    static constexpr float pupilRadius=eyeRadius*.693f;
    static constexpr float overlap=1.35f;
    static constexpr float reach=eyeRadius-pupilRadius+overlap;
private:
    struct Key {
        int ms;
        Point at;
        Point bend={};         // Offset at the middle of the incoming arc.
        float squash=0; // Positive squash shortens the vertical axis.
    };

    // A fast pass stretches along its tangent. The velocity weight goes
    // smoothly to zero at rest, including when the direction reverses.
    static Point stretch(Point v) {
        float weight=.245f/(.012f*.012f+v.dot(v));
        return Point{v.x*v.x-v.y*v.y,2*v.x*v.y}*weight;
    }
    std::minstd_rand rng;
    std::array<Key,14> keys{}; // Centre, up to four looks (reach, settle, hold), centre.
    int used=0, pause=0;
    double start=510;

    int random(int lo,int hi) { return std::uniform_int_distribution<int>(lo,hi)(rng); }
    int duration() const { return keys[used-1].ms; }

    // Plan the whole scan at once. Rendering, frame skips and partial
    // overview gestures must never change the target of an ongoing glance.
    void plan() {
        int choice=random(0,99);
        bool classic=choice<14;
        int count=classic ? 3 : choice<32 ? 1 : choice<73 ? 2 : choice<93 ? 3 : 4;
        bool diagonal=classic || (count>=3 && random(0,1));
        float side=random(0,1) ? -1.f : 1.f;
        float vertical=(classic || random(0,1)) ? 1.f : -1.f;
        float pace=classic ? 1.f : random(86,118)*.01f;
        int ms=0;
        used=0;
        auto add=[&](int dt,Point at,Point bend={},float squash=0) {
            ms+=dt;
            keys[used++]={ms,{at.x*side,at.y*vertical},{bend.x*side,bend.y*vertical},squash};
        };
        add(0,{});
        for(int i=0;i<count;++i) {
            float speed=classic ? 1.f : pace*random(96,104)*.01f;
            auto travel=[speed](int base){ return int(std::lround(base/speed)); };
            Point target;
            int settle,hold;
            if(i==0) {
                add(travel(138),{-1.04f,-.24f},{.02f,-.07f},-.075f);
                target={-.94f,-.15f};
                settle=152;
                hold=classic ? 890 : random(740,1060);
            } else if(diagonal && i==count-1) {
                // Lift the gaze on the same side as the previous fixation.
                float sign=i%2 ? -1.f : 1.f;
                add(travel(130),{sign*.80f,-.60f},{sign*.06f,0},.065f);
                target={sign*.77f,-.49f};
                settle=150;
                hold=classic ? 410 : random(380,630);
            } else {
                float sign=i%2 ? 1.f : -1.f;
                add(travel(160),{sign,.15f},{sign*.02f,-.17f},-.10f);
                target={sign*.90f,.09f};
                settle=170;
                hold=classic ? 720 : random(610,920);
            }
            add(travel(settle),target);
            add(hold,target);
        }
        add(int(std::lround(230/pace)),{},{.04f,.06f});
        pause=random(minPause,maxPause);
    }

    void advance(double elapsed) {
        // start is the first movement, not the start of an extra lead-in.
        while(elapsed>=start+duration()+pause) {
            start+=duration()+pause;
            plan();
        }
    }

    PupilPose scan(float ms) const {
        if(ms<=0 || ms>=duration()) return {};
        for(int i=1;i<used;++i) {
            const Key& a=keys[i-1];
            const Key& b=keys[i];
            if(ms>=b.ms) continue;
            float dt=b.ms-a.ms,u=(ms-a.ms)/dt;
            float lead=b.at.dot(b.at)==0 ? .22f : .48f;
            float w=u+lead*u*(1-u), t=ease(w);
            float speed=6*w*(1-w)*(1+lead*(1-2*u))/dt;
            Point velocity=(b.at-a.at+b.bend*(4-8*t))*speed;
            Point shape=stretch(velocity);
            shape.x+=mix(a.squash,b.squash,t);
            return {mix(a.at,b.at,t)+b.bend*(4*t*(1-t)),shape};
        }
        return {};
    }

    // Measure the ellipse along the gaze ray using the same inverse stretch
    // as the renderer. At the rim, keep enough overlap for both AA edges.
    static void fitToRim(PupilPose& pose) {
        float distance=pose.position.length();
        if(distance<=.25f) return;
        constexpr float contact=.82f;
        Point n=pose.position*(1/distance),s=pose.stretch;
        float diagonal=std::sqrt(1+s.dot(s));
        Point ray{(diagonal-s.x)*n.x-s.y*n.y,(diagonal+s.x)*n.y-s.y*n.x};
        float radius=pupilRadius/ray.length();
        float missing=eyeRadius+overlap-radius-distance*reach;
        // Round off the transition into contact, preserving any overshoot.
        constexpr float band=.6f;
        float soft=std::max(0.f,band-std::abs(missing));
        float extra=std::max(0.f,missing)+soft*soft/(4*band);
        pose.position=pose.position+n*(extra*ease((distance-.25f)/(contact-.25f))/reach);
    }

public:
    explicit PupilMotion(unsigned seed=std::random_device{}()) : rng(seed) { plan(); }
    void restart() { start=510; plan(); }
    void interrupt(double elapsed) {
        advance(elapsed);
        if(elapsed<start) {
            start-=elapsed;
            return;
        }
        // Keep the remaining pause, or take a full pause after a cut-off look.
        start=std::min(double(pause),start+duration()+pause-elapsed);
        plan();
    }
    PupilPose at(double elapsed) {
        advance(elapsed);
        auto pose=scan(float(elapsed-start));
        fitToRim(pose);
        return pose;
    }
};

} // namespace trail
