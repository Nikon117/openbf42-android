// SPDX-License-Identifier: GPL-3.0-or-later
// Android test executable only. Exercise the production control switch within
// a frame, including held throttle, a new camera, death, and redeployment.
if(auto request=std::getenv("OB42_SEAT_TRANSITION")){
    const std::string reason=request;
    const float throttle=std::getenv("OB42_THROTTLE")?std::stof(std::getenv("OB42_THROTTLE")):.47f;
    const auto profile=touchProfile(w);
    const auto initial=w.respawns();
    int switches=0;
    auto run=[&](float amount=0,int key=0){
        ++frameIndex;keys={};keys.forward=amount;keys.pressed=key;
        const bool slow=key==Controls::Use&&std::getenv("OB42_MULTI_STEP");
        const double dt=slow?.13333333333333333:1./30;
        const auto before=w.frames();
        g->frame(dt,keys);ui.update(float(dt));g->finish(float(dt));
        if(slow&&!w.driving()){
            std::cout<<"CATCHUP ticks="<<w.frames()-before<<" forward="<<keys.forward<<" strafe="<<keys.strafe<<std::endl;
            demand(w.frames()-before>1&&keys.forward==0&&keys.strafe==0,"Throttle reached the next on-foot tick");
        }
        for(int i=0;i<4;++i)demand(simd::all(simd::isfinite(g->camera.columns[i])),"Non-finite camera");
    };
    auto cycle=[&]{
        if(w.driving()&&!std::getenv("OB42_FRONT")){
            w.selectCamera(VehicleCameraCommand::Cycle);++switches;
        }
    };
    auto status=[&](const char* label){
        std::cout<<"TRANSFER "<<label<<" frame="<<frameIndex<<" mounted="<<w.driving()
            <<" seated="<<g->soldier->seated()<<" alive="<<w.playerState().alive
            <<" deathCam="<<w.deathCameraActive()<<" respawns="<<w.respawns()
            <<" outside="<<w.combatAreaState().elapsed()<<" switches="<<switches<<std::endl;
    };
    phase="transfer";
    for(int n=0;n<25;n++){if(n==0||n==15)cycle();run(throttle);}
    demand(w.drivenModel()==id&&w.playerState().alive,"Lost control before transition");
    if(std::getenv("OB42_SWAP")){
        run(throttle,Controls::Seat);
        for(int i=0;i<33;++i)run(throttle);
        demand(w.drivenModel()==id&&w.seatNumber().value_or(1)>1,"No secondary seat");
        cycle();
    }
    if(std::getenv("OB42_BOARD")){
        demand(bool(g->bots),"Passenger test needs bots");
        const auto station=size_t(std::stoul(std::getenv("OB42_BOARD")));
        auto ids=vehicleControlObjectIds(graph);
        auto it=std::find_if(ids.begin(),ids.end(),[&](auto s){return size_t(s.first)==station;});
        for(auto [seat,node]:ids)std::cout<<"POSITION seat="<<seat<<" node="<<node<<std::endl;
        demand(it!=ids.end(),"Missing passenger test station");
        demand(w.occupiedControlNode()!=it->second,"Selected the human station");
        auto entry=vehicleEntryPoint(graph,it->second);
        demand(bool(entry),"Missing passenger contact");
        bool entered=false;
        for(size_t n=0;n<g->bots->botCount()&&!entered;++n){
            auto& bot=g->bots->bot(n);
            if(!bot.player.alive||bot.player.team!=w.playerState().team||!bot.soldier()||bot.soldier()->seated())continue;
            bot.soldier()->state().object.setPhysicsPosition(graph.nodes[*entry]->object.worldPosition());
            entered=g->bots->auditBotVehicleEntry(n,id,it->second);
        }
        demand(entered,"No AI occupant available");
        const auto human=w.occupiedControlNode();
        const int occupied=int(station)+1;
        demand(!w.canSelectSeatNumber(occupied)&&w.nextSeatNumber(1)!=occupied&&
               w.nextSeatNumber(-1)!=occupied,"A bot-occupied seat was offered to the player");
        keys={};keys.seatRequest=occupied;
        g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
        demand(w.drivenModel()==id&&w.occupiedControlNode()==human,"A numbered switch stole a bot seat");
        std::cout<<"OCCUPIED blocked="<<occupied<<" driver="<<w.seatNumber().value_or(0)
                 <<" previous="<<w.nextSeatNumber(-1)<<" next="<<w.nextSeatNumber(1)<<std::endl;
        status("passenger");
    }
    const auto localSeat=*w.occupiedControlNode();
    status("before");
    if(reason=="exit"){
        phase="exit";
        for(int attempt=0;attempt<3&&w.driving();++attempt){
            run(throttle,Controls::Use);
            if(w.driving())for(int i=0;i<33;++i)run(throttle);
        }
        status("exit");
        demand(w.playerState().alive&&!w.driving()&&!g->soldier->seated(),"No living exit");
        demand(touchProfile(w)==Foot,"Infantry control did not resume");
        Controls fresh;fresh.forward=1;fresh.strafe=-1;
        const auto onFoot=fresh.sample(w).soldier;
        demand(onFoot.forward==1&&onFoot.strafe==-1,"New on-foot input was lost");
        for(int i=0;i<45;++i)run(i<20?throttle:0);
    }else{
        phase="death";
        const auto original=w.combatAreaSettings();
        if(reason=="death"){
            auto& actor=*g->soldier;
            w.damageSoldier(actor,100000.f,actor.state().object.worldPosition(),{});
        }else{
            auto area=original;
            if(reason=="area"){
                // Enclose a small, unoccupied part of the terrain. Keep the
                // original damage target and server update order.
                area.minimum={-512,-512};area.size={1,1};area.useActiveArea=true;
            }else{
                auto& body=w.dynamics(id);
                auto p=graph.nodes.front()->object.worldPosition();
                p.x=-20;p.y+=150;
                graph.nodes.front()->object.setPhysicsPosition(p);body.body.linear.position=p;
                body.body.linear.velocity={-1,0,0};
            }
            const bool full=std::getenv("OB42_FULL_DELAY");
            if(!full){area.timeAllowed=1;area.damagePerSecond=400;}
            w.configureCombatArea(area);
            std::cout<<"BOUNDARY grace="<<int(area.timeAllowed)<<" damage="<<area.damagePerSecond
                <<" naturalTiming="<<full<<" moved="<<(reason!="area")<<std::endl;
            const auto outside=graph.nodes.front()->object.worldPosition();
            for(int i=0;i<2400&&w.playerState().alive;++i){
                if(i%17==0)cycle();
                if(full&&reason=="edge"&&w.driving()){
                    // Keep the test plane clear of the ground. The map's own
                    // combat-area clock, damage, death and respawn still run.
                    auto& physics=w.dynamics(id).body.linear;
                    graph.nodes.front()->object.setPhysicsPosition(outside);
                    physics.position=outside;physics.velocity={0,0,0};
                }
                run(throttle);
            }
            demand(w.combatAreaState().elapsed()>=float(area.timeAllowed),"Death before boundary timer elapsed");
        }
        status("death");
        w.configureCombatArea(original);
        demand(!w.playerState().alive&&!w.driving()&&w.deathCameraActive(),"Death did not transfer control");
        if(reason!="death")demand(w.combatAreaState().elapsed()>0,"Expected combat-area damage");
        if(std::getenv("OB42_TAKEOVER")){
            phase="takeover";
            demand(bool(g->bots),"Takeover needs bots");
            auto entry=vehicleEntryPoint(graph,localSeat);demand(bool(entry),"No takeover entry");
            bool claimed=false;
            for(size_t n=0;n<g->bots->botCount()&&!claimed;++n){
                auto& bot=g->bots->bot(n);
                if(!bot.player.alive||bot.player.team!=w.playerState().team||!bot.soldier()||bot.soldier()->seated())continue;
                bot.soldier()->state().object.setPhysicsPosition(graph.nodes[*entry]->object.worldPosition());
                claimed=g->bots->auditBotVehicleEntry(n,id,localSeat);
                if(claimed)demand(bot.controlledObject()==&graph.nodes[localSeat]->object,"Bot lost its own seat");
            }
            demand(claimed,"Bot could not claim released seat");
            demand(!w.driving()&&w.deathCameraActive(),"Takeover stole the human death camera");
            status("taken");
        }
        phase="respawn";
        for(int i=0;i<1580&&!w.playerState().alive;++i){
            if(i%30==0)for(const auto& p:w.spawnMenuGroups())if(p.team==int(f.team)&&p.active&&w.chooseSpawnGroup(p.id)){ui.spawn.close();break;}
            run();
        }
        status("respawn");
        demand(w.playerState().alive&&!w.deathCameraActive()&&w.respawns()>initial,"No respawn after death camera");
        for(int i=0;i<100;++i)run();
    }
    draw();
    std::cout<<"TRANSITION_OK model="<<target<<" scenario="<<reason<<" profile="<<profile<<" throttle="<<throttle
             <<" switches="<<switches<<" frames="<<frameIndex+1<<" respawns="<<w.respawns()<<std::endl;
    return 0;
}
