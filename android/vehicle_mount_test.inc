// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone park diagnostics only. Check the location, slot definitions
// and instance ownership on both sides of a host's ordinary damage cycle.
// Nothing here writes a hold, a spawner timer or the health of a load.
const bool auditMounts=std::getenv("OB42_PARK_MOUNTS")!=nullptr;
struct MountedInventory {
    size_t index,parent;
    std::vector<size_t> original;
};
std::vector<MountedInventory> carried;
auto inventoryAt=[&](size_t index,size_t owner,const char* stage){
    const auto& host=w.modelDefinition(owner);
    std::vector<size_t> items;
    for(size_t id=0;id<w.modelCount();++id){
        const auto& v=w.modelDefinition(id);
        const auto& mount=v.spawnPlacement;
        auto& d=w.dynamics(id);
        if(w.modelRemoved(id)||w.modelDestroyed(id)||d.heldBy!=&w.dynamics(owner))continue;
        demand(id!=owner&&mount&&mount->holdObject&&mount->parent==host.spawnPlacement&&
               mount->parentNode<host.nodes.size()&&w.modelHeldBySpawner(id),"Mount lost its live owner");
        auto pos=originalMatrixMultiply(mount->relative,w.modelWorld(owner,mount->parentNode));
        pos.columns[3].xyz+=mount->spawnOffset;
        const auto world=w.modelWorld(id,0);
        float error=0;
        for(unsigned c=0;c<4;++c){
            demand(simd::all(simd::isfinite(world.columns[c])),"Invalid mounted matrix");
            error=std::max(error,float(simd_distance(world.columns[c].xyz,pos.columns[c].xyz)));
        }
        std::cout<<"MOUNTED "<<stage<<" "<<pads[index].key<<" "<<host.name<<" "<<id<<" "<<v.name
                 <<" parent="<<owner<<" slot="<<mount->name<<" joint="<<mount->parentNode
                 <<" drift="<<error<<" team="<<mount->team<<" delay="<<mount->definition.minDelay
                 <<"/"<<mount->definition.maxDelay<<" start="<<mount->definition.delayAtStart
                 <<" capacity="<<mount->definition.maxSpawned<<" kind="<<v.nodes.front().type
                 <<" role="<<(v.nodes.front().properties.count("setvehicletype")?v.nodes.front().properties.at("setvehicletype"):"-")
                 <<" hp="<<(d.armorFor(0)?d.armorFor(0)->hitpoints:-1.f)<<std::endl;
        items.push_back(id);
    }
    return items;
};
if(auditMounts){
    demand(std::getenv("OB42_PARK_ALL")!=nullptr,"Mount audit requires a host lifecycle pass");
    for(size_t i=0;i<pads.size();++i){
        const auto owner=live(pads[i]);
        if(w.modelDefinition(owner).spawnChildren.empty())continue;
        carried.push_back({i,owner,inventoryAt(i,owner,"initial")});
    }
}
auto verifyMounts=[&]{
    // A new child spawner is registered after the manager starts iterating.
    // Its first update occurs on a subsequent simulation tick.
    tickPark(4);
    size_t count=0,again=0;
    unsigned due=0;
    for(const auto& set:carried){
        const auto& pad=pads[set.index];
        phase="attachment-"+pad.key+"-"+pad.vehicle;
        const auto owner=live(pad);
        const auto& before=w.modelDefinition(set.parent);
        const auto& after=w.modelDefinition(owner);
        demand(after.name==before.name,"Unexpected replacement host");
        if(!before.variantTrees&&!after.variantTrees){
            demand(before.spawnChildren.size()==after.spawnChildren.size(),"Lost spawner on replacement");
            for(size_t n=0;n<before.spawnChildren.size();++n){
                const auto& a=*before.spawnChildren[n];const auto& b=*after.spawnChildren[n];
                const auto& x=a.definition;const auto& y=b.definition;
                demand(a.name==b.name&&a.parentNode==b.parentNode&&a.holdObject==b.holdObject&&
                       a.team==b.team&&x.templates==y.templates&&x.maxSpawned==y.maxSpawned&&
                       x.numberToSpawn==y.numberToSpawn&&x.minDelay==y.minDelay&&x.maxDelay==y.maxDelay&&
                       x.timeToLive==y.timeToLive&&x.distance==y.distance&&x.radius==y.radius&&
                       x.active==y.active&&x.holdObject==y.holdObject&&x.delayAtStart==y.delayAtStart&&
                       x.useButtonRadius==y.useButtonRadius&&x.damageWhenLost==y.damageWhenLost&&
                       simd_distance(a.spawnOffset,b.spawnOffset)<.0001f,"Spawner changed on replacement");
                for(unsigned c=0;c<4;++c)
                    demand(simd_distance(a.relative.columns[c],b.relative.columns[c])<.0001f,"Moved mounting socket");
            }
        }
        auto current=inventoryAt(set.index,owner,"after");
        if(owner!=set.parent)for(auto old:set.original){
            const auto& item=w.dynamics(old);
            const auto& slot=*w.modelDefinition(old).spawnPlacement;
            if(slot.definition.delayAtStart&&std::none_of(current.begin(),current.end(),[&](size_t id){
                const auto& present=*w.modelDefinition(id).spawnPlacement;
                return present.name==slot.name&&present.parentNode==slot.parentNode;
            })){
                const auto seconds=objectSpawnerDelay(slot.definition,1,g->conquest.settings.maxPlayers);
                demand(std::isfinite(seconds)&&seconds<3600,"Unexpected timed attachment delay");
                due=std::max(due,unsigned(std::ceil(30*std::max(0.f,seconds)))+6);
            }
            const bool expired=w.modelRemoved(set.parent);
            std::cout<<"DETACH_CHECK "<<pad.key<<" "<<old<<" "<<w.modelDefinition(old).name
                     <<" expired="<<expired<<" dead="<<w.modelDestroyed(old)<<" removed="<<w.modelRemoved(old)
                     <<" fixed="<<bool(item.heldBy)<<std::endl;
            demand(item.heldBy!=&w.dynamics(owner),"Replacement reused the old load");
            if(expired&&!w.modelRemoved(old))
                demand(!item.heldBy&&!w.modelHeldBySpawner(old),"Surviving load still held by expired host");
        }
        std::cout<<"CARRIER_CHECK "<<pad.key<<" "<<after.name<<" old="<<set.parent<<" new="<<owner
                 <<" slots="<<after.spawnChildren.size()<<" initial="<<set.original.size()
                 <<" after="<<current.size()<<" variants="<<bool(after.variantTrees)<<std::endl;
        count+=set.original.size();again+=current.size();
    }
    if(due){
        tickPark(due);
        for(const auto& set:carried)inventoryAt(set.index,live(pads[set.index]),"timed");
    }
    std::cout<<"MOUNT_AUDIT hosts="<<carried.size()<<" initial="<<count<<" after="<<again<<" observed="<<due<<std::endl;
};

const auto* traceBay=std::getenv("OB42_TRACK_MOUNT");
std::map<size_t,std::string> priorMountState;
auto traceMounts=[&]{
    if(!traceBay)return;
    for(const auto& set:carried){
        if(pads[set.index].key!=traceBay)continue;
        const auto identity=w.modelDefinition(set.parent).spawnPlacement;
        for(size_t i=0;i<w.modelCount();++i){
            const auto& v=w.modelDefinition(i);
            const auto& slot=v.spawnPlacement;
            if(!slot||(slot!=identity&&slot->parent!=identity))continue;
            const auto& body=w.dynamics(i);
            auto* a=body.armorFor(0);auto position=w.modelWorld(i,0).columns[3].xyz;
            size_t parent=SIZE_MAX;
            if(body.heldBy)for(size_t j=0;j<w.modelCount();++j)
                if(body.heldBy==&w.dynamics(j)){parent=j;break;}
            std::ostringstream status;
            status<<" hp="<<(a?a->hitpoints:-1)<<" held="<<w.modelHeldBySpawner(i)
                  <<" bound="<<(parent==SIZE_MAX?"-":std::to_string(parent))
                  <<" dead="<<w.modelDestroyed(i)<<" removed="<<w.modelRemoved(i)<<" critical="<<(a&&a->critical);
            if(priorMountState[i]==status.str()&&w.frames()%30!=0)continue;
            priorMountState[i]=status.str();
            std::cout<<"MOUNT_STEP "<<w.frames()<<" "<<pads[set.index].key<<" "<<i<<" "<<v.name
                     <<status.str()<<" xyz="<<position.x<<"/"<<position.y<<"/"<<position.z
                     <<" speed="<<simd_length(body.body.linear.velocity)<<std::endl;
        }
    }
};

if(traceBay&&std::getenv("OB42_CLEAR_BAY")){
    // A separate test run can start the casualty farther down the runway.
    // Leave the live spawner, timers and all original children unchanged.
    auto which=std::find_if(carried.begin(),carried.end(),[&](const auto& set){return pads[set.index].key==traceBay;});
    demand(which!=carried.end(),"No host selected for runway comparison");
    const auto owner=which->parent;
    auto& body=w.dynamics(owner);
    auto& root=body.graph.nodes.front()->object;
    auto before=w.modelWorld(owner,0);
    auto delta=before.columns[2].xyz*90.f;delta.y=0;
    const auto position=root.worldPosition()+delta;
    root.setPhysicsPosition(position);body.body.linear.position=root.worldPosition();
    tickPark(1);
    auto moved=simd_distance(w.modelWorld(owner,0).columns[3].xyz,before.columns[3].xyz);
    std::cout<<"RUNWAY_CONTROL "<<traceBay<<" displacement="<<moved<<std::endl;
    demand(moved>89.f&&moved<91.f,"Runway comparison did not move the whole host");
    auto current=inventoryAt(which->index,owner,"clear");
    demand(current==which->original,"Load changed before the comparison");
}
