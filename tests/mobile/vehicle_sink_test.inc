// SPDX-License-Identifier: GPL-3.0-or-later
// Observe natural ship and cargo lifetimes in an ordinary match. Only the
// hull receives test damage. All mounted objects use the real environment.
if(argc>6&&std::string(argv[6])=="sink"){
    auto& w=*g->world;
    demand(!it->vehiclePark,"Use an original scenario for sinking");
    auto tick=[&]{
        keys={};g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
    };
    for(int i=0;i<300&&!w.playerState().alive;++i)tick();
    demand(w.playerState().alive,"No live human player");
    const char* spec=std::getenv("OB42_VESSELS");
    demand(spec,"Missing vessel selection");
    std::set<std::string> requested;
    std::istringstream vessels(spec);
    for(std::string key;vessels>>key;)requested.insert(canonical(key));
    std::vector<size_t> ships;
    for(size_t i=0;i<w.modelCount();++i)if(requested.count(w.modelDefinition(i).name))ships.push_back(i);
    demand(!ships.empty(),"No source ship was placed");
    struct Record {size_t host,id;bool held,dead,gone;float hp;};
    std::vector<Record> targets;
    for(auto host:ships){
        auto& body=w.dynamics(host);
        const auto& model=w.modelDefinition(host);
        auto* armor=body.armorFor(0);
        demand(armor&&!armor->destroyed,"Ship not alive");
        auto spawner=model.spawnPlacement;
        std::cout<<"SHIP "<<host<<" "<<model.name<<" hp="<<armor->hitpoints<<" critical="<<armor->parameters.criticalDamage
                 <<" wreck="<<armor->parameters.timeToLiveAfterDeath
                 <<" delay="<<(spawner?spawner->definition.minDelay:-1.f)<<"/"<<(spawner?spawner->definition.maxDelay:-1.f)<<std::endl;
        targets.push_back({host,host,false,false,false,armor->hitpoints});
        for(size_t j=0;j<w.modelCount();++j){
            auto& load=w.dynamics(j);if(load.heldBy!=&body)continue;
            auto* a=load.armorFor(0);
            auto& child=w.modelDefinition(j);
            const auto floats=std::count_if(child.nodes.begin(),child.nodes.end(),[](auto& n){return n.type=="floatingbundle";});
            std::cout<<"LOAD "<<host<<" "<<j<<" "<<child.name<<" floaters="<<floats
                     <<" hp="<<(a?a->hitpoints:-1)<<" waterDamage="<<(a&&a->parameters.damageFromWater)
                     <<" loss="<<(a?a->parameters.hpLostWhileDamageFromWater:0)
                     <<" delay="<<(a?a->parameters.waterDamageDelay:0)
                     <<" deepDamage="<<(a&&a->parameters.damageFromDeepWater)
                     <<" unusedTTL="<<(child.spawnPlacement?child.spawnPlacement->definition.timeToLive:-1.f)
                     <<" unusedRate="<<(child.spawnPlacement?child.spawnPlacement->definition.damageWhenLost:0.f)
                     <<" spawnSlot="<<(child.spawnPlacement?child.spawnPlacement->name:"-")<<std::endl;
            targets.push_back({host,j,true,false,false,a?a->hitpoints:-1});
        }
    }
    demand(targets.size()>ships.size(),"Expected an actual carried vehicle");
    const bool gradual=std::getenv("OB42_SINK_CRITICAL");
    const bool control=std::getenv("OB42_SINK_CONTROL");
    const auto start=w.frames();
    const auto last=std::stoul(argv[5]);
    const size_t initial=w.modelCount();
    size_t tail=initial;
    for(unsigned step=0;step<=last;++step){
        if(step==5&&!control)for(size_t i:ships){
            auto& d=w.dynamics(i);auto* a=d.armorFor(0);
            float remaining=gradual?std::max(1.f,.6f*a->parameters.criticalDamage):0.f;
            w.damageVehicle(d,0,a->hitpoints-remaining+.01f,w.modelWorld(i,0).columns[3].xyz,{});
            std::cout<<"HIT "<<i<<" hp="<<a->hitpoints<<" destroyed="<<d.destroyed()<<std::endl;
        }
        if(step)tick();
        for(auto& r:targets){
            const auto i=r.id;
            auto& d=w.dynamics(i);
            auto* a=d.armorFor(0);
            const bool held=w.modelHeldBySpawner(i),dead=d.destroyed(),gone=d.removed();
            const float hp=a?a->hitpoints:-1;
            if(!step||step%30==0||step==last||held!=r.held||dead!=r.dead||gone!=r.gone||hp!=r.hp){
                auto q=w.modelWorld(i,0).columns[3].xyz;
                float water=g->terrain.waterLevelAt(q);
                std::cout<<"WATER "<<w.frames()-start<<" "<<r.host<<" "<<i<<" "<<w.modelDefinition(i).name
                         <<" height="<<q.y-water<<" hp="<<hp<<" critical="<<(a&&a->critical)
                         <<" wet="<<(a&&a->collisionWithWater)<<" held="<<held<<" dead="<<dead<<" gone="<<gone<<std::endl;
            }
            if(i!=r.host&&w.modelRemoved(r.host))demand(!held&&!d.heldBy,"Expired ship retained an old occupant");
            r.held=held;r.dead=dead;r.gone=gone;r.hp=hp;
        }
        while(tail<w.modelCount()){
            auto& d=w.dynamics(tail);
            if(d.heldBy||requested.count(w.modelDefinition(tail).name)){
                const auto& v=w.modelDefinition(tail);
                std::optional<size_t> owner;
                if(d.heldBy){
                    for(size_t j=0;j<w.modelCount();++j)if(&w.dynamics(j)==d.heldBy){owner=j;break;}
                    demand(owner&&*owner!=tail&&!w.modelRemoved(*owner),"New load bound to an expired hull");
                    demand(v.spawnPlacement&&v.spawnPlacement->parent==w.modelDefinition(*owner).spawnPlacement,
                           "New load uses a different parent slot");
                }
                std::cout<<"ARRIVAL "<<w.frames()-start<<" "<<tail<<" "<<v.name
                         <<" mounted="<<bool(d.heldBy)<<" carrier="<<(owner?std::to_string(*owner):"-")
                         <<" spawnSlot="<<(v.spawnPlacement?v.spawnPlacement->name:"-")<<std::endl;
            }
            ++tail;
        }
        if(step%120==0){draw();demand(glGetError()==GL_NO_ERROR,"Ship lifecycle draw failed");}
    }
    std::cout<<"PASS SINK "<<map<<" monitored="<<targets.size()<<" ticks="<<w.frames()-start
             <<" critical="<<gradual<<" control="<<control<<std::endl;
    return 0;
}
