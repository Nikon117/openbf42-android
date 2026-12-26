// SPDX-License-Identifier: GPL-3.0-or-later
// Native test only. Observe the real spawner slots and clock. No respawn,
// capacity, team, mount or damage parameters are replaced by the test.
if(const char* spec=std::getenv("OB42_TEST_ATTACHED")){
    std::istringstream trials(spec);
    for(std::string pair;trials>>pair;){
        const auto sep=pair.find(':');
        demand(sep!=std::string::npos,"Expected bay:load");
        auto key=pair.substr(0,sep),name=canonical(pair.substr(sep+1));
        auto it=std::find_if(pads.begin(),pads.end(),[&](auto& pad){return pad.key==key;});
        demand(it!=pads.end(),"Unknown carrier bay");
        const auto carrier=live(*it);
        auto& hull=w.dynamics(carrier);
        const auto root=w.modelDefinition(carrier).spawnPlacement;
        phase="cargo-"+pair;
        auto findLoad=[&](size_t from,size_t parent)->std::optional<size_t>{
            for(size_t i=from;i<w.modelCount();++i){
                const auto& v=w.modelDefinition(i);
                if(!v.spawnPlacement||v.spawnPlacement->parent!=w.modelDefinition(parent).spawnPlacement||
                   v.name!=name||w.modelRemoved(i)||w.modelDestroyed(i))continue;
                if(w.dynamics(i).heldBy==&w.dynamics(parent))return i;
            }
            return {};
        };
        auto selected=findLoad(0,carrier);
        demand(bool(selected),"Missing attached vehicle at start");
        auto id=*selected;
        const auto mount=w.modelDefinition(id).spawnPlacement;
        const auto& def=mount->definition;
        std::cout<<"CARRIER "<<key<<" "<<it->vehicle<<" id="<<carrier<<" cargo="<<id<<" name="<<name
                 <<" slot="<<mount->name<<" delay="<<def.minDelay<<"/"<<def.maxDelay
                 <<" capacity="<<def.maxSpawned<<" count="<<def.numberToSpawn<<std::endl;
        const bool board=std::getenv("OB42_BOARD_LOAD")!=nullptr;
        const bool launch=std::getenv("OB42_LAUNCH_LOAD")!=nullptr;
        if(!board&&!launch)demand(w.visitParkBay(it-pads.begin()),"Unable to board the carrier");
        auto enter=[&](size_t item){
            const auto& graph=w.dynamics(item).graph;
            const auto door=vehicleEntryPoint(w.dynamics(item).graph,0);
            demand(door.has_value(),"Load has no driver entry");
            auto pose=g->soldier->state().object.worldTransform();
            pose.columns[3].xyz=graph.nodes[*door]->object.worldPosition();
            g->soldier->relocateLiving(pose);
            auto frame=w.frames();
            for(int t=0;t<4&&frame==w.frames();++t){
                keys={};keys.pressed=Controls::Use;
                g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
            }
            std::cout<<"BOARD "<<key<<" "<<name<<" intended="<<item<<" actual="<<w.drivenModel().value_or(SIZE_MAX)
                     <<" held="<<w.modelHeldBySpawner(item)<<" team="<<w.playerState().team<<" requestedTeam="
                     <<graph.model.team<<" seat="<<w.seatNumber().value_or(0)<<std::endl;
            demand(w.drivenModel()==item&&w.occupiedControlNode()==0,"Driver entry picked wrong load");
            draw();demand(glGetError()==GL_NO_ERROR,"GL error on cargo entry");
        };
        auto check=[&](size_t host,size_t item){
            auto p=w.modelDefinition(item).spawnPlacement;
            demand(p&&p->holdObject&&p->parent==w.modelDefinition(host).spawnPlacement&&
                   w.dynamics(item).heldBy==&w.dynamics(host)&&w.modelHeldBySpawner(item),
                   "Mismatched hold or spawner identity");
            demand(!w.modelRemoved(item)&&!w.modelDestroyed(item)&&!w.modelDestroyed(host),
                   "Attachment lost during inspection");
            auto expected=originalMatrixMultiply(p->relative,w.modelWorld(host,p->parentNode));
            expected.columns[3].xyz+=p->spawnOffset;
            auto got=w.modelWorld(item,0);
            float delta=0;
            for(unsigned col=0;col<4;++col)
                delta=std::max(delta,float(simd_distance(expected.columns[col].xyz,got.columns[col].xyz)));
            demand(delta<.02f,"Attached transform changed");
            return delta;
        };
        auto breakVehicle=[&](size_t which){
            auto& body=w.dynamics(which);
            auto* a=body.armorFor(0);
            demand(a&&a->parameters.enabled&&!a->destroyed,"Destructible cargo or carrier required");
            w.damageVehicle(body,0,a->maxHitpoints*2+1,w.modelWorld(which,0).columns[3].xyz,{});
            demand(a->destroyed||body.removed(),"No destruction transition");
        };
        float maxError=0;
        for(int step=0;step<30;++step){
            tickPark(1);
            maxError=std::max(maxError,check(carrier,id));
        }
        std::cout<<"RETAINED "<<key<<" "<<name<<" maxError="<<maxError
                 <<" hull="<<w.modelWorld(carrier,0).columns[3].y<<std::endl;
        const auto before=w.modelCount();
        if(launch){
            enter(id);
            const auto trigger=std::getenv("OB42_LAUNCH_BUTTON");
            const auto button=!trigger?0:std::strcmp(trigger,"secondary")==0?Controls::Alt:Controls::Fire;
            unsigned released=0;
            auto here=w.modelWorld(carrier,0).columns[3].xyz;
            auto origin=w.modelWorld(id,0).columns[3].xyz;
            float largest=0;
            for(unsigned step=1;step<=200;++step){
                keys={};keys.forward=1.f;
                if(button&&step>40)keys.held=button;
                g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
                auto pos=w.modelWorld(carrier,0).columns[3].xyz;
                largest=std::max(largest,float(simd_distance(pos,here)));here=pos;
                if(!released&&!w.modelHeldBySpawner(id))released=step;
                if((released&&step>=released+12)||w.modelDestroyed(id)||!w.playerState().alive)break;
            }
            auto moved=simd_distance(origin,w.modelWorld(id,0).columns[3].xyz);
            std::cout<<"LAUNCHED "<<key<<" "<<name<<" released="<<released<<" largest="<<largest
                     <<" moved="<<moved<<" retained="<<(w.drivenModel()==id)
                     <<" destroyed="<<w.modelDestroyed(id)<<" dead="<<!w.playerState().alive<<std::endl;
            demand(!button||released>40,"Throttle bypassed a declared catapult trigger");
            demand(released&&!w.dynamics(id).heldBy&&w.drivenModel()==id&&w.playerState().alive&&
                   !w.modelDestroyed(id)&&!w.modelDestroyed(carrier)&&largest<1.f,"Failed powered departure");
            continue;
        }
        if(std::getenv("OB42_REPLACE_PARENT")){
            breakVehicle(carrier);
            const auto start=w.frames();
            for(int step=0;step<122&&!w.parkVehicle(it-pads.begin());++step)tickPark(1);
            auto next=w.parkVehicle(it-pads.begin());
            demand(next&&*next>=before&&*next!=carrier,"Missing new carrier");
            const auto wait=w.frames()-start;
            demand(wait>=89&&wait<=95,"Unexpected carrier respawn delay");
            for(int step=0;step<8&&!findLoad(*next+1,*next);++step)tickPark(1);
            auto cargo=findLoad(*next+1,*next);
            demand(cargo.has_value(),"Missing new load on replacement carrier");
            tickPark(2);
            auto delta=check(*next,*cargo);
            std::cout<<"OLD_LOAD "<<key<<" "<<name<<" old="<<id<<" retired="<<w.modelRemoved(id)
                     <<" destroyed="<<w.modelDestroyed(id)<<" held="<<w.modelHeldBySpawner(id)
                     <<" oldCarrier="<<(w.dynamics(id).heldBy==&hull)
                     <<" liveParent="<<(w.dynamics(id).heldBy==&w.dynamics(*next))<<std::endl;
            demand(!w.modelHeldBySpawner(id)&&!w.dynamics(id).heldBy,"Old carrier still owns its load after replacement");
            if(!w.modelDestroyed(id)&&!w.modelRemoved(id)){
                auto* prior=w.dynamics(id).armorFor(0);
                const auto startPosition=w.modelWorld(id,0).columns[3].xyz;
                const float hp=prior?prior->hitpoints:-1.f;
                tickPark(35);
                const auto p=w.modelWorld(id,0).columns[3].xyz;
                std::cout<<"DETACHED "<<key<<" "<<name<<" y="<<p.y<<" water="<<g->terrain.waterLevelAt(p)
                         <<" moved="<<simd_distance(startPosition,p)<<" oldHp="<<hp
                         <<" hp="<<(prior?prior->hitpoints:-1.f)<<" destroyed="<<w.modelDestroyed(id)<<std::endl;
                demand(!w.dynamics(id).heldBy&&w.dynamics(*cargo).heldBy==&w.dynamics(*next),
                       "A replacement took over the old attachment");
                if(!w.modelRemoved(id)&&!w.modelDestroyed(id)&&prior&&prior->hitpoints>3.f){
                    auto available=prior->hitpoints;
                    w.damageVehicle(w.dynamics(id),0,2.f,p,{});
                    demand(prior->hitpoints<available,"Detached load lost damage handling");
                }
            }
            std::cout<<"NEW_CARRIER "<<key<<" "<<name<<" carrier="<<*next<<" cargo="<<*cargo
                     <<" elapsed="<<wait<<" maxError="<<delta<<std::endl;
            continue;
        }
        if(std::getenv("OB42_RELEASE_LOAD")){
            w.dropVehicleFromSpawner(id);
            demand(!w.modelHeldBySpawner(id)&&!w.dynamics(id).heldBy,"Drop retained the old constraint");
            auto here=w.modelWorld(carrier,0).columns[3].xyz;
            float largest=0;
            for(int step=0;step<30;++step){
                tickPark(1);
                auto pos=w.modelWorld(carrier,0).columns[3].xyz;
                largest=std::max(largest,float(simd_distance(pos,here)));here=pos;
            }
            std::cout<<"RELEASE "<<key<<" "<<name<<" largest="<<largest<<" old="<<id
                     <<" aboard="<<(w.drivenModel()==carrier)<<" removed="<<w.modelRemoved(id)<<std::endl;
            demand(!w.modelDestroyed(carrier)&&!w.modelRemoved(carrier),"Lost carrier on detachment");
            demand(largest<1.f,"Stationary carrier kicked on launch");
            demand(!w.dynamics(id).heldBy,"Original load reattached after dropping it");
            continue;
        }
        demand(def.numberToSpawn!=1&&def.maxDelay<180,"Test requires a repeatable cargo spawner");
        breakVehicle(id);
        auto start=w.frames();
        auto delay=objectSpawnerDelay(def,1,g->conquest.settings.maxPlayers);
        std::optional<size_t> next;
        for(int step=0;step<int(30*(delay+4.f));++step){
            tickPark(1);
            next=w.latestVehicleForPlacement(id);
            if(next&&*next!=id)break;
        }
        const auto elapsed=w.frames()-start;
        demand(next&&*next!=id&&*next>=before,"Cargo slot did not repopulate");
        const auto replacement=w.modelDefinition(*next).spawnPlacement;
        demand(replacement&&replacement->name==mount->name&&w.modelDefinition(*next).name==name&&
               replacement->definition.maxSpawned==def.maxSpawned&&replacement->team==mount->team,
               "Wrong replacement type, team, capacity or spawner");
        demand(elapsed+2>=30*delay&&elapsed<=30*delay+5,"Cargo respawn delay differs from declaration");
        for(int step=0;step<30;++step){
            tickPark(1);
            maxError=std::max(maxError,check(carrier,*next));
        }
        if(board)enter(*next);
        std::cout<<"NEW_LOAD "<<key<<" "<<name<<" old="<<id<<" cargo="<<*next
                 <<" elapsed="<<elapsed<<" scheduled="<<delay<<" maxError="<<maxError<<std::endl;
    }
    std::cout<<"PASS LOAD"<<std::endl;
    return 0;
}
