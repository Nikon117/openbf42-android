// SPDX-License-Identifier: GPL-3.0-or-later
// Read-only observation in mod_test. No commands, random draws or AI updates.
struct HostedBehaviorTrace {
    std::ofstream out,steering;
    // Raw per-tick input and physical heading for detecting fast direction
    // reversals that the normal half-second samples cannot resolve.
    void observeSteering(Match& match,int step){
        if(!steering.is_open())return;
        auto& round=*match.bots;
        for(size_t i=0;i<round.botCount();++i){
            auto& player=round.bot(i);
            auto* object=player.controlledObject();
            if(!player.player.alive||!object||!player.soldier()||player.soldier()->seated())continue;
            auto& bot=round.auditBotController(i);
            if(!bot.movement||!bot.plan.plan||bot.plan.locked||bot.plan.invalid||
                !bot.classifiedVision.enemies.empty()||bot.input.test(8)||bot.input.test(23))continue;
            const auto& slots=bot.decisions().behaviors();
            const auto id=bot.plan.plan->behaviorId;
            if(id<0||size_t(id)>=slots.size()||!slots[id]||!*slots[id]||
               (*slots[id])->definition.urgencyGenerator!="BBMoveTo")continue;
            const auto& raw=bot.input;
            const auto& sent=bot.movement->sentInput();
            const auto p=object->worldPosition(),d=object->worldTransform().columns[2].xyz;
            const std::array<float,16> row{float(step),float(i),float(bot.currentEquipment),float(bot.lod),
                p.x,p.z,d.x,d.z,raw.get(3),raw.get(0),sent.get(3),sent.get(0),
                raw.get(2),sent.get(2),sent.get(4),sent.get(5)};
            steering.write(reinterpret_cast<const char*>(row.data()),sizeof(row));
        }
    }
    unsigned samples=0;
    std::map<std::pair<size_t,std::string>,uint16_t> fired;
    bool paths=std::getenv("OB42_TRACE_ROUTES")!=nullptr;
    bool roadDetails=std::getenv("OB42_TRACE_TRAFFIC")!=nullptr;
    explicit HostedBehaviorTrace(const std::string& home){
        if(std::getenv("OB42_BEHAVIOR_TRACE")){
            out.open(home+"/behavior.tsv",std::ios::trunc);
            demand(out.good(),"Could not write AI trace");
            out.precision(8);
            if(std::getenv("OB42_TRACE_STEERING")){
                steering.open(home+"/steering.bin",std::ios::binary|std::ios::trunc);
                demand(steering.good(),"Could not open steering trace");
            }
        }
    }
    bool enabled()const{return out.is_open();}
    void observe(Match& match,int step){
        auto& round=*match.bots;
        auto& world=*match.world;
        const auto& game=*world.conquestState();
        const auto& flags=game.catalog().points;
        const auto& states=game.points();
        if(!samples)for(size_t i=0;i<flags.size();++i){
            const auto& p=flags[i];
            out<<"F "<<i<<" "<<p.position.x<<" "<<p.position.y<<" "<<p.position.z<<" "<<p.radius
               <<" "<<p.team<<" "<<p.unableToChangeTeam<<" "<<p.onlyTakeableByTeam<<" "<<p.minimumPlayers
               <<" "<<p.getTime<<" "<<p.loseTime<<" "<<p.areaValue[1]<<" "<<p.areaValue[2]<<"\n";
        }
        ++samples;
        out<<"T "<<step<<" "<<world.frames()<<" "<<game.playing()<<" "<<game.tickets()[1]<<" "<<game.tickets()[2];
        for(auto& p:states)out<<" "<<p.team<<" "<<p.gettingTeam<<" "<<p.state<<" "<<p.enabled;
        out<<"\n";
        std::array<unsigned,3> awaiting{},requested{},delayed{},ready{},unassigned{},noObject{};
        for(size_t i=0;i<round.botCount();++i){
            auto& player=round.bot(i);
            auto* object=player.controlledObject();
            const auto beach=round.teamTactics().lastLanding(i);
            if(beach.signal)out<<"D "<<step<<" "<<i<<" "<<beach.hull<<" "<<beach.signal
                <<" "<<beach.exit<<" "<<beach.dry<<" "<<beach.depth<<" "<<beach.speed
                <<" "<<beach.distance<<" "<<beach.contact<<" "<<beach.inZone<<"\n";
            if(!player.player.alive||!object){
                const int team=player.player.team;
                if(team>=0&&team<=2){
                    ++awaiting[team];
                    if(player.player.requestedGroup>0)++requested[team];
                    if(player.player.alive)++noObject[team];
                    else if(player.player.remaining>0)++delayed[team];
                    else if(player.player.requestedGroup>0)++ready[team];
                    else ++unassigned[team];
                }
                continue;
            }
            auto& bot=round.auditBotController(i);
            auto p=object->worldPosition();
            demand(simd::all(simd::isfinite(p)),"Nonfinite live bot");
            if(auto* actor=player.soldier();actor&&actor->jumps()&&!actor->seated()){
                out<<"J "<<step<<" "<<i<<" "<<bot.currentEquipment<<" "<<actor->jumps()
                   <<" "<<p.x<<" "<<p.y<<" "<<p.z<<" "<<actor->state().support.hasContact()<<"\n";
            }
            auto model=world.modelForObject(*object);
            int kind=0;
            if(model){
                auto& root=*world.dynamics(*model).graph.nodes.front();
                kind=object!=&root.object?3:root.mobile?1:2;
                if(paths){
                    const auto& graph=world.dynamics(*model).graph;
                    const auto owner=graph.index(*object);
                    for(size_t j=0;j<graph.model.nodes.size();++j){
                        const auto& node=graph.model.nodes[j];
                        if(node.type!="firearms"||graph.modelIndex.controlOwner(j)!=owner)continue;
                        auto gun=match.weapons.weapons.find(node.name);
                        if(gun==match.weapons.weapons.end())continue;
                        const auto count=player.shotsFired(gun->second);
                        if(count==0)continue;
                        auto& previous=fired[{i,node.name}];
                        if(count==previous)continue;
                        out<<"G "<<step<<" "<<i<<" "<<bot.currentEquipment<<" "<<graph.model.name
                           <<" "<<node.name<<" "<<uint16_t(count-previous)<<"\n";
                        previous=count;
                    }
                }
            }
            auto* wp=bot.waypoints.get();
            V3 goal={0,0,0};
            const bool destination=wp&&wp->id()==1&&wp->goalPoint(goal);
            int path=-1,segments=-1;
            if(bot.activePath<bot.paths.size()){
                const auto& route=bot.paths[bot.activePath];
                path=int(route.phase);segments=int(route.strategic.size()+route.local.size());
                if(paths){
                    const auto first=route.local.empty()?bf::AiMapPosition{}:route.local.front();
                    const auto last=route.local.empty()?bf::AiMapPosition{}:route.local.back();
                    const auto next=route.strategic.empty()?route.target.value_or(bf::AiMapPosition{}):route.strategic.front();
                    const auto order=round.teamTactics().assignment(bot);
                    out<<"N "<<i<<" "<<bot.activeCache<<" "<<bot.pathResource<<" "<<route.flags<<" "<<route.local.size()
                       <<" "<<first.x<<" "<<first.z<<" "<<last.x<<" "<<last.z<<" "<<next.x<<" "<<next.z
                       <<" "<<route.targetXZ[0]<<" "<<route.targetXZ[1]<<" "<<route.advanceOffset<<" "<<route.targetTolerance
                       <<" "<<bot.smoothing.failureCounters[0]<<" "<<bot.potentialObstacles.size()<<" "<<bot.restrictions.size()
                       <<" "<<bot.obstaclesChanged<<" "<<order.point<<" "<<order.distance<<" "<<order.noProgress
                       <<" "<<order.entering<<" "<<order.enemy<<" "<<order.issued<<" "<<order.area<<" "<<order.destination<<"\n";
                    if(roadDetails&&kind==1){
                        if(bot.movement)if(const auto* peer=bot.movement->lowSpeedObstacle()){
                            const auto delta=peer->centre-p;
                            const auto pose=object->worldTransform();
                            out<<"K "<<i<<" "<<bot.currentEquipment<<" "<<peer->generation<<" "
                               <<simd_dot(delta,pose.columns[2].xyz)<<" "<<simd_dot(delta,pose.columns[0].xyz)<<"\n";
                        }
                        // A tilted or unsupported hull can be deliberately
                        // outside the road controller. Keep its actual axes
                        // and orientation observable independently of Q.
                        const auto transform=object->worldTransform();
                        out<<"H "<<i<<" "<<bot.currentEquipment<<" "<<transform.columns[1].y
                           <<" "<<transform.columns[2].x<<" "<<transform.columns[2].y<<" "<<transform.columns[2].z
                           <<" "<<bot.input.get(3)<<" "<<bot.input.get(0)<<"\n";
                        if(const auto row=round.teamTactics().roadObservation(bot)){
                            const auto& m=*row;
                            out<<"Q "<<i<<" "<<bot.currentEquipment<<" "<<m.blocker<<" "<<m.decision<<" "<<m.candidate
                               <<" "<<m.dx<<" "<<m.dz<<" "<<m.speed<<" "<<m.front<<" "<<m.rear<<" "<<m.width
                               <<" "<<m.gap<<" "<<m.across<<" "<<m.power<<" "<<m.turn<<" "<<m.frontRoom<<" "<<m.rearRoom
                               <<" "<<m.lanes<<" "<<m.wallMask<<" "<<m.cellMask<<" "<<m.stalled<<" "<<m.contact<<" "<<m.backing
                               <<" "<<bot.input.get(3)<<" "<<bot.input.get(0)<<" "<<m.motion<<" "<<m.advanced
                               <<" "<<m.legX<<" "<<m.legZ<<" "<<m.yieldingTo<<"\n";
                        }
                    }
                    if(order.driverTarget!=UINT32_MAX||order.blocking!=UINT32_MAX){
                        float urgency=-1;
                        for(const auto& b:bot.decisions().behaviors())
                            if(b&&*b&&(*b)->definition.urgencyGenerator=="BBChange")urgency=(*b)->urgency;
                        out<<"V "<<step<<" "<<i<<" "<<order.driverTarget<<" "<<order.vehicleX<<" "<<order.vehicleZ
                           <<" "<<urgency<<" "<<bot.plan.changedTarget<<" "<<bot.input.test(10)
                           <<" "<<order.blocking<<" "<<(bot.movement?bot.movement->sentInput():bot.input).get(1)<<"\n";
                    }
                    if(order.noProgress>30||order.detouring||order.hasBank){
                        out<<"O "<<i<<" "<<order.hasBank<<" "<<order.holding<<" "<<order.detouring<<" "<<order.steering
                           <<" "<<order.staging<<" "<<order.legs<<" "<<order.bankX<<" "<<order.bankZ<<" "<<bot.input.get(3)
                           <<" "<<bot.input.get(0)<<" "<<bot.orders().hasDirectedOrder()<<"\n";
                    }
                }
            }
            const auto& sent=bot.movement?bot.movement->sentInput():bot.input;
            auto& choice=bot.decisions().chosen();
            const auto& plan=bot.plan.plan;
            const auto index=plan?plan->behaviorId:-1;
            const auto& slots=bot.decisions().behaviors();
            const auto* action=index>=0&&size_t(index)<slots.size()&&slots[index]?slots[index]->get():nullptr;
            const char* label=action?action->definition.urgencyGenerator.c_str():"-";
            out<<"B "<<i<<" "<<player.player.team<<" "<<bot.currentEquipment<<" "<<kind<<" "
               <<p.x<<" "<<p.y<<" "<<p.z<<" "<<label<<" "<<(choice?choice->definition.urgencyGenerator.c_str():"-")
               <<" "<<(plan?int(plan->id()):-1)<<" "<<bot.plan.locked<<" "<<bot.plan.invalid<<" "<<bot.lod
               <<" "<<(wp?int(wp->id()):-1)<<" "<<(wp&&wp->completed())<<" "<<(wp&&wp->error())
               <<" "<<destination<<" "<<goal.x<<" "<<goal.z<<" "<<path<<" "<<segments
               <<" "<<sent.get(3)<<" "<<sent.get(0)<<" "<<sent.get(2)
               <<" "<<(sent.test(8)||sent.test(23))<<" "<<bot.classifiedVision.enemies.size()
               <<" "<<(model?int(*model):-1)<<" "<<(model?world.modelDefinition(*model).name:"-")<<"\n";
        }
        const auto& clock=world.spawnClock();
        out<<"R "<<step<<" "<<clock.waves<<" "<<clock.waiting<<" "<<clock.windowRemaining;
        for(int side:{1,2})out<<" "<<delayed[side]<<" "<<ready[side]<<" "<<unassigned[side]<<" "<<noObject[side];
        out<<"\n";
        out<<"W "<<awaiting[0]<<" "<<awaiting[1]<<" "<<awaiting[2]
           <<" "<<requested[0]<<" "<<requested[1]<<" "<<requested[2]<<"\n";
    }
    void finish(){
        if(!enabled())return;
        if(steering.is_open()){steering.close();demand(steering.good(),"Incomplete steering trace");}
        out.close();demand(out.good()&&samples,"Incomplete AI samples");
        std::cout<<"AI_TRACE samples="<<samples<<std::endl;
    }
};
