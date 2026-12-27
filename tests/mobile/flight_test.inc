// SPDX-License-Identifier: GPL-3.0-or-later
// Deterministic flight controls in a live map. Keep motion readings distinct
// from the physical vehicle's response to throttle, wind and ground contact.
// Real player throttle/attitude inputs. Never move the plane, inject a
// velocity, reset damage or change its authored engine in this test.
if(const auto args=std::getenv("OB42_PARK_TAKEOFF")){
    demand(touchProfile(w)==Flight,"Expected an airborne control profile");
    const float strength=std::stof(args);
    const int begin=std::getenv("OB42_UP_AT")?std::stoi(std::getenv("OB42_UP_AT")):210;
    const auto start=w.modelWorld(id,0).columns[3].xyz;
    demand(start.y-g->terrain.heightAt(start.x,start.z)<12,"Test must start on runway");
    w.selectCamera(VehicleCameraCommand::Chase);
    const auto direction=w.modelWorld(id,0).columns[2].z>0?1.f:-1.f;
    float maxHeight=0,highestSpeed=0,lift=-1,drift=0;
    int duration=0;
    for(;duration<930&&w.driving();++duration){
        const auto pose=w.modelWorld(id,0);
        const auto nose=pose.columns[2].xyz;
        auto& body=w.dynamics(id);
        const auto pitch=std::asin(std::clamp(float(nose.y),-1.f,1.f));
        keys={};keys.forward=1;keys.gyroMode=1;keys.flightReady=true;
        keys.autoCenter=std::getenv("OB42_NATIVE_FLIGHT")==nullptr;
        if(duration>=begin){
            const auto rate=simd_dot(body.body.angular.velocity,pose.columns[0].xyz);
            keys.flightPitch=std::clamp(strength*(.225f-pitch+rate*.4f)*5.f,-1.f,1.f);
        }
        g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
        const auto point=w.modelWorld(id,0).columns[3].xyz;
        const float height=point.y-start.y;
        const float length=direction*(point.z-start.z);
        const float speed=simd_length(body.body.linear.velocity);
        if(lift<0)drift=std::max(drift,std::abs(point.x-start.x));
        maxHeight=std::max(maxHeight,height);
        highestSpeed=std::max(highestSpeed,speed);
        if(lift<0&&height>6)lift=length;
        if(duration%90==0){
            std::cout<<"FLY "<<duration<<" height="<<height<<" length="<<length<<" lateral="<<drift
                     <<" speed="<<speed<<" pitch="<<pitch<<" input="<<keys.flightPitch<<std::endl;
            draw();
        }
        if(duration==30)photo("runway");
        if(height>75&&length>440){photo("climb");break;}
        if(length>3072&&maxHeight<6)break;
    }
    std::cout<<"TAKEOFF "<<target<<" direction="<<(direction>0?"N":"S")<<" frames="<<duration
             <<" height="<<maxHeight<<" speed="<<highestSpeed<<" lift="<<lift<<" drift="<<drift<<std::endl;
    demand(w.driving()&&lift>=0&&lift<3072&&maxHeight>20,"Plane did not climb from the assigned runway");
    return 0;
}
if(const char* mode=std::getenv("OB42_FLIGHT_RUN")){
    demand(touchProfile(w)==Flight,"Flight profile required");
    const std::string sequence=mode;
    const bool raw=std::getenv("OB42_NATIVE_FLIGHT")!=nullptr;
    const bool touchOnly=std::getenv("OB42_TOUCH_FLIGHT")!=nullptr;
    keys.autoCenter=!raw;
    std::cout<<"FLIGHT_SETTING auto="<<keys.autoCenter<<" touch="<<touchOnly<<std::endl;
    {
        Controls probe;
        probe.gyroMode=1;probe.flightReady=true;probe.flightYaw=.21f;probe.flightPitch=-.12f;probe.flightRoll=.32f;
        probe.sample(w);probe.yawTrim=.45f;probe.trimPause=27;probe.autoCenter=false;
        auto direct=probe.sample(w).aircraft;
        demand(direct.yaw==.21f&&direct.pitch==-.12f&&direct.roll==.32f,"Native motion input changed");
        demand(!probe.flightBody&&!probe.yawTrim&&!probe.trimPause,"Old trim leaked into native flight");
        probe.held=Controls::FreeLook;
        auto look=probe.sample(w).aircraft;
        demand(!look.yaw&&!look.pitch&&!look.roll,"Free look leaked steering");
        probe.held=0;probe.autoCenter=true;
        probe.sample(w);
        demand(probe.flightBody&&probe.yawTrim==0,"Assisted mode did not resume cleanly");
        Controls touch;
        touch.dx=1;touch.sample(w);touch.dx=0;touch.sample(w);
        demand(touch.flightBody&&touch.touchPiloting,"Release at idle canceled leveling");
        touch.autoCenter=false;touch.sample(w);
        demand(!touch.flightBody&&!touch.touchPiloting,"Native touch retained feedback");
    }
    std::cout<<"PROFILE lift="<<tiltingLift(w)<<" root="<<w.occupiedControlNode().value_or(999)<<std::endl;
    for(auto& part:w.modelDefinition(id).nodes)if(part.type=="engine"){
        const auto v=part.model.columns[2].xyz;
        std::cout<<"ENGINE_AXIS "<<v.x<<" "<<v.y<<" "<<v.z<<std::endl;
    }
    if(std::getenv("OB42_AIRBORNE")){
        // Place the test craft clear of the runway; leave the normal flight
        // simulation and all input mapping in effect for the whole trace.
        const auto pose=w.modelWorld(id,0);auto point=pose.columns[3].xyz;point.y+=220;
        auto& live=w.dynamics(id);live.graph.nodes.front()->object.setPhysicsPosition(point);
        live.body.linear.position=point;live.body.linear.velocity=pose.columns[2].xyz*65;
    }
    auto forward=[&]{return w.modelWorld(id,0).columns[2].xyz;};
    auto heading=[&]{auto d=forward();return std::atan2(d.x,d.z)*57.29577951f;};
    auto pitch=[&]{return std::asin(std::clamp(forward().y,-1.f,1.f))*57.29577951f;};
    float initialHeight=w.modelWorld(id,0).columns[3].y,last=heading(),total=0,maximum=0,ascent=0;
    float initialPitch=pitch();
    unsigned ticks=0;
    const int duration=std::getenv("OB42_LONG_TILT")?900:360;
    for(int frame=0;frame<duration&&w.driving();++frame){
        keys.forward=1;keys.flightRoll=keys.flightYaw=keys.flightPitch=0;
        if(sequence!="disabled"){
            keys.gyroMode=1;keys.flightReady=true;
            // These camera deltas must not steer the aircraft.
            keys.gyroX=.45f;keys.gyroY=-.17f;
            keys.dx=sequence=="bank"&&frame>=150&&frame<160?6.f:0;
            if(frame>=150&&frame<185){
                if(sequence=="roll-right")keys.flightRoll=.3f;
                if(sequence=="roll-left")keys.flightRoll=-.3f;
                if(sequence=="right")keys.flightYaw=.3f;
                if(sequence=="left")keys.flightYaw=-.3f;
                if(sequence=="up")keys.flightPitch=-.3f;
                if(sequence=="down")keys.flightPitch=.3f;
            }
        }
        if(touchOnly){
            keys.gyroMode=0;keys.flightReady=false;
            keys.dx=frame>=150&&frame<170?(sequence=="roll-left"?-1.5f:1.5f):0;
        }
        auto sample=keys;
        auto axes=sample.sample(w).aircraft;
        if(raw&&frame>=185)demand(!axes.roll&&!axes.pitch&&!axes.yaw,"Native mode corrected a released axis");
        demand(std::isfinite(axes.roll)&&std::abs(axes.yaw)<=1&&std::abs(axes.pitch)<=1,"Invalid feedback channel");
        g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
        const float now=heading();
        total+=std::remainder(now-last,360.f);last=now;
        maximum=std::max(maximum,std::abs(total));
        ascent=std::max(ascent,w.modelWorld(id,0).columns[3].y-initialHeight);
        const auto pose=w.modelWorld(id,0);
        const auto velocity=w.dynamics(id).body.angular.velocity;
        if(frame%30==29||frame==184||frame==159)
            std::cout<<"ATTITUDE frame="<<frame<<" yaw="<<axes.yaw<<" pitch="<<axes.pitch<<" headingDelta="<<total
                     <<" pitchDelta="<<pitch()-initialPitch<<" height="<<ascent
                     <<" bank="<<std::atan2(pose.columns[0].y,pose.columns[1].y)*57.29577951f
                     <<" roll="<<axes.roll<<" rateZ="<<simd_dot(velocity,pose.columns[2].xyz)
                     <<" rateY="<<simd_dot(velocity,pose.columns[1].xyz)<<" rateX="<<simd_dot(velocity,pose.columns[0].xyz)<<std::endl;
        ++ticks;
    }
    std::cout<<"FLIGHT_RUN "<<target<<" mode="<<sequence<<" ticks="<<ticks<<" heading="<<total
             <<" maxHeading="<<maximum<<" climb="<<ascent<<" pitch="<<pitch()-initialPitch<<std::endl;
    return 0;
}
