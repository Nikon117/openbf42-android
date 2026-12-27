// SPDX-License-Identifier: GPL-3.0-or-later
// Observe actual scene physics in both the driven and unattended traversal.
// The observer never alters a force, a velocity, or a pose.
if(const char* scenario=std::getenv("OB42_FLOAT_TRACE")){
    const std::string mode=scenario;
    const bool driven=mode!="unoccupied";
    auto& subject=w.dynamics(id);
    auto& hierarchy=subject.graph;
    if(driven){
        auto entry=testEntryDoor(hierarchy);
        demand(entry.has_value(),"No vehicle entrance");
        for(int a=0;a<4&&!w.driving();++a){
            auto pose=g->soldier->state().object.worldTransform();
            pose.columns[3].xyz=hierarchy.nodes[*entry]->object.worldPosition();
            g->soldier->relocateLiving(pose);tick(Controls::Use);for(int n=0;n<15;++n)tick();
        }
        demand(w.drivenModel()==id,"Could not enter floating vehicle");
    }
    unsigned samples=0;
    std::ofstream log(std::string(argv[1])+"/motion.txt");
    log.precision(10);
    auto vec=[&](V3 v){log<<" "<<v.x<<" "<<v.y<<" "<<v.z;};
    const auto& params=subject.parameters;
    std::cout<<"FLOAT_CONTROL "<<target<<" profile="<<touchProfile(w)<<" lift="<<hasVerticalControls(w)<<std::endl;
    log<<"SETUP "<<target<<" "<<mode<<" "<<params.mass<<" "<<params.drag<<" "<<params.gravity;
    vec(params.inertiaModifier);vec(params.wind);log<<"\n";
    for(size_t j=0;j<hierarchy.model.nodes.size();++j){
        if(auto* part=subject.componentFloater(j)){
            const auto& node=hierarchy.model.nodes[j];
            const auto& parent=hierarchy.model.nodes.at(node.parent);
            log<<"FLOAT "<<j<<" "<<node.name<<" "<<parent.name<<" "<<part->hullHeight<<" "<<part->minLift<<" "<<part->maxLift;
            log<<" "<<(node.properties.count("setdragmodifier")?node.properties.at("setdragmodifier"):"default")
               <<" "<<(parent.properties.count("drag")?parent.scalar("drag"):node.parent==0?params.drag:0.f)
               <<" "<<(parent.properties.count("mass")?parent.scalar("mass"):node.parent==0?params.mass:1.f);
            if(auto box=hierarchy.physicsBounds(node.parent))vec(box->maximum-box->minimum);
            vec(hierarchy.nodes[j]->object.worldPosition()-w.modelWorld(id,0).columns[3].xyz);log<<"\n";
        }
    }
    const auto original=subject.beforeRootStep;
    subject.beforeRootStep=[&](VehicleDynamics& body,float dt){
        if(original)original(body,dt);
        ++samples;
        log<<"STEP "<<samples<<" "<<w.frames()<<" "<<body.body.sleepiness<<" "<<dt;
        vec(body.body.linear.position);vec(body.body.linear.velocity);vec(body.body.linear.acceleration);
        vec(body.body.angular.velocity);vec(body.body.angular.acceleration);
        log<<" "<<body.parameters.immersion<<"\n";
    };
    const int count=std::getenv("OB42_FLOAT_STEPS")?std::stoi(std::getenv("OB42_FLOAT_STEPS")):720;
    const int hz=std::getenv("OB42_FLOAT_HZ")?std::stoi(std::getenv("OB42_FLOAT_HZ")):30;
    const auto start=w.modelWorld(id,0).columns[3].xyz;
    int n=0;
    for(;n<count&&!w.modelRemoved(id)&&(!driven||w.drivenModel()==id);++n){
        keys={};
        const float time=float(n)/hz;
        if(mode=="lift"){
            if(time>=2&&time<6)keys.held=Controls::Jump;
            if(time>=10&&time<16)keys.held=Controls::Crouch;
            if(time>=19&&time<22)keys.held=Controls::Jump;
        }
        if(mode=="flight"||mode=="forward"){
            keys.forward=time<1?0:1;
            if(mode=="flight"){
                keys.gyroMode=1;keys.flightReady=true;keys.autoCenter=false;
                if(time>=3&&time<9)keys.flightPitch=.8f;
                if(time>=13&&time<20)keys.flightPitch=-.8f;
                if(time>=20&&time<23)keys.flightYaw=.6f;
            }
        }
        if(mode=="switch"&&n&&n%(hz*4)==0)w.selectCamera(VehicleCameraCommand::Cycle);
        g->frame(1./hz,keys);ui.update(1.f/hz);
        if(w.modelRemoved(id)||(driven&&!w.driving())){g->finish(1.f/hz);break;}
        const auto m=w.modelWorld(id,0);
        auto pos=m.columns[3].xyz;
        demand(simd::all(simd::isfinite(pos))&&simd::all(simd::isfinite(subject.body.linear.velocity)),"Nonfinite vehicle motion");
        log<<"FRAME "<<n<<" "<<w.frames()<<" "<<samples<<" "<<(driven?int(w.vehicleCameraMode()):0);
        vec(pos);vec(subject.body.linear.velocity);vec(subject.body.angular.velocity);
        vec(m.columns[2].xyz);vec(g->camera.columns[3].xyz);vec(g->camera.columns[2].xyz);
        log<<" "<<g->terrain.waterLevelAt(pos)<<" "<<g->terrain.heightAt(pos.x,pos.z)<<"\n";
        if(mode=="lift"&&n%(std::max(1,hz/5))==0){
            for(size_t j=0;j<hierarchy.model.nodes.size();++j)if(hierarchy.model.nodes[j].type=="engine")
                log<<"ENGINE "<<n<<" "<<hierarchy.model.nodes[j].name<<" "<<subject.engineState(j).rpm<<"\n";
        }
        if(n%hz==0)draw();
        if(n==hz*2||n==hz*7||n==hz*14)photo("float"+std::to_string(n/hz));
        g->finish(1.f/hz);
    }
    subject.beforeRootStep=original;
    log.close();
    demand(log.good()&&n>0,"No vehicle motion samples");
    std::cout<<"FLOAT_TRACE "<<target<<" "<<mode<<" frames="<<n<<" steps="<<samples<<" start="<<start.y
             <<" removed="<<w.modelRemoved(id)<<" destroyed="<<w.modelDestroyed(id)<<std::endl;
    return 0;
}
