// SPDX-License-Identifier: GPL-3.0-or-later
// Instrument the same Match, simulation, renderer and spawners as the APK.
// No synthetic map objects. IDs and positions must be supplied by the archive.
if(argc>6&&std::string(argv[6])=="park"){
    auto& w=*g->world;
    demand(it->vehiclePark&&!g->bots&&!count&&match.players==1&&!match.versusAI&&
           match.levelScript()=="Conquest.con","Unexpected park match rules");
    struct Pad {std::string key,vehicle;V3 point;size_t initial;};
    std::vector<Pad> pads;
    std::istringstream park(g->assets.text(g->assets.levelPrefix()+"/OpenBF42/VehiclePark.tsv"));
    std::string line;std::getline(park,line);
    std::set<std::string> keysSeen;
    while(std::getline(park,line)){
        if(line.empty())continue;
        std::istringstream row(line);
        std::string key,vehicle,displayName,source;
        float x,y,z;
        demand(bool(row>>key>>vehicle>>displayName>>source>>x>>y>>z),"Invalid park manifest");
        auto spawner="park"+canonical(key);
        demand(keysSeen.insert(spawner).second,"Duplicate parking bay");
        size_t i=0;
        while(i<w.modelCount()&&w.modelDefinition(i).spawner!=spawner)++i;
        if(i==w.modelCount())throw std::runtime_error("Missing vehicle "+vehicle+" on "+key);
        const auto& model=w.modelDefinition(i);
        demand(model.name==canonical(vehicle)&&model.spawnPlacement&&!model.spawnPlacement->parent,
               ("Incorrect vehicle placement on "+key).c_str());
        demand(simd_distance(model.world.columns[3].xyz,V3{x,y,z})<.02f,"Park placement moved at load");
        pads.push_back({key,vehicle,V3{x,y,z},i});
    }
    demand(!pads.empty()&&g->terrain.worldSize>=8192,"Small or empty park");
    auto tickPark=[&](unsigned frames){
        for(unsigned i=0;i<frames;++i){
            keys={};
            g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
        }
    };
    for(int i=0;i<240&&!w.playerState().alive;++i)tickPark(1);
    demand(w.playerState().alive,"No initial spawn");
    auto live=[&](const Pad& pad){
        const auto id=w.latestVehicleForPlacement(pad.initial);
        if(!id||*id>=w.modelCount()||w.modelRemoved(*id)||w.modelDefinition(*id).name!=canonical(pad.vehicle))
            throw std::runtime_error("Expected active "+pad.key+" "+pad.vehicle);
        return *id;
    };
    #include "vehicle_load_test.inc"
    if(const auto* test=std::getenv("OB42_PARK_DEPLOY")){
        const int side=w.playerState().team;
        const auto start=w.parkDeployment(side);
        demand(start.has_value(),"No fixed field start");
        const auto initial=w.playerState().alive?g->soldier->state().object.worldPosition():V3{};
        auto& catalog=w.spawnCatalog();
        for(int team:{1,2}){
            const auto group=w.parkDeployment(team);
            demand(group.has_value(),"Missing team start");
            size_t attached=0;
            for(auto& [id,info]:catalog.groups){
                bool moving=false,fixed=false;
                for(auto n:info.points){
                    auto& p=catalog.points.at(n);
                    demand(p.group==id,"Stale spawn group key");
                    if(p.vehicle<0)fixed=true;
                    else {moving=true;if(info.team==team)++attached;}
                }
                demand(!(moving&&fixed),"Vehicle and ground deployments merged");
            }
            std::cout<<"FIELD_START "<<team<<" base="<<*group<<" attached="<<attached<<std::endl;
        }
        if(*test){
            auto selected=std::find_if(pads.begin(),pads.end(),[&](auto& pad){return pad.key==test;});
            demand(selected!=pads.end()&&w.visitParkBay(selected-pads.begin()),"Initial boarding failed");
            tickPark(16);
        }
        demand(w.suicide(*g->soldier)&&!w.playerState().alive,"Failed to initiate redeployment");
        ui.spawn.activate(true);tickPark(59);
        draw();
        for(auto& p:w.spawnMenuGroups())if(p.id==*start){
            demand(p.active&&p.team==side&&simd_distance(p.position,initial)<5.f,"Field marker shifted");
            const auto xy=ui.map.fullMapMarkerScreen(p.position);
            ui.click(xy);
            demand(ui.spawn.chosenGroup==*start,"Base marker was not selectable");
        }
        ui.enter();
        demand(w.selectedSpawnGroup()==*start,"Field submission changed the requested group");
        for(int i=0;!w.playerState().alive&&i<300;++i)tickPark(1);
        const auto shift=simd_distance(initial,g->soldier->state().object.worldPosition());
        demand(w.playerState().alive&&shift<5.f&&!w.driving(),"Redeployment missed the original airfield");
        std::cout<<"DEPLOY_OK "<<side<<" base="<<*start<<" distance="<<shift<<std::endl;
    }
    #include "vehicle_view_test.inc"
    auto status=[&](const char* when){
        for(auto& pad:pads){
            size_t i=live(pad);
            const auto pose=w.modelWorld(i,0);
            auto q=pose.columns[3].xyz;
            auto& d=w.dynamics(i);
            auto* a=d.armorFor(0);
            unsigned entries=0;
            for(const auto& c:d.controlObjectIds)if(vehicleEntryPoint(d.graph,c.second))++entries;
            std::cout<<"PAD "<<when<<" "<<pad.key<<" "<<pad.vehicle<<" body="<<i<<" entries="<<entries
                     <<" positions="<<vehiclePositions(d.graph).size()<<" xyz="<<q.x<<"/"<<q.y<<"/"<<q.z
                     <<" parked="<<w.parkedForInspection(i)<<" up="<<pose.columns[1].y<<" health="<<(a?a->hitpoints:-1)
                     <<" max="<<(a?a->maxHitpoints:-1)<<" destroyed="<<d.destroyed()
                     <<" initial="<<(a?a->parameters.hitpoints:-1)
                     <<" pitch="<<originalSoldierSpawnAngles(pose).y<<" roll="<<originalSoldierSpawnAngles(pose).z
                     <<" speed="<<simd_length(d.body.linear.velocity)<<" spawns="<<w.modelDefinition(i).spawnChildren.size()<<std::endl;
            if(std::getenv("OB42_CHECK_FLOOR")&&std::string(when)=="rest"&&q.y<100&&q.y>66){
                float lowTrack=INFINITY,lowWheel=INFINITY;
                std::string track,roller;
                const auto& model=w.modelDefinition(i);const auto& rig=g->rigs.at(i);
                for(size_t j=0;j<model.nodes.size();++j){
                    const auto& part=model.nodes[j];const bool wheel=part.type=="spring";
                    if(!wheel&&!rig.tracks.count(j))continue;
                    auto original=g->vehicles.meshes.find(part.mesh);
                    if(original==g->vehicles.meshes.end()||!part.initiallyVisible())continue;
                    auto& visual=wheel?original->second:rig.tracks.at(j)->mesh;
                    const auto world=g->vehicleVisualWorld(i,j);
                    float lowest=INFINITY;
                    for(const auto& batch:visual.parts)for(const auto& vertex:batch.vertices){
                        const auto point=originalTransformPoint(world,vertex.position*part.meshScale);
                        const auto gap=point.y-g->terrain.heightAt(point.x,point.z);
                        lowest=std::min(lowest,float(gap));
                        if(wheel&&gap<lowWheel){lowWheel=gap;roller=part.name;}
                        if(!wheel&&gap<lowTrack){lowTrack=gap;track=part.name;}
                    }
                    if(lowest<-.001f&&wheel){
                        auto pose=w.modelWorld(i,j);
                        std::cout<<"RIM_DETAIL "<<pad.key<<" "<<pad.vehicle<<" "<<j<<" "<<part.name<<" "<<lowest
                            <<" y="<<pose.columns[3].y<<" up="<<w.modelWorld(i,part.parent).columns[1].y
                            <<" corrected="<<(j<rig.lift.size()?rig.lift[j]:0.f)<<" supports="<<rig.supports.size()
                            <<" wheel="<<bool(d.springs.count(j))<<std::endl;
                    }
                }
                if(auto* filter=std::getenv("OB42_RIM_SUPPORTS");filter&&std::string(filter).find(pad.key)!=std::string::npos){
                    for(size_t j=1;j<model.nodes.size();++j)if(model.nodes[j].type=="spring"){
                        auto pose=w.modelWorld(i,j);const auto& n=model.nodes[j];
                        float depth=0;bool wheel=false;
                        for(auto& s:rig.supports)if(s.spring==j){depth=s.depth;wheel=s.wheel;}
                        std::cout<<"SUPPORT "<<pad.key<<" "<<j<<" "<<n.name<<" height="<<pose.columns[3].y-g->terrain.heightAt(pose.columns[3].x,pose.columns[3].z)
                                 <<" depth="<<depth<<" wheel="<<wheel<<" terrain="<<d.graph.nodes.at(j)->terrainIntersection
                                 <<" travel="<<d.graph.nodes[j]->object.relativeTransform().columns[3].y-n.relative.columns[3].y
                                 <<" lift="<<(j<rig.lift.size()?rig.lift[j]:0.f)<<" physics="<<d.springs.count(j)<<std::endl;
                    }
                    for(auto& item:rig.tracks){
                        auto j=item.first;const auto& n=model.nodes[j];
                        auto pose=g->vehicleVisualWorld(i,j);
                        float gap=INFINITY;V3 lowest{};
                        for(const auto& part:item.second->mesh.parts)for(const auto& v:part.vertices){
                            auto point=originalTransformPoint(pose,v.position*n.meshScale);
                            float clearance=point.y-g->terrain.heightAt(point.x,point.z);
                            if(clearance<gap){gap=clearance;lowest=v.position*n.meshScale;}
                        }
                        std::cout<<"TREAD "<<pad.key<<" "<<n.name<<" gap="<<gap<<" xyz="<<lowest.x<<"/"<<lowest.y<<"/"<<lowest.z
                                 <<" matched="<<item.second->matchedVertices<<" other="<<item.second->unmatchedVertices<<" drivers=";
                        for(auto index:item.second->boneNodes())std::cout<<index<<",";
                        std::cout<<std::endl;
                    }
                }
                if(!track.empty()||!roller.empty())std::cout<<"GROUND "<<pad.key<<" "<<pad.vehicle
                    <<" rim="<<lowWheel<<" belt="<<lowTrack<<" "<<roller<<" "<<track<<std::endl;
            }
            demand(simd::all(simd::isfinite(q))&&std::isfinite(pose.columns[1].y),"Non-finite live transform");
        }
    };
    if(const auto* query=std::getenv("OB42_TRACE_BODY")){
        std::istringstream requested(query);
        for(std::string key;requested>>key;){
            auto found=std::find_if(pads.begin(),pads.end(),[&](auto& p){return p.key==key;});
            demand(found!=pads.end(),"No stand for trace");
            auto index=live(*found);auto& d=w.dynamics(index);
            auto& graph=d.graph;
            const auto start=w.frames();
            auto vec=[](V3 v){std::cout<<v.x<<"/"<<v.y<<"/"<<v.z;};
            for(size_t n=0;n<graph.nodes.size();++n){
                const auto& node=graph.model.nodes[n];
                if(node.type!="floatingbundle")continue;
                auto parent=size_t(node.parent);auto b=graph.physicsBounds(parent);
                std::cout<<"FLOAT "<<key<<" "<<n<<" "<<graph.model.nodes[parent].name;
                if(b){std::cout<<" lo=";vec(b->minimum);std::cout<<" hi=";vec(b->maximum);}
                std::cout<<std::endl;
            }
            auto saved=d.soldierContacts;
            d.soldierContacts=[&d,&w,index,key,saved,vec,start](size_t node,float dt){
                auto& response=d.responses.at(node).contacts;
                auto before=response.penetrationCorrection;
                if(saved)saved(node,dt);
                const auto end=response.penetrationCorrection;
                if(simd_length_squared(end-before)>.0000001f||simd_length_squared(before)>.0000001f){
                    std::cout<<"ADJUST "<<key<<" "<<w.frames()-start<<" "<<node<<" "<<d.graph.model.nodes.at(node).name
                             <<" static=";vec(before);std::cout<<" dynamic=";vec(end-before);
                    std::cout<<" normal=";vec(response.meanNormal);std::cout<<std::endl;
                }
            };
            demand(w.visitParkBay(found-pads.begin()),"Cannot enter physics sample");
            auto frames=std::atoi(argv[5]);
            if(auto* release=std::getenv("OB42_DETACH_CARGO")){
                for(size_t j=0;j<w.modelCount();++j){
                    const auto& item=w.modelDefinition(j);
                    if(item.spawnPlacement&&item.spawnPlacement->parent==graph.model.spawnPlacement&&
                       (item.name==release||!std::strcmp(release,"*")))w.dropVehicleFromSpawner(j);
                }
            }
            for(int step=0;step<frames;++step){
                tickPark(1);
                if(step==0||step==10||step==frames-1)for(size_t j=0;j<w.modelCount();++j){
                    const auto& item=w.modelDefinition(j);
                    if(j==index)continue;
                    bool attached=item.spawnPlacement&&item.spawnPlacement->parent==graph.model.spawnPlacement;
                    auto* armor=d.armorFor(0);
                    for(size_t k=0;k<w.dynamics(j).graph.nodes.size();++k){
                        bool touched=armor&&armor->collisions.contains(reinterpret_cast<uintptr_t>(&w.dynamics(j).graph.nodes[k]->object));
                        if(!touched&&(!attached||k))continue;
                        std::cout<<"PEER "<<key<<" "<<step<<" "<<j<<" "<<item.name<<" "<<item.nodes[k].name
                                 <<" touch="<<touched<<" parent="<<attached<<" held="<<w.modelHeldBySpawner(j)
                                 <<" delta=";vec(w.modelWorld(j,k).columns[3].xyz-w.modelWorld(index,0).columns[3].xyz);
                        std::cout<<std::endl;
                    }
                }
                auto q=w.modelWorld(index,0);
                std::cout<<"POSE "<<key<<" "<<w.frames()-start<<" xyz=";vec(q.columns[3].xyz);
                std::cout<<" v=";vec(d.body.linear.velocity);std::cout<<" acc=";vec(d.body.linear.acceleration);
                std::cout<<" rot=";vec(d.body.angular.velocity);std::cout<<" up=";vec(q.columns[1].xyz);
                std::cout<<" asleep="<<d.body.sleepiness<<" collisions="<<d.collisionNotifications
                         <<" dead="<<d.destroyed()<<" aboard="<<(w.drivenModel()==index)<<std::endl;
            }
            d.soldierContacts=saved;
        }
        std::cout<<"PASS BODY"<<std::endl;
        return 0;
    }
    if(const auto* sample=std::getenv("OB42_MEASURE_STANDS")){
        // Release by the same authenticated local entry path used by the
        // picker, then let gravity settle all previously occupied bays.
        std::set<std::string> wanted;
        std::istringstream query(sample);
        for(std::string word;query>>word;)wanted.insert(word);
        size_t selected=0;
        for(size_t n=0;n<pads.size();++n){
            const auto& pad=pads[n];
            if(!wanted.count("*")&&!wanted.count(pad.key))continue;
            phase="measure-"+pad.key+"-"+pad.vehicle;
            if(!w.visitParkBay(n)){
                std::cout<<"BLOCKED "<<pad.key<<" "<<pad.vehicle<<std::endl;
                continue;
            }
            ++selected;
        }
        demand(selected>0,"No mobile calibration targets");
        std::cout<<"CALIBRATION "<<selected<<std::endl;
    }
    status("start");
    tickPark(unsigned(std::max(0,std::atoi(argv[5]))));
    draw();demand(glGetError()==GL_NO_ERROR,"Park renderer failure");
    status("rest");
    if(std::getenv("OB42_CHECK_STANDS")){
        for(const auto& pad:pads){
            const auto i=live(pad);
            demand(w.parkedForInspection(i),("Stand released "+pad.key+" "+pad.vehicle).c_str());
            demand(!w.dynamics(i).destroyed(),("Parked vehicle destroyed "+pad.key+" "+pad.vehicle).c_str());
            demand(simd_distance(w.modelWorld(i,0).columns[3].xyz,pad.point)<.02f,
                   ("Parked vehicle drifted "+pad.key+" "+pad.vehicle).c_str());
        }
        std::cout<<"STANDS "<<pads.size()<<" stable at "<<w.frames()<<std::endl;
    }
    size_t replacements=0;
    if(auto targets=std::getenv("OB42_PARK_RESPAWN")){
        std::istringstream list(targets);
        for(std::string key;list>>key;){
            auto found=std::find_if(pads.begin(),pads.end(),[&](auto& p){return p.key==key;});
            demand(found!=pads.end(),"Unknown pad to destroy");
            const auto& pad=*found;
            phase="replace-"+key;
            auto before=live(pad);
            auto& body=w.dynamics(before);
            auto* armor=body.armorFor(0);
            demand(armor&&armor->parameters.enabled&&!armor->destroyed,"Test requires a destructible vehicle");
            w.damageVehicle(body,0,armor->maxHitpoints*2+1,w.modelWorld(before,0).columns[3].xyz,{});
            demand(armor->destroyed||body.removed(),"No destruction transition");
            auto start=w.frames();
            bool gap=false;
            for(int step=0;step<120;step++){
                auto current=w.latestVehicleForPlacement(pad.initial);
                if(current&&*current!=before)break;
                if(!current&&!gap){
                    gap=true;std::cout<<"VACANT "<<key<<" elapsed="<<(w.frames()-start)<<std::endl;
                }
                tickPark(1);
            }
            auto after=live(pad);
            auto q=w.modelWorld(after,0).columns[3].xyz;
            auto elapsed=w.frames()-start;
            std::cout<<"REPLACEMENT "<<key<<" "<<pad.vehicle<<" old="<<before<<" new="<<after
                     <<" elapsed="<<elapsed<<" retired="<<w.modelRemoved(before)
                     <<" displacement="<<simd_distance(q,pad.point)<<std::endl;
            demand(after!=before&&!w.dynamics(after).destroyed()&&simd_distance(q,pad.point)<1,
                   "Did not replace at original coordinates");
            demand(w.modelRemoved(before)||simd_distance(w.modelWorld(before,0).columns[3].xyz,pad.point)>
                   w.modelDefinition(before).spawnPlacement->definition.radius,"Wreck blocking new vehicle");
            demand(elapsed>=89&&elapsed<=95,"Unexpected vehicle replacement delay");
            ++replacements;
        }
    }
    #include "vehicle_mount_test.inc"
    if(std::getenv("OB42_PARK_ALL")){
        size_t unarmored=0;
        // Exercise every authored root. Partition by distance so a single
        // detonation cannot be mistaken for the next bay's intended hit.
        std::vector<std::vector<size_t>> waves;
        for(size_t at=0;at<pads.size();++at){
            size_t n=0;
            while(n<waves.size()&&(waves[n].size()>=24||
                std::any_of(waves[n].begin(),waves[n].end(),[&](auto other){
                    return simd_distance(pads[other].point,pads[at].point)<100;
                })))++n;
            if(n==waves.size())waves.emplace_back();
            waves[n].push_back(at);
        }
        traceMounts();
        for(const auto& wave:waves){
            std::map<size_t,size_t> old;
            for(auto index:wave){
                auto& pad=pads[index];phase="destroy-"+pad.key+"-"+pad.vehicle;
                const auto id=live(pad);
                auto& body=w.dynamics(id);
                auto* a=body.armorFor(0);
                if(!a){
                    const auto& root=body.graph.model.nodes.at(0);
                    demand(!root.properties.count("hasarmor")||root.scalar("hasarmor")==0,
                           "Missing declared armor on a park root");
                    w.damageVehicle(body,0,100000.f,w.modelWorld(id,0).columns[3].xyz,{});
                    demand(w.parkVehicle(index)==id&&!body.removed()&&!body.destroyed(),
                           "Unarmored control unexpectedly received a destruction cycle");
                    std::cout<<"UNARMORED "<<pad.key<<" "<<pad.vehicle<<" unchanged="<<id<<std::endl;
                    ++unarmored;continue;
                }
                demand(a->parameters.enabled&&!a->destroyed,"Expected a live destructible root");
                w.damageVehicle(body,0,a->maxHitpoints*2+1,w.modelWorld(id,0).columns[3].xyz,{});
                demand(a->destroyed||body.removed(),"Missing damage transition");
                old.emplace(index,id);
            }
            const auto start=w.frames();
            for(int step=0;step<130&&!old.empty();++step){
                tickPark(1);traceMounts();
                for(auto next=old.begin();next!=old.end();){
                    auto [index,before]=*next;
                    const auto& pad=pads[index];phase="wait-"+pad.key+"-"+pad.vehicle;
                    auto id=w.parkVehicle(index);
                    if(!id||*id==before){++next;continue;}
                    auto point=w.modelWorld(*id,0).columns[3].xyz;
                    const auto elapsed=w.frames()-start;
                    std::cout<<"REPLACEMENT "<<pad.key<<" "<<pad.vehicle<<" old="<<before<<" new="<<*id
                             <<" elapsed="<<elapsed<<" retired="<<w.modelRemoved(before)
                             <<" displacement="<<simd_distance(point,pad.point)<<std::endl;
                    demand(elapsed>=89&&elapsed<=95,"Unexpected vehicle replacement delay");
                    demand(w.parkedForInspection(*id)&&simd_distance(point,pad.point)<.02f&&
                           w.modelDefinition(*id).name==canonical(pad.vehicle),"Wrong parking bay replacement");
                    demand(w.modelRemoved(before)||simd_distance(w.modelWorld(before,0).columns[3].xyz,pad.point)>
                           w.modelDefinition(before).spawnPlacement->definition.radius,"Old wreck at respawn point");
                    demand(w.modelForObject(w.dynamics(*id).graph.nodes.front()->object)==*id,"Reused old vehicle identity");
                    ++replacements;
                    next=old.erase(next);
                }
            }
            demand(old.empty(),"No replacement within 130 steps");
        }
        demand(replacements+unarmored==pads.size(),"Incomplete park lifecycle sweep");
        if(auditMounts)verifyMounts();
        if(traceBay){
            traceMounts();
            const auto* observe=std::getenv("OB42_TRACK_EXTRA");
            if(observe)for(int i=std::atoi(observe);i>0;--i){tickPark(1);traceMounts();}
        }
    }
    if(const auto visits=std::getenv("OB42_PARK_BOARD")){
        demand(w.parkBays().size()==pads.size(),"Park locations differ from menu entries");
        std::istringstream picks(visits);
        std::set<std::string> wanted;
        for(std::string key;picks>>key;)wanted.insert(key);
        size_t count=0,blocked=0,views=0;
        for(size_t index=0;index<pads.size();++index){
            const auto& pad=pads[index];
            if(!wanted.count("*")&&!wanted.count(pad.key))continue;
            phase="board-"+pad.key+"-"+pad.vehicle;
            const auto model=live(pad);
            if(!w.visitParkBay(index)){
                std::cout<<"BLOCKED "<<pad.key<<" "<<pad.vehicle<<" active="<<bool(w.parkVehicle(index))
                         <<" alive="<<w.playerState().alive<<std::endl;
                ++blocked;continue;
            }
            demand(w.driving()&&w.drivenModel()==model&&!w.parkedForInspection(model),"Park control mismatch");
            std::cout<<"ENTER "<<pad.key<<" "<<pad.vehicle<<" id="<<model<<" seat="<<*w.seatNumber()<<std::endl;
            auto checkPose=[&]{
                auto pose=w.cameraWorld();
                for(auto& axis:pose.columns)demand(simd::all(simd::isfinite(axis)),"Invalid cockpit transform");
                for(const auto& node:w.dynamics(model).graph.nodes)
                    demand(w.modelForObject(node->object)==model,"World object reverse index mismatch");
                ++views;
            };
            checkPose();
            if(std::getenv("OB42_PARK_DRAW")){
                tickPark(2);draw();
                demand(glGetError()==GL_NO_ERROR,"Inspection cockpit GL failure");
                if(!w.driving()){std::cout<<"LOST_SEAT "<<pad.key<<" "<<pad.vehicle<<std::endl;++blocked;continue;}
                checkPose();
                w.selectCamera(VehicleCameraCommand::Chase);tickPark(1);draw();checkPose();
                if(std::getenv("OB42_PARK_SEATS")){
                    auto positions=vehiclePositions(w.dynamics(model).graph);
                    for(const auto& seat:positions){
                        if(seat.id<0||seat.id>=9||!w.driving()||!w.occupiedControlNode())continue;
                        auto actual=std::find_if(positions.begin(),positions.end(),[&](auto& o){return o.owner==*w.occupiedControlNode();});
                        if(actual==positions.end()||actual->id==seat.id||!actual->permits(seat.id))continue;
                        keys={};keys.seatRequest=seat.id+1;
                        const auto oldTick=w.frames();
                        // Keep the same input packet until the simulation has
                        // consumed it, as the production render loop does.
                        for(unsigned frame=0;frame<4&&w.frames()==oldTick;++frame){
                            g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
                            if(w.frames()==oldTick)std::cout<<"PENDING_SEAT "<<pad.key<<" "<<pad.vehicle
                                <<" tick="<<oldTick<<" packet="<<keys.seatRequest<<std::endl;
                        }
                        demand(w.frames()>oldTick&&!keys.seatRequest,"Seat request remained unconsumed");
                        if(!w.driving()||w.seatNumber()!=seat.id+1){
                            std::cout<<"SEAT_MISMATCH "<<pad.key<<" "<<pad.vehicle<<" target="<<seat.id+1<<std::endl;
                            ++blocked;continue;
                        }
                        draw();checkPose();
                        std::cout<<"SEAT "<<pad.key<<" "<<pad.vehicle<<" "<<seat.id+1<<std::endl;
                    }
                }
            }
            ++count;
        }
        std::cout<<"VISITS entered="<<count<<" blocked="<<blocked<<" views="<<views<<std::endl;
        demand(!blocked&&count>0,"Unusable inspection bay");
    }
    std::cout<<"PASS PARK "<<game<<" "<<map<<" "<<mode<<" pads="<<pads.size()<<" bots="<<count
             <<" replacements="<<replacements<<" ticks="<<w.frames()<<std::endl;
    return 0;
}
