// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone Android test driver. The application does not compile this file.
static void checkFeedbackDistance(){
    GameHaptics feedback;
    feedback.begin();feedback.fire();
    demand(!feedback.frame.fire,"Disabled shot feedback");
    feedback.enabled=true;feedback.fire();
    demand(feedback.frame.fire&&!feedback.frame.mounted,"Missing small-arms feedback");
    feedback.fire(true);feedback.fire();
    demand(feedback.frame.mounted,"Mounted report lost precedence");
    feedback.begin();
    demand(!feedback.frame.fire&&!feedback.frame.mounted,"Feedback repeated on idle frame");
    std::cout<<"FIRE_FEEDBACK_OK idle=1 off=1 mounted=1"<<std::endl;
}
static void checkGyro(JeepLiveWorld& w,unsigned expected){
    auto magnitude=[&](float gyroGain,float touchGain,int mode,bool swipe){
        Controls c;c.gyroMode=mode;c.gyroSensitivity.fill(.41f);c.sensitivity.fill(.59f);
        c.gyroSensitivity[expected]=gyroGain;c.sensitivity[expected]=touchGain;
        if(swipe){c.dx=.25f;c.dy=.25f;}
        else if(expected==4){c.flightReady=true;c.flightYaw=.05f;c.flightPitch=.05f;}
        else{c.gyroX=.25f;c.gyroY=.25f;}
        auto neutral=c;
        auto input=c.sample(w);
        demand(c.gyroX==0&&c.gyroY==0,"Input was consumed twice");
        if(expected==4&&!swipe){
            // Isolate the requested change from the simultaneous automatic
            // correction of the vehicle's existing angular velocity and bank.
            neutral.flightYaw=neutral.flightPitch=0;
            const auto trim=neutral.sample(w).aircraft;
            demand(input.aircraft.roll==trim.roll,"Attitude changed manual roll");
            return std::max(std::abs(input.aircraft.yaw-trim.yaw),std::abs(input.aircraft.pitch-trim.pitch));
        }
        auto& v=input.landSea;
        return std::max({std::abs(v.lookX),std::abs(v.lookY),std::abs(v.pitch),std::abs(v.roll),
            std::abs(input.soldier.mouseX),std::abs(input.soldier.mouseY)});
    };
    if(expected==4){
        Controls axes;axes.gyroMode=1;axes.gyroX=8;axes.gyroY=-6;
        axes.flightYaw=.5f;axes.flightPitch=-.5f;axes.flightRoll=.5f;
        auto unready=axes.sample(w).aircraft;
        demand(!unready.yaw&&!unready.pitch&&!unready.roll,"Steering before calibration");
        axes.flightReady=true;axes.flightRoll=0;
        const bool rotor=tiltingLift(w);
        axes.flightYaw=.375f;axes.flightPitch=-.25f;
        auto baseline=axes;baseline.flightYaw=baseline.flightPitch=0;
        auto centered=baseline;const auto ref=centered.sample(w).aircraft;
        const float level=ref.roll;
        for(float sign:{-1.f,1.f}){
            auto test=baseline;test.flightRoll=sign*.375f;
            const auto bank=test.sample(w).aircraft;
            demand((bank.roll-level)*sign>0,"Bank direction or response missing");
            demand(bank.yaw==ref.yaw&&bank.pitch==ref.pitch,"Bank changed yaw or pitch");
            test=baseline;test.flightYaw=sign*.375f;test.flightPitch=-.25f;test.flightRoll=sign*.375f;
            const auto combined=test.sample(w).aircraft;
            demand(combined.roll==bank.roll&&(combined.yaw-ref.yaw)*sign>0&&combined.pitch<ref.pitch,"Concurrent flight axes conflict");
            auto opposite=baseline;opposite.flightRoll=-sign;opposite.dx=sign*2;
            demand(opposite.sample(w).aircraft.roll*sign>0,"Opposing tilt overrode swipe");
        }
        for(int n=0;n<3;++n){
            auto f=axes.sample(w).aircraft;
            demand((rotor?f.yaw>0&&f.pitch<0:f.yaw==.375f&&f.pitch==-.25f)&&f.roll==level,"Held flight tilt coupled to roll or consumed");
        }
        axes.flightYaw=-.375f;axes.flightPitch=.25f;
        auto left=axes.sample(w).aircraft;
        demand((rotor?left.yaw<0&&left.pitch>0:left.yaw==-.375f&&left.pitch==.25f)&&left.roll==level,"Reversed angular channel");
        axes.flightRoll=-.4f;axes.strafe=1;auto manual=axes.sample(w).aircraft;
        demand(manual.yaw==1,"Manual yaw lost precedence");
        axes.strafe=0;axes.held=Controls::FreeLook;
        auto look=axes.sample(w).aircraft;
        demand(!look.yaw&&!look.pitch&&!look.roll,"Free look changed flight");
        axes.held=0;axes.flightRoll=0;axes.flightYaw=0;axes.flightPitch=0;axes.dx=2;
        auto swipe=axes.sample(w).aircraft;
        demand(swipe.roll>0&&(rotor||(!swipe.yaw&&!swipe.pitch)),"Swipe roll lost or coupled");
        axes.gyroMode=0;axes.flightYaw=1;axes.flightPitch=1;axes.flightRoll=1;
        auto off=axes.sample(w).aircraft;
        demand(!off.yaw&&!off.pitch&&!off.roll,"Gyro disabled but still steering");
        std::cout<<"FLIGHT_TILT yaw=1 pitch=1 held=1 tiltRoll=1 isolated=1 concurrent=1 buttons=1 freeLook=1 swipe=1 off=1"<<std::endl;
    }else{
        Controls axes;axes.gyroMode=1;axes.flightYaw=1;axes.flightPitch=-1;axes.flightRoll=1;axes.flightReady=true;
        auto i=axes.sample(w);
        demand(!i.soldier.mouseX&&!i.soldier.mouseY&&!i.landSea.lookX&&!i.landSea.lookY,"Flight bled into other input");
    }
    auto a=magnitude(.5f,1,1,false),b=magnitude(1,1,1,false),c=magnitude(2,1,1,false);
    auto t=magnitude(.7f,1,1,true);
    std::cout<<"GAIN slot="<<expected<<" half="<<a<<" normal="<<b<<" double="<<c<<" touch="<<t<<std::endl;
    demand(b>0&&std::abs(a*2-b)<.0001f&&std::abs(b*2-c)<.0001f,"Wrong gyro gain or slot");
    demand(t>0&&t==magnitude(2.7f,1,1,true)&&b==magnitude(1,2.8f,1,false),"Touch/gyro coupling");
    demand(magnitude(1,1,0,false)==0,"Gyro off bypassed");
    demand(magnitude(1,1,2,false)==(expected==1?b:0),"Aim-only mode mismatch");
}
static void checkFeedbackRound(Match& game){
    auto& w=*game.world;
    const auto profile=touchProfile(w);
    checkGyro(w,profile==Foot?0:profile==Fixed?3:profile==Flight?4:2);
    auto& h=game.haptics;h.enabled=true;
    unsigned shots=0,primary=0,secondary=0,notifications=0;
    auto previous=w.weaponEvent;
    w.weaponEvent=[&](const VehicleWeaponEvent& event){
        if(event.kind==VehicleWeaponEvent::Kind::Blast)++notifications;
        previous(event);
    };
    auto tick=[&](int input=0){
        Controls c;c.held=c.pressed=input;
        game.frame(1./30,c);
        if(h.frame.fire){
            demand(h.frame.mounted==(profile!=Foot),"Incorrect shot vibration profile");
            ++shots;
        }
        game.finish(1.f/30);
        return h.frame.fire;
    };
    for(int i=0;i<24;++i)tick();
    demand(shots==0,"Local fire on idle input");
    if(profile==Foot){
        tick(Controls::Alt);
        for(int i=0;i<8;++i)tick();
        auto* inv=w.soldierInventory();
        if(inv&&inv->selectedItem()&&inv->selectedItem()->zoom().zoomed()){
            checkGyro(w,1);tick(Controls::Alt);
            for(int i=0;i<8;++i)tick();
        }
    }
    const auto before=w.weaponShots();
    for(int n=0;n<30;++n)primary+=tick(Controls::Fire);
    for(int n=0;n<27;++n)tick();
    if(profile!=Foot)for(int n=0;n<35;++n)secondary+=tick(Controls::Alt);
    for(int n=0;n<85;++n)tick();
    const auto realized=w.weaponShots()-before;
    w.weaponEvent=previous;
    std::cout<<"FEEDBACK profile="<<profile<<" primary="<<primary<<" secondary="<<secondary
             <<" firedFrames="<<shots<<" objects="<<realized<<" blasts="<<notifications
             <<std::endl;
    if(realized)demand(shots>0,"No fire feedback");
    demand(shots>0||std::getenv("OB42_PASSIVE"),"No local shot in this scene");
    h.begin();
    VehicleWeaponEvent e;e.kind=VehicleWeaponEvent::Kind::Impact;
    e.world=game.camera;e.effect="e_explgas";game.present(e);
    demand(!h.frame.fire&&!h.frame.mounted,"Plain impact caused vibration");
    e.kind=VehicleWeaponEvent::Kind::Blast;e.blastRadius=3;
    for(float distance:{0.f,15.f,50.f,100.f,150.f,220.f,1200.f}){
        h.begin();e.world=game.camera;e.world.columns[3].x+=distance;game.present(e);
        demand(!h.frame.fire&&!h.frame.mounted,"Explosion caused vibration");
        h.fire(true);game.present(e);
        demand(h.frame.fire&&h.frame.mounted,"Explosion canceled the local shot");
    }
    std::cout<<"NO_BLAST_VIBRATION distances=7"<<std::endl;
    std::cout<<"FEEDBACK_OK profile="<<profile<<std::endl;
}
