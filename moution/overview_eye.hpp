#pragma once
#include "pupil_motion.hpp"

namespace trail {

class OverviewEye {
    static constexpr float roundAt=.8f;
    static constexpr float eyeRadius=PupilMotion::eyeRadius;
    static constexpr float pupilRadius=PupilMotion::pupilRadius;
    float progress=0;
    double entered=0,phase=0;
    PupilMotion motion;
    Point pull,velocity,lastTarget;
    PupilPose held,glance,selectedGaze,squeezePose;
    double lastMove=0, centringAt=0, centreUntil=0;
    bool tracking=false;
    double selectedAt=0,selectionMs=0;
    float nativeProgress=0,closure=0,reopen=0;
    float closeState=0,discPhase=0,markPhase=0;
    double closeLast=0;
    static constexpr float pupilAt=56, shutAt=112, holdMs=194;
    static constexpr float liftAt=shutAt+holdMs, squeezeMs=liftAt+162;
    double squeezeAt=-1,closeExitAt=-1;
    float tension=0;
    static constexpr float reopened=.78f;
    static constexpr double centreMs=300, dozeMs=1450, openMs=82, blinkAt=136, wakeMs=560;
    double sleepAt=-1,wakeAt=-1;
    bool asleep=false;
    PupilPose sleepyGaze;

    // Trim the round pupil with a lid, tangent to the original arc at
    // both ends. The bottom can stay round while the top descends.
    struct Lid {
        float height=0,corner=0,span=0;
        void set(float pupil,float h,float rounding) {
            height=h;
            corner=std::min(h,rounding);
            float r=pupil-corner,y=h-corner;
            span=std::sqrt(std::max(0.f,r*r-y*y));
        }
        float clip(float ink,float x,float y) const {
            if(x<=span) return std::min(ink,height-y);
            // Beyond the flat part, follow the fillet until the tangent.
            if(y*span<=x*(height-corner)) return ink;
            return corner-Point{x-span,y-(height-corner)}.length();
        }
    };

    static void doubleBlink(float t,float& closure,float& reopen) {
        // A quick first blink, a beat open, then a more relaxed release.
        auto blink=[t](float start,float shut,float lift,float open) {
            float u=unit((t-lift)/(open-lift));
            return ease((t-start)/(shut-start))-ease(u+.45f*u*(1-u));
        };
        closure=blink(0,.115f,.185f,.33f)+blink(.44f,.55f,.63f,.74f);
        // A small, single expansion as the pupil reappears. End it
        // before the next closure or the gesture-driven morph.
        auto pulse=[t](float start,float peak,float end) {
            return ease((t-start)/(peak-start))-ease((t-peak)/(end-peak));
        };
        reopen=.48f*pulse(.26f,.33f,.44f)+.62f*pulse(.68f,.735f,reopened);
    }

    void wake(double now) {
        if(sleepAt<0 || wakeAt>=0) return;
        wakeAt=now;
        motion.restart();
        entered=now;
    }

    Shape source,frame;
    std::vector<float> contour;

    // Form the white and black regions from one silhouette. The original
    // white rim grows into the sclera without passing through a hairline.
    void roundPointer(float t,float inset,Point offset) {
        frame=morph(source,frame,t);
        float rim=mix(1.95f*source.scale,inset,t);
        float clean=ease(t/.38f);
        // Smooth only the intermediate outline. A symmetric kernel rounds
        // the fingertips and corners without changing either endpoint.
        int r=std::max(1,int(std::lround(source.canvasScale*2)));
        float soften=4*t*(1-t);
        contour.resize(frame.grid.size());
        for(int j=0;j<frame.h;++j) for(int i=0;i<frame.w;++i) {
            int x=frame.x+i,y=frame.y+j;
            float sum=0;
            for(int dy:{-r,0,r}) for(int dx:{-r,0,r})
                sum+=frame.at(x+dx,y+dy).outer*(dx ? 1 : 2)*(dy ? 1 : 2);
            contour[j*frame.w+i]=mix(frame.at(x,y).outer,sum/16,soften);
        }
        for(int j=0;j<frame.h;++j) for(int i=0;i<frame.w;++i) {
            Cell& c=frame.grid[j*frame.w+i];
            c.outer=contour[j*frame.w+i];
            Point p{frame.x+i-frame.center.x,frame.y+j-frame.center.y};
            c.ink=c.outer-rim+t*(p.length()-(p-offset).length());
            Pixel outline=paint(frame.color,c.ink,c.outer);
            if(clean<1) {
                Point q=source.center+Point{p.x*source.extent.x/frame.extent.x,
                                            p.y*source.extent.y/frame.extent.y};
                outline=blend(samplePixel(source,q),outline,clean);
            }
            c.pixel=outline;
        }
    }
public:
    OverviewEye()=default;
    explicit OverviewEye(unsigned seed) : motion(seed) {}
    static constexpr double idleMs=30000;
    // The lid rests on a single rendered frame. Repeated input while
    // waking must not restart the blink pair.
    bool idle(double now,bool inactive) {
        if(sleepAt<0) {
            if(!inactive || progress<1 || selecting() || squeezeAt>=0) return false;
            sleepyGaze=pose(now);
            sleepAt=now;
            asleep=false;
        }
        if(!inactive || progress<1) wake(now);
        if(wakeAt>=0) {
            if(now-wakeAt>=wakeMs) {
                sleepAt=wakeAt=-1;
                entered=now;
            }
            return true;
        }
        if(asleep) return false;
        asleep=now-sleepAt>=centreMs+dozeMs;
        return true;
    }

    // Start with the native hide, but give the two blinks room to finish
    // independently of the window activation on short transitions.
    bool selecting() const { return selectionMs>0; }
    float selectionProgress(float native,double now,double clickedMs=0,bool lastClose=false) {
        // Closing the last clone triggers a native hide. Finish the single
        // squeeze before returning to the arrow, unless overview reopens.
        if(lastClose && progress==1 && !selecting()) {
            closeExitAt=now;
            nativeProgress=1;
        }
        if(closeExitAt>=0) {
            double elapsed=now-closeExitAt;
            if(clickedMs>0 || native>nativeProgress || elapsed>=squeezeMs+80)
                closeExitAt=-1;
            else {
                nativeProgress=native;
                return std::max(native,1-ease((elapsed-squeezeMs)/80));
            }
        }
        if(clickedMs>0 && progress==1 && !selecting()) {
            selectedGaze=pose(now);
            wake(now);
            // A click can itself be the wake event. Let the selection
            // provide the two blinks after the initial quick opening.
            selectedAt=wakeAt>=0 ? std::max(now,wakeAt+openMs) : now;
            selectionMs=std::max(300.,clickedMs);
            nativeProgress=1;
        }
        if(!selecting()) return native;
        float t=unit((now-selectedAt)/selectionMs);
        if(native>nativeProgress || (native==0 && t>=1)) {
            selectionMs=0;
            closure=reopen=0;
            return native;
        }
        nativeProgress=native;
        doubleBlink(t,closure,reopen);
        return 1-ease((t-reopened)/(1-reopened));
    }
    bool active() const { return progress>0; }
    // The white disc starts shrinking as the magnet engages. The black
    // pupil changes only on a hit, and opens first on the way out.
    bool closeHover(float state,double now,bool clicked=false) {
        if(!active()) return false;
        double dt=now-closeLast;
        closeLast=now;
        bool wasSqueezing=squeezeAt>=0;
        if(progress<1 || selecting()) {
            state=0;
            squeezeAt=-1;
            tension=0;
            if(!selecting()) closure=reopen=0;
        } else if(clicked && !wasSqueezing) {
            wake(now);
            squeezePose=pose(now);
            squeezeAt=now;
            motion.interrupt(now-entered);
        }
        float disc=unit(discPhase+dt/(closeState>0 ? 92. : -128.));
        float mark=unit(markPhase+dt/(closeState==1 ? 108. : wasSqueezing ? -pupilAt : -88.));
        if(squeezeAt>=0) {
            // Don't advance an idle motion underneath the closed lid.
            entered=now;
            // The disc stays small until the lid lifts. Use the same clock
            // for both so a missed frame cannot shift the two motions apart.
            float ms=now-squeezeAt;
            auto ramp=[ms](float a,float b) {return ease((ms-a)/(b-a));};
            float lift=unit((ms-liftAt)/112);
            closure=ramp(pupilAt,shutAt)-ease(lift);
            tension=ramp(99,148)-ramp(liftAt-24,liftAt+28);
            if(ms<liftAt) state=.5f;
            else {
                disc=1-lift;
                if(ms<squeezeMs) state=0;
            }
            if(ms>=squeezeMs) squeezeAt=-1;
        }
        // Resume looking from centre instead of revealing a glance that
        // would have happened while the cross occupied the pupil.
        if(squeezeAt<0 && (discPhase==1 || disc==1) && closeState>0 && !state) {
            motion.interrupt(now-entered);
            entered=now;
        }
        bool changed=disc!=discPhase || mark!=markPhase;
        discPhase=disc;
        markPhase=mark;
        closeState=state;
        return wasSqueezing || squeezeAt>=0 || changed || disc!=float(state>0) || mark!=float(state==1);
    }
    float desktopWeight() const { return 1-ease(progress/roundAt); }
    PupilPose pose(double now) {
        if(discPhase==1) return {};
        if(selecting()) return selectedGaze.scaled(1-ease((now-selectedAt)/(.115*selectionMs)));
        if(squeezeAt>=0) return squeezePose.scaled(1-ease((now-squeezeAt)/pupilAt));
        if(sleepAt>=0) {
            float remaining=1-ease((now-sleepAt)/centreMs);
            if(wakeAt>=0) remaining*=1-ease((now-wakeAt)/openMs);
            return sleepyGaze.scaled(remaining);
        }
        if(tracking) return glance.scaled(1-ease((now-centringAt)/24));
        if(progress==1) return motion.at(now-entered);
        return held.scaled(unit((progress-roundAt)/(1-roundAt)));
    }
    Point gaze(double now) { return pose(now).position; }
    void set(float value,double now,const Shape& native) {
        value=unit(value);
        if(value==progress) return;
        if(!active()) {
            source=native;
            entered=now;
            pull=velocity=lastTarget={};
            lastMove=now;
            centreUntil=now;
            tracking=false;
        }
        if(progress==1) {
            held=pose(now);
            phase=now-entered;
        }
        if(!value) {
            motion.restart();
            sleepAt=wakeAt=-1;
            held={}; phase=0; closeState=discPhase=markPhase=0;
            squeezeAt=closeExitAt=-1; tension=closure=reopen=0;
        }
        if(value==1) entered=now-phase;
        progress=value;
    }

    bool move(const History& history,double now) {
        if(selecting()) return true;
        // Follow recent displacement with a damped spring. Filtering the
        // vector lets a reversal pass through a circle without flipping axes.
        constexpr float window=28;
        auto path=history.path(now,window);
        Point travel=path.empty() ? Point{} : Point{}-path.back();
        float distance=travel.length();

        // Leave the gaze clock alone during fine adjustments. Require a
        // stronger sweep to enter tracking than to stay in it, and bridge
        // brief gaps between reports or a change of direction.
        if(distance>=(tracking ? 6.f : 9.f)*source.canvasScale)
            centreUntil=now+72;
        bool moving=now<centreUntil;
        if(moving && !tracking) {
            glance=pose(now);
            motion.interrupt(now-entered);
            centringAt=now;
        }
        if(moving || tracking) {
            held={};
            phase=0;
            entered=now;
        }
        tracking=moving;

        // Short corrections around the magnet still flex the close mark.
        float knee=window*mix(.54f,.33f,ease(discPhase))*source.canvasScale;
        Point target=travel*(distance/(distance*distance+knee*knee));

        // Use the midpoint drive so a late report cannot retroactively
        // steer the spring for a whole frame. Skip long idle intervals.
        Point drive=mix(lastTarget,target,.5f);
        lastTarget=target;
        double elapsed=std::clamp(now-lastMove,0.,48.);
        if(elapsed>28 && !pull.dot(pull) && !velocity.dot(velocity)) elapsed=8;
        lastMove=now;
        // Exact underdamped spring step with time in natural periods / 2π.
        constexpr float damping=.70f;
        const float frequency=std::sqrt(1-damping*damping);
        float t=float(elapsed)*.074f;
        float decay=std::exp(-damping*t);
        float c=decay*std::cos(frequency*t), s=decay*std::sin(frequency*t)/frequency;
        Point error=pull-drive;
        pull=drive+error*(c+damping*s)+velocity*s;
        velocity=velocity*(c-damping*s)-error*s;
        if(pull.length()<.001f && velocity.length()<.001f) pull=velocity={};
        return tracking || pull.length()>0 || velocity.length()>0;
    }

    std::vector<Point> trail(const History& history,double now,double duration) const {
        if(progress<=roundAt) return {};
        auto path=history.trailPath(now,duration,source.canvasScale,true);
        // Keep the newest bends and trim only the distant end of fast flicks.
        float left=140*source.canvasScale;
        for(size_t i=1;i<path.size();++i) {
            Point v=path[i]-path[i-1];
            float d=v.length();
            if(d>=left) {
                path[i]=path[i-1]+v*(left/d);
                path.resize(i+1);
                break;
            }
            left-=d;
        }
        return path;
    }

    const Shape& draw(double now) {
        if(!active()) return source;
        // Both phases use the overview progress directly, including when
        // the gesture pauses, reverses or skips intermediate values.
        float roundness=unit(progress/roundAt);
        const float scale=source.canvasScale;
        const float fade=unit((progress-roundAt)/(1-roundAt));
        float shut=closure,expansion=reopen,tight=tension;
        float hover=fade;
        float upper=0,lower=0;
        bool fullWidth=squeezeAt>=0;
        if(sleepAt>=0) {
            double age=(wakeAt<0 ? now : wakeAt)-sleepAt;
            double waking=wakeAt<0 ? 0 : now-wakeAt;
            double t=age-centreMs;
            float weight=(1-ease(waking/openMs))*fade;
            // One drowsy dip, a small effort to stay awake, then the
            // upper lid gives in. The lower lid follows and settles last.
            float dip=ease(t/490),lift=ease((t-490)/225);
            upper=(.68f*dip-.22f*lift+.54f*ease((t-725)/510))*weight;
            lower=(.055f*dip-.025f*lift+.97f*ease((t-805)/(dozeMs-805)))*weight;
            // Retire a hovered close mark before dozing. The real target
            // remains clickable, and returns after the wake animation.
            hover*=1-ease(age/centreMs)*(1-ease((waking-490)/70));
            if(upper>0) {
                fullWidth=true;
                lower=std::max(shut,lower);
                shut=std::max(shut,upper);
                tight=1;
            }
            if(waking>=blinkAt && !selecting() && squeezeAt<0) {
                doubleBlink(unit((waking-blinkAt)/445),shut,expansion);
                shut*=fade;
                expansion*=fade;
            }
        }
        const float disc=ease(discPhase)*hover;
        const float cross=ease(markPhase)*hover;
        const float size=mix(1.f,13.5f/eyeRadius,disc)*scale;
        const float radius=eyeRadius*size;
        // The pupil can move past the sclera. Clip it to the same round
        // silhouette so side glances leave a crescent on the opposite side.
        // The cross grows into a full-size pupil inside the smaller disc.
        const float pupilScale=squeezeAt>=0 ? mix(size,scale,ease((now-squeezeAt)/pupilAt)) : size;
        const auto look=pose(now).scaled(1-disc);
        const float pupil=(mix(13.4f,pupilRadius,progress)+expansion)*pupilScale;
        // The inverse stretch has determinant one. A change of direction
        // passes through a circle without flipping the long axis.
        const Point strain=look.stretch;
        const float diagonal=std::sqrt(1+strain.dot(strain));
        Point offset=look.position*(PupilMotion::reach*scale);
        const float magnitude=pull.length();
        const float amount=unit(magnitude)*fade;
        const Point axis=amount>0 ? pull*(1/magnitude) : Point{1,0};
        const Point normal{-axis.y,axis.x};
        const float along=1+.72f*amount, across=1/(1+.39f*amount);
        const float lag=.40f*amount;
        // morph() brings the native artwork centre to the hotspot. Both
        // eye sizes share that origin; only the motion spring can shift it.
        const float shift=lag*eyeRadius*scale, taper=.08f*amount;
        Point centre=axis*(-shift*along);
        auto halfSpan=[&](float a,float b) {
            return radius*std::hypot(a*along,b*across*(1+taper));
        };
        float rx=halfSpan(axis.x,axis.y),ry=halfSpan(axis.y,axis.x);
        const float lidRadius=mix(pupil,(1.55f-.22f*tight)*scale,shut);
        // Count the round caps in the width: tightening only changes height.
        const float lidHalfSpan=fullWidth ? pupil-lidRadius : (pupil-2.4f*scale)*shut;
        const bool drifting=upper>lower;
        Lid top,bottom;
        if(drifting) {
            top.set(pupil,lidRadius,.56f*pupil);
            bottom.set(pupil,mix(pupil,1.33f*scale,lower),pupil);
        }
        Shape& s=frame;
        const int pad=std::ceil(eyeShadowReach*scale)+2;
        s.x=std::floor(centre.x-rx)-pad;
        s.y=std::floor(centre.y-ry)-pad;
        s.w=std::ceil(centre.x+rx)+pad+1-s.x;
        s.h=std::ceil(centre.y+ry)+pad+1-s.y;
        s.center=centre;
        s.extent={2*rx,2*ry};
        s.canvasScale=scale;
        s.scale=size;
        s.visible=s.styled=s.preserveFace=true;
        s.eyeTrail=fade;
        s.eyeLag=centre;
        s.color={};
        s.grid.resize(s.w*s.h);
        contour.resize(s.grid.size());
        // Evaluate the warp only once per pixel. Keep the pupil distance
        // separate until coverage is resolved where it meets the sclera.
        for(int j=0;j<s.h;++j) for(int i=0;i<s.w;++i) {
            Point p{float(s.x+i),float(s.y+j)};
            float outer;
            if(amount>0) {
                float x=p.dot(axis)/along+shift;
                float y=p.dot(normal)/(across*(1+taper*std::clamp(x/radius,-1.f,1.f)));
                outer=radius-std::sqrt(x*x+y*y);
                // Use the very same centre and axes for pupil and sclera.
                p=axis*x+normal*y;
            } else outer=radius-p.length();
            int k=j*s.w+i;
            // Level the lids even if interrupted during a diagonal stretch.
            Point q=p-offset;
            if(shut>0) {
                Point centred{s.x+i-centre.x,s.y+j-centre.y};
                q=mix(p,centred,shut)-offset;
                if(!drifting) q.x=std::max(0.f,std::abs(q.x)-lidHalfSpan);
            }
            if(strain.x || strain.y)
                q={(diagonal-strain.x)*q.x-strain.y*q.y,
                   (diagonal+strain.x)*q.y-strain.y*q.x};
            if(drifting) {
                float x=std::abs(q.x);
                float ink=top.clip(pupil-q.length(),x,-q.y);
                contour[k]=bottom.clip(ink,x,q.y);
            } else contour[k]=lidRadius-q.length();
            if(cross>0) {
                // Two diagonal capsules, with a soft join at the waist.
                // Interpolate distances so the pupil stays a single shape.
                float u=std::abs(p.x+p.y)*.70710678f;
                float v=std::abs(p.x-p.y)*.70710678f;
                float end=std::max(0.f,std::max(u,v)-7.15f*scale);
                float join=std::max(0.f,1.8f*scale-std::abs(u-v));
                float side=std::min(u,v)-join*join/(7.2f*scale);
                float mark=2.05f*scale-std::sqrt(end*end+side*side);
                contour[k]=mix(contour[k],mark,cross);
            }
            s.grid[k]={0,std::min(outer,contour[k]),outer};
        }
        if(roundness==1) {
            // Scale the antialias filter by the local distance gradient.
            // Even at maximum stretch each edge stays about one screen pixel wide.
            auto gradient=[](float dx,float dy) {
                return std::sqrt(std::max(.04f,.25f*(dx*dx+dy*dy)));
            };
            auto cover=[](float d,float w) {return ease(.5f+.5f*d/w);};
            for(int j=1;j<s.h-1;++j) for(int i=1;i<s.w-1;++i) {
                int k=j*s.w+i;
                Cell& cell=s.grid[k];
                float d=cell.outer;
                float dy=s.grid[k+s.w].outer-s.grid[k-s.w].outer;
                float g=gradient(s.grid[k+1].outer-s.grid[k-1].outer,dy);
                float sclera=cover(d,.99f*g);
                // Project the screen-space offset onto the warped outline.
                // Only uncovered pixels receive shadow, never the white face.
                float shadow=eyeShadow(d/g,.5f*dy/g,scale);
                float alpha=sclera+(1-sclera)*shadow*fade;
                float pw=.86f*gradient(contour[k+1]-contour[k-1],contour[k+s.w]-contour[k-s.w]);
                float white=std::max(0.f,sclera-cover(contour[k],pw));
                cell.pixel=(Pixel(255*alpha+.5f)<<24)|Pixel(255*white+.5f)*0x010101u;
            }
        }
        if(roundness<1) roundPointer(roundness,radius-pupil,offset);
        frame.textMix=source.textMix;
        frame.trailOpacity=progress<=roundAt ? desktopWeight() : 1;
        return frame;
    }
};

} // namespace trail
