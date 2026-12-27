// SPDX-License-Identifier: GPL-3.0-or-later
// Read back the actual local player's views from the production frame path.
// Stream to the host on a dedicated descriptor. Never allocate device storage
// for the full screen collection or simulate a separate camera.
if(const auto* filter=std::getenv("OB42_VIEW_SURVEY")){
    #include "vehicle_clip_test.inc"
    const bool readback=!std::getenv("OB42_NO_FRAMES");
    auto sink=readback?fdopen(3,"wb"):nullptr;
    demand(!readback||sink,"Missing survey pipe");
    if(auto* q=std::getenv("OB42_QA_QUALITY"))render.setQuality(std::clamp(std::atoi(q),0,2));
    const bool gallery=std::getenv("OB42_GALLERY_ONLY");
    const bool seats=std::getenv("OB42_EXTRA_SEATS");
    const bool smoke=std::getenv("OB42_VIEW_SMOKE");
    const bool art=std::getenv("OB42_WORLD_ONLY");
    std::istringstream query(filter);std::set<std::string> wanted;
    for(std::string key;query>>key;)wanted.insert(key);
    std::vector<unsigned char> rgba;
    unsigned entered=0,visited=0,views=0,missing=0,observations=0,images=0,restricted=0;
    const auto spawn=g->soldier->state().object.worldTransform();
    // Match the APK's sequence: the camera and geometry are drawn before
    // the spawner frame tail can reattach a load to its updated mount.
    bool pendingFrame=false;
    auto finishView=[&]{
        if(pendingFrame)g->finish(1.f/30);
        pendingFrame=false;
    };
    auto advance=[&](int bits=0,int seat=0,int pressed=0,float dx=0,float dy=0,float forward=0,float strafe=0){
        auto frame=w.frames();keys={};keys.held=bits;keys.seatRequest=seat;keys.pressed=pressed;keys.dx=dx;keys.dy=dy;keys.forward=forward;keys.strafe=strafe;
        for(int t=0;t<4&&frame==w.frames();++t){
            finishView();
            g->frame(1./30,keys);ui.update(1.f/30);pendingFrame=true;
        }
        demand(w.frames()!=frame,"No simulation step for view test");
    };
    const auto width=std::getenv("OB42_VIEW_WIDTH")?std::clamp(std::atoi(std::getenv("OB42_VIEW_WIDTH")),540,display.w):display.w;
    auto matrix=[&](const M4& pose){
        for(int k=0;k<4;++k){auto v=pose.columns[k].xyz;
            std::cout<<" "<<v.x<<" "<<v.y<<" "<<v.z;
            demand(simd::all(simd::isfinite(v)),"Nonfinite seat transform");
        }
    };
    for(size_t n=0;n<pads.size();++n){
        auto& bay=pads[n];if(!wanted.count("*")&&!wanted.count(bay.key)&&!wanted.count(bay.vehicle))continue;
        std::set<int> covered;
        std::map<int,unsigned> heldFrames;
        unsigned attempt=0;
        auto visit=[&]()->bool{
            finishView();
            phase="survey-"+bay.key+"-"+bay.vehicle;
            auto id=live(bay);
            if(!w.visitParkBay(n)){std::cout<<"BLOCKED "<<bay.key<<" "<<bay.vehicle<<std::endl;++missing;return true;}
            demand(w.drivenModel()==id,"Incorrect vehicle selection");
            if(!attempt)++entered;
            auto& d=w.dynamics(id);auto& graph=d.graph;
            auto positions=vehiclePositions(graph);
            auto activeSeat=[&](){
                const auto owner=w.occupiedControlNode();
                return std::find_if(positions.begin(),positions.end(),[&](const auto& p){return owner==p.owner;});
            };
            auto verify=[&](){
                const auto here=activeSeat();
                demand(w.drivenModel()==id&&here!=positions.end()&&here->id+1==w.seatNumber(),"Seat or control mismatch");
                demand(g->soldier->state().object.parent==&graph.nodes.at(here->seat)->object,"Incorrect parent after seat change");
                demand(bool(g->soldier->state().object.flags&1)==here->seatless,"Incorrect direct seat attachment flags");
                if(std::getenv("OB42_VERIFY_TRANSFER")){
                    for(int number=1;number<=9;++number){
                        const auto index=number-1;
                        const bool expected=here->id!=index&&here->permits(index)&&std::any_of(positions.begin(),positions.end(),[&](const auto& p){
                            return p.id==index&&!d.destroyed(p.owner);
                        });
                        demand(w.canSelectSeatNumber(number)==expected,"Invalid live numbered-seat choice");
                    }
                    for(int dir:{1,-1}){
                        int expected=0;
                        for(int n=1;n<9&&!expected;++n){
                            const int index=(here->id+9+n*dir)%9;
                            for(auto& target:positions)if(target.id==index&&here->permits(index)&&!d.destroyed(target.owner)){
                                expected=index+1;break;
                            }
                        }
                        demand(w.nextSeatNumber(dir)==expected,"Seat control skipped a permitted position");
                    }
                }
            };
            auto nextUse=w.frames()<33?33:w.frames();
            auto reenter=[&](const VehiclePosition& next){
                finishView();
                phase="door-"+bay.key+"-"+std::to_string(next.id+1);
                const auto entry=vehicleEntryPoint(graph,next.owner);
                if(!entry)return false;
                if(w.driving()){
                    if(w.frames()<nextUse)tickPark(unsigned(nextUse-w.frames()));
                    auto old=w.seatNumber();
                    if(w.offsetSeatView())w.selectCamera(VehicleCameraCommand::Cockpit);
                    advance(0,0,Controls::Use);
                    std::cout<<"EXIT "<<bay.key<<" "<<*old<<" "<<!w.driving()<<" "<<w.playerState().alive<<std::endl;
                    if(w.driving()||!w.playerState().alive)return false;
                    demand(!g->soldier->seated()&&!w.usesOutsideHud()&&!w.occupiedControlNode(),"Seat retained after exiting");
                    finishView();
                    g->soldier->relocateLiving(spawn);
                    tickPark(32);
                }
                demand(w.playerState().alive,"Player died on the way to the entry");
                auto dest=spawn;
                dest.columns[3].xyz=graph.nodes[*entry]->object.worldPosition();
                g->soldier->relocateLiving(dest);
                advance(0,0,Controls::Use);
                std::cout<<"DOOR "<<bay.key<<" "<<next.id+1<<" "<<*entry<<" "<<w.seatNumber().value_or(0)<<std::endl;
                if(w.drivenModel()!=id||w.seatNumber()!=next.id+1)return false;
                nextUse=w.frames()+32;
                verify();return true;
            };
            auto inspect=[&]()->bool{
                demand(w.driving()&&w.drivenModel()==id,"Player left vehicle during camera survey");
                const int seat=*w.seatNumber();
                auto pos=activeSeat();
                verify();
                demand(pos!=positions.end(),"No position for camera");
                auto& def=graph.model.nodes.at(pos->camera);
                auto& control=graph.model.nodes.at(pos->owner);
                auto offset=def.properties.count("outsidehudoffset")?def.vector("outsidehudoffset"):V3{};
                const bool observe=w.offsetSeatView();
                const bool first=!heldFrames.count(seat);
                if(first)++visited;
                std::string prefix=bay.key+"-"+std::to_string(seat);
                std::cout<<"CAM "<<prefix<<" "<<bay.vehicle<<" "<<control.name<<" "<<def.name
                         <<" owner="<<pos->owner<<" camera="<<pos->camera<<" seat="<<pos->seat<<" count="<<pos->cameras.size()
                         <<" direct="<<pos->seatless<<" next="<<w.nextSeatNumber(1)<<" prev="<<w.nextSeatNumber(-1)
                         <<" profile="<<int(touchProfile(w))<<" observe="<<observe
                         <<" offset="<<offset.x<<"/"<<offset.y<<"/"<<offset.z
                         <<" free="<<d.cameraStates.at(pos->camera).togglesMouseLook()<<" fov="<<g->vehicleFov<<std::endl;
                auto snap=[&](const char* mode){
                    auto code=prefix+"-"+mode;
                    phase=code+"-"+bay.vehicle;
                    demand(w.drivenModel()==id&&w.seatNumber()==seat,"Changed seat before view capture");
                    if(w.firstPersonVehicleCamera()){
                        const auto camera=w.cameraObjectWorld();
                        auto expected=camera;
                        const auto& shake=w.vehicleFrameShake();
                        auto shift=shake.columns[3].xyz;
                        if(w.usesOutsideHud())shift+=offset;
                        expected.columns[3].xyz=originalTransformPoint(camera,shift);
                        const auto delta=simd_distance(expected.columns[3].xyz,g->camera.columns[3].xyz);
                        std::cout<<"EYE "<<code<<" delta="<<delta<<" owner="<<pos->owner<<" mode="<<int(w.vehicleCameraMode())<<std::endl;
                        if(std::getenv("OB42_CHECK_EYE"))demand(delta<.01f,"Incorrect local eye offset");
                        if(std::getenv("OB42_EYE_REPORT")){
                            const auto eye=expected.columns[3].xyz;
                            const auto dir=expected.columns[2].xyz;
                            std::cout<<"MOUNT "<<code<<" gap="<<eye.y-g->terrain.heightAt(eye.x,eye.z)
                                     <<" y="<<eye.y<<" slope="<<dir.y<<" x="<<dir.x<<" z="<<dir.z
                                     <<" elevation="<<std::asin(std::clamp(float(dir.y),-1.f,1.f))*57.29577951f
                                     <<" base="<<w.modelWorld(id,0).columns[3].y<<std::endl;
                        }
                    }
                    render.render(width,display.h,1.f/30);
                    if(!art)ui.paint(paint);
                    demand(glGetError()==GL_NO_ERROR,"GL error on cockpit draw");
                    ++views;
                    auto basis=originalRigidInverse(w.modelWorld(id,pos->owner));
                    std::cout<<"VIEW "<<code<<" "<<w.firstPersonVehicleCamera()<<" "<<w.usesOutsideHud()
                             <<" "<<render.vehiclePartsDrawn(id)<<" "<<g->vehicleFov;
                    matrix(originalMatrixMultiply(g->camera,basis));std::cout<<std::endl;
                    std::cout<<"PANEL "<<code<<" "<<render.panelDraws<<" "<<render.panelSides<<" "<<render.panelMasks<<std::endl;
                    if(std::getenv("OB42_HELD_EYES")&&w.firstPersonVehicleCamera()){
                        for(size_t load=0;load<w.modelCount();++load)if(w.dynamics(load).heldBy==&d){
                            const auto& item=w.modelDefinition(load);const auto& mount=*item.spawnPlacement;
                            const auto loc=originalMatrixMultiply(w.modelWorld(load,0),originalRigidInverse(g->camera));
                            std::cout<<"HELD_EYE "<<code<<" "<<item.name<<" owner="
                                     <<graph.modelIndex.controlOwner(mount.parentNode).value_or(SIZE_MAX)
                                     <<" rendered="<<render.vehiclePartsDrawn(load);
                            matrix(loc);std::cout<<std::endl;
                        }
                    }
                    if(std::getenv("OB42_VIEW_MESHES")){
                        auto record=[&](size_t i,const std::string& label,const std::string& name,M4 pose,V3 scale){
                            if(name.empty())return;
                            for(size_t k=0;k<3;++k)pose.columns[k]*=scale[k];
                            std::cout<<"MODEL "<<code<<" "<<i<<" "<<label<<" "<<name<<" "<<graph.model.nodes[i].name;
                            matrix(originalMatrixMultiply(pose,originalRigidInverse(g->camera)));std::cout<<std::endl;
                        };
                        auto poseCheck=[&](size_t parent,const M4& pose){
                            if(!w.firstPersonVehicleCamera())return;
                            auto relative=w.vehicleEyeSpace(parent,pose);
                            auto reference=originalMatrixMultiply(w.modelWorld(id,parent)*pose,originalRigidInverse(g->camera));
                            auto moving=originalMatrixMultiply(relative,originalRigidInverse(w.vehicleFrameShake()));
                            auto delta=simd_distance(moving.columns[3].xyz,reference.columns[3].xyz);
                            std::cout<<"LOCAL "<<code<<" "<<parent<<" "<<delta;
                            matrix(relative);std::cout<<std::endl;
                        };
                        for(size_t i=0;i<graph.model.nodes.size();++i){
                            auto& node=graph.model.nodes[i];
                            if(graph.modelIndex.controlOwner(i)!=pos->owner)continue;
                            if((node.seatedAlternative||!node.seatedMesh.empty())&&node.parent>=0){
                                auto parent=w.modelWorld(id,node.parent);
                                poseCheck(node.parent,node.seatedRelative);
                                record(i,node.seatedUntilExit?"entry":"cockpit",node.seatedMesh,parent*node.seatedRelative,node.seatedScale);
                                for(auto& v:node.seatedParts)record(i,"child",v.mesh,parent*v.relative,v.scale);
                            }
                        }
                        for(auto& a:graph.model.distanceRender)if(bf::vehicleDistanceInteriorLeaf(a,0)&&graph.modelIndex.controlOwner(a.lodNode)==pos->owner){
                            auto& near=a.levels[0];
                            poseCheck(a.lodNode,near.relative);
                            record(a.lodNode,"near",near.mesh,w.modelWorld(id,a.lodNode)*near.relative,near.meshScale);
                        }
                    }
                    if(!readback)return;
                    // Always exercise the full cycle, but retain only the
                    // eyes and the requested exterior samples in a gallery.
                    const bool outside=std::getenv("OB42_GALLERY_EXTERIOR")&&
                        ((!std::strcmp(mode,"chase")&&
                          (covered.empty()||std::getenv("OB42_GALLERY_CREW")))||
                         (!std::strcmp(mode,"front")&&covered.empty()));
                    if(gallery&&!outside&&std::strcmp(mode,"in")&&
                       (std::strcmp(mode,"next")||!w.firstPersonVehicleCamera()||!w.usesOutsideHud()))return;
                    const int bytes=width*display.h*4;
                    auto readPixels=[&](std::vector<unsigned char>& target){
                        target.resize(bytes);
                        glReadPixels(0,0,width,display.h,GL_RGBA,GL_UNSIGNED_BYTE,target.data());
                        demand(glGetError()==GL_NO_ERROR,"GL error on cockpit readback");
                    };
                    auto writeImage=[&](const std::string& name,std::vector<unsigned char>& pixels){
                        ++images;
                        for(int k=0;k<bytes;k+=4)std::swap(pixels[k],pixels[k+2]);
                        uint32_t header[]={uint32_t(54+bytes),0,54,40,unsigned(width),unsigned(display.h),0x200001,0,unsigned(bytes),0,0,0,0};
                        fprintf(sink,"%s %d\n",name.c_str(),bytes+54);
                        fwrite("BM",1,2,sink);fwrite(header,1,sizeof header,sink);
                        demand(fwrite(pixels.data(),1,bytes,sink)==size_t(bytes),"Short frame write");
                    };
                    readPixels(rgba);
                    if(std::getenv("OB42_VIEW_CONTRAST")&&w.firstPersonVehicleCamera()&&
                       !w.usesOutsideHud()&&render.panelDraws){
                        // A second exposure of the identical scene isolates the
                        // ordinary exterior without assuming any texture colour.
                        // Do not step the simulation or touch collision or LOD data.
                        demand(art,"Contrast readback requires OB42_WORLD_ONLY");
                        const auto ticks=w.frames();
                        const auto parts=render.vehiclePartsDrawn(id),panels=render.panelDraws;
                        std::vector<ObjectNode*> visible;
                        for(size_t i=0;i<graph.nodes.size();++i){
                            auto& source=graph.model.nodes[i];
                            auto& object=graph.nodes[i]->object;
                            if(!(object.flags&2)||source.mesh.empty()||source.seatedAlternative||
                               !source.seatedMesh.empty()||!source.seatedParts.empty())continue;
                            visible.push_back(&object);
                        }
                        for(auto* obj:visible)obj->flags&=~2u;
                        render.render(width,display.h,0);
                        for(auto* obj:visible)obj->flags|=2u;
                        const auto removed=render.vehiclePartsDrawn(id);
                        demand(panels==render.panelDraws,"Reference lost the observation panel");
                        std::vector<unsigned char> background,repeated;
                        readPixels(background);
                        render.render(width,display.h,0);
                        readPixels(repeated);
                        demand(w.frames()==ticks&&render.vehiclePartsDrawn(id)==parts&&
                               render.panelDraws==panels,"Reference changed the live frame");
                        size_t changed=0;
                        for(int k=0;k<bytes;k+=4)
                            if(std::memcmp(rgba.data()+k,repeated.data()+k,3))++changed;
                        std::cout<<"CONTRAST "<<code<<" width="<<width<<" height="<<display.h
                                 <<" parts="<<parts<<" reference="<<removed<<" changed="<<changed<<std::endl;
                        writeImage(code+"ref",background);
                    }
                    writeImage(code,rgba);
                };
                advance();advance();
                demand(w.firstPersonVehicleCamera()&&!w.usesOutsideHud(),"Entry inherited an offset view");
                if(first)snap("in");
                if(first&&!smoke&&observe){
                    ++observations;
                    advance(Controls::FreeLook);advance(Controls::FreeLook);snap("aim");
                    advance();demand(!w.usesOutsideHud(),"Held offset persisted after release");
                    if(std::getenv("OB42_VERIFY_RETURN"))snap("back");
                }
                if(std::getenv("OB42_STATION_FLOOR")&&!pos->seatless){
                    finishView();
                    w.selectCamera(VehicleCameraCommand::Chase);
                    tickPark(35);advance();
                    snap("fit");
                    auto rider=g->soldier->state().object.worldTransform();
                    float low=INFINITY,high=-INFINITY;
                    for(const auto& part:g->body->parts){
                        if(!soldierVisualPartVisible(part.definition,false,true,0))continue;
                        for(const auto& shape:part.geometry.mesh.parts)for(const auto& v:shape.vertices){
                            auto point=originalTransformPoint(rider,v.position*part.definition.scale);
                            float gap=point.y-g->terrain.heightAt(point.x,point.z);
                            low=std::min(low,gap);high=std::max(high,gap);
                        }
                    }
                    auto at=w.modelWorld(id,pos->seat).columns[3].xyz;
                    auto start=w.modelWorld(id,0).columns[3].xyz;
                    auto use=vehicleEntryPoint(graph,pos->owner);
                    std::cout<<"FLOOR "<<prefix<<" "<<bay.vehicle<<" low="<<low<<" high="<<high
                             <<" seat="<<at.y-start.y<<" anchor="<<start.y-g->terrain.heightAt(start.x,start.z)
                             <<" rider="<<rider.columns[3].y-start.y<<" flags="<<graph.model.nodes[pos->seat].seatFlags
                             <<" entry="<<(use?w.modelWorld(id,*use).columns[3].y-start.y:-99.f)<<std::endl;
                    w.selectCamera(VehicleCameraCommand::Cockpit);advance();
                }
                if(const auto* steps=std::getenv("OB42_VIEW_PATH")){
                    // Exercise the real controller and renderer along a continuous
                    // two-axis arc, both while still and during translation.
                    const int count=std::clamp(std::atoi(steps),1,26*26);
                    const bool hold=std::getenv("OB42_PATH_OBSERVE");
                    const auto start=w.modelWorld(id,0);
                    for(int frame=0;frame<count;++frame){
                        const int direction=frame<count/4||frame>=3*count/4?1:-1;
                        const int vertical=(frame*4/count)%2?1:-1;
                        advance(hold?Controls::FreeLook:0,0,0,24.f*direction,18.f*vertical,
                                frame>=count/2?.85f:0.f,frame>=count*3/4?.35f:0.f);
                        std::string step="sweep";
                        step+=char('a'+frame/26);
                        step+=char('a'+frame%26);
                        snap(step.c_str());
                    }
                    const auto travel=simd_distance(start.columns[3].xyz,w.modelWorld(id,0).columns[3].xyz);
                    std::cout<<"PATH "<<prefix<<" steps="<<count<<" travel="<<travel<<std::endl;
                    advance();
                }
                if(std::getenv("OB42_VIEW_SHAKE")){
                    // Compare actual scripted shake with a controlled six-axis
                    // test. Keep all original camera controls live.
                    CameraShakeDefinition test;
                    test.name="CameraMotionProbe";test.duration=.4f;test.enabled=true;
                    test.pitch={2.5f,8.f};test.yaw={1.5f,7.f};test.roll={3.5f,10.f};
                    test.leftRight={.008f,5.f};test.upDown={.005f,3.f};test.inOut={.003f,6.f};
                    const CameraShakeDefinition* authored=nullptr;
                    float largest=0;
                    for(const auto& [name,d]:g->shakes.states){
                        float size=std::abs(d.pitch.amplitude)+std::abs(d.roll.amplitude)+std::abs(d.yaw.amplitude);
                        if(d.duration>0&&size>largest){largest=size;authored=&d;}
                    }
                    for(auto effect:{authored,static_cast<const CameraShakeDefinition*>(&test)}){
                        if(!effect)continue;
                        std::string label=effect==authored?"script":"motion";
                        const int held=observe&&!std::getenv("OB42_SHAKE_PRIMARY")?Controls::FreeLook:0;
                        advance(held);
                        snap((label+"base").c_str());
                        const auto frames=render.panelDraws;
                        int lost=0;
                        g->soldier->triggerCameraShake(*effect);
                        for(int s=0;s<8;++s){
                            advance(held);
                            snap((label+char('a'+s)).c_str());
                            if(frames!=render.panelDraws)++lost;
                        }
                        for(int s=0;s<120&&g->soldier->cameraShakeState().active();++s)advance(held);
                        advance(held);snap((label+"end").c_str());
                        std::cout<<"SHAKE "<<prefix<<" "<<label<<" state="<<effect->name<<" frames="<<frames
                            <<" changes="<<lost<<" return="<<render.panelDraws<<std::endl;
                        if(std::getenv("OB42_CHECK_SHAKE"))demand(!lost&&render.panelDraws==frames,"Panel changed during camera shake");
                        advance();
                    }
                }
                if(first&&!smoke&&std::getenv("OB42_VERIFY_CYCLE")){
                    if(observe){
                        w.selectCamera(VehicleCameraCommand::Cockpit);advance();snap("toggle");
                        w.selectCamera(VehicleCameraCommand::Cockpit);advance();
                        demand(!w.usesOutsideHud(),"F9 toggle did not return to initial view");
                    }
                    w.selectCamera(VehicleCameraCommand::Cycle);advance();snap("next");
                    for(int c=0;c<7&&(!w.firstPersonVehicleCamera()||w.usesOutsideHud());++c){
                        if(std::getenv("OB42_ALL_VIEWS")&&!w.firstPersonVehicleCamera()){
                            const auto view=w.vehicleCameraMode();
                            snap(view==VehicleCameraMode::Chase?"chase":view==VehicleCameraMode::Front?"front":"flyby");
                            demand(render.panelDraws==0,"A first-person panel remained in the external view");
                            if(std::getenv("OB42_CHECK_EXTERIOR"))
                                demand(render.vehiclePartsDrawn(id)>0,"External camera lost the visible body");
                        }
                        w.selectCamera(VehicleCameraCommand::Cycle);advance();
                    }
                    demand(w.firstPersonVehicleCamera()&&!w.usesOutsideHud(),"Cockpit could not be restored");
                    snap("restored");
                }
                if(const char* t=std::getenv("OB42_SEAT_HOLD")){
                    phase=prefix+"-seated";
                    const auto steps=unsigned(std::max(0,std::atoi(t)));
                    auto inspectState=[&](unsigned step){
                        auto a=d.armorFor(0);
                        auto actor=g->soldier->obstacleArmor();
                        auto where=w.modelWorld(id,0);
                        auto point=where.columns[3].xyz;
                        auto p=g->soldier->state().object.worldPosition();
                        std::cout<<"HELD "<<prefix<<" step="<<step<<" clock="<<w.frames()
                            <<" model="<<w.drivenModel().value_or(SIZE_MAX)<<" wanted="<<id
                            <<" seat="<<w.seatNumber().value_or(0)<<" seated="<<g->soldier->seated()
                            <<" alive="<<w.playerState().alive<<" death="<<w.deathCameraActive()
                            <<" lives="<<w.respawns()<<" health="<<(actor?actor->hitpoints:-1)
                            <<" hp="<<(a?a->hitpoints:-1)<<" wreck="<<d.destroyed()<<" removed="<<d.removed()
                            <<" up="<<where.columns[1].y<<" speed="<<simd_length(d.body.linear.velocity)
                            <<" xyz="<<point.x<<"/"<<point.y<<"/"<<point.z<<" actor="<<p.x<<"/"<<p.y<<"/"<<p.z
                            <<" outside="<<w.combatAreaState().elapsed()<<" playing="<<w.conquestState()->playing()<<std::endl;
                    };
                    const bool detail=std::getenv("OB42_LOG_STEPS");
                    auto& held=heldFrames[seat];
                    inspectState(held);
                    while(held<steps){
                        advance();
                        const bool lost=w.drivenModel()!=id||w.seatNumber()!=seat;
                        if(!lost)++held;
                        if(detail||held==steps||lost)inspectState(held);
                        if(!lost)continue;
                        // An autonomous engine starts when the stand releases it.
                        // Exercise its real death/redeployment route and resume only
                        // the remaining live ticks on a verified new instance.
                        const auto& nodes=graph.model.nodes;
                        const bool autonomous=std::any_of(nodes.begin(),nodes.end(),[](const auto& def){
                            auto i=def.properties.find("setenginetype");
                            if(def.type!="engine"||i==def.properties.end())return false;
                            auto type=canonical(i->second);
                            return type=="c_etrocket"||type=="c_ettorpedo";
                        });
                        demand(autonomous&&d.destroyed()&&!w.driving()&&!w.playerState().alive&&
                               w.deathCameraActive()&&!w.usesOutsideHud(),"Unexpected loss of seat or death camera");
                        const auto lives=w.respawns();
                        draw();demand(glGetError()==GL_NO_ERROR,"Death camera draw failed");
                        for(int t=0;t<1600;++t){
                            auto replacement=w.parkVehicle(n);
                            if(w.playerState().alive&&replacement&&*replacement!=id)break;
                            if(t%30==0&&!w.playerState().alive)for(auto& point:w.spawnMenuGroups())
                                if(point.active&&point.team==int(f.team)&&w.chooseSpawnGroup(point.id)){
                                    ui.spawn.close();break;
                                }
                            advance();
                        }
                        demand(w.respawns()>lives&&w.playerState().alive&&!w.deathCameraActive()&&!g->soldier->seated()
                               &&!w.driving()&&live(bay)!=id,"Replacement player or vehicle unavailable");
                        std::cout<<"REDEPLOY "<<prefix<<" from="<<id<<" to="<<live(bay)<<" observed="<<held<<std::endl;
                        return false;
                    }
                    verify();
                    snap("steady");
                }
                if(std::getenv("OB42_DRIVE")&&pos->owner==0){
                    const auto start=w.modelWorld(id,0);
                    phase=prefix+"-drive";
                    for(int s=0;s<42;++s)advance(0,0,0,0,0,1,s>15?.5f:0.f);
                    snap("moving");
                    const auto run=w.modelWorld(id,0);
                    std::cout<<"MOTION "<<prefix<<" travel="<<simd_distance(start.columns[3].xyz,run.columns[3].xyz)
                             <<" velocity="<<simd_length(d.body.linear.velocity)<<std::endl;
                    if(observe){advance(Controls::FreeLook);snap("driving");advance();}
                }
                if(!smoke&&std::getenv("OB42_TRAVERSE")){
                    for(int n=0;n<110;++n)advance(0,0,0,0,40);
                    snap("limitone");
                    for(int n=0;n<160;++n)advance(0,0,0,0,-40);
                    snap("limittwo");
                    for(int n=0;n<90;++n)advance(0,0,0,0,22);
                    snap("neutral");
                }
                if(!smoke&&std::getenv("OB42_PAN")){
                    for(int s=0;s<16;++s)advance(0,0,0,14.f,s<8?4.f:-4.f);
                    snap("turn");
                    if(observe){advance(Controls::FreeLook);snap("look");advance();}
                    for(int s=0;s<32;++s)advance(0,0,0,-14.f,s<16?-5.f:5.f);
                    snap("other");
                }
                covered.insert(seat);
                return true;
            };
            advance();
            const int driver=w.seatNumber().value_or(1);
            std::cout<<"AVAILABLE "<<bay.key<<" "<<positions.size()<<" "<<driver;
            for(auto& target:positions){
                std::cout<<" "<<target.id+1<<"@"<<target.owner<<"@"<<(vehicleEntryPoint(graph,target.owner)?"entry":"linked");
                for(int link:target.allowedPositionIds)std::cout<<":"<<link+1;
            }
            std::cout<<std::endl;
            if(!covered.count(driver)&&!inspect())return false;
            std::set<int> inaccessible;
            if(seats){
                // Scripted controllers may own a camera, but neither an
                // entrance nor a permitted incoming seat link. Prove
                // reachability from *every* door, including indirect paths.
                std::set<int> reachable;
                for(const auto& p:positions)if(vehicleEntryPoint(graph,p.owner))reachable.insert(p.id);
                for(size_t pass=0;pass<positions.size();++pass){
                    auto before=reachable.size();
                    for(const auto& p:positions)if(reachable.count(p.id))
                        for(const auto& q:positions)if(q.id>=0&&q.id<9&&p.permits(q.id))reachable.insert(q.id);
                    if(reachable.size()==before)break;
                }
                demand(reachable.count(driver-1),"Entered an inaccessible station");
                for(auto& next:positions){
                    if(covered.count(next.id+1))continue;
                    if(!reachable.count(next.id)){
                        demand(!vehicleEntryPoint(graph,next.owner)&&!w.canSelectSeatNumber(next.id+1),
                               "An authored control-only node is selectable");
                        const auto prior=w.occupiedControlNode();
                        if(next.id>=0&&next.id<9)advance(0,next.id+1);
                        demand(prior==w.occupiedControlNode()&&w.drivenModel()==id,
                               "Seat restrictions were bypassed");
                        std::cout<<"CONTROL_ONLY "<<bay.key<<" "<<next.id+1<<" "<<graph.model.nodes[next.owner].name
                                 <<" camera="<<graph.model.nodes[next.camera].name<<" noEntry=1 incoming=0"<<std::endl;
                        inaccessible.insert(next.id+1);
                        continue;
                    }
                    auto here=activeSeat();
                    if(next.id<0||next.id>=9||!here->permits(next.id)){
                        if(!reenter(next)){
                            ++missing;
                            std::cout<<"NO_DOOR "<<bay.key<<" "<<next.id+1<<std::endl;
                            if(!w.driving())break;
                            continue;
                        }
                    }else{
                        if(std::getenv("OB42_VERIFY_TRANSFER"))w.selectCamera(VehicleCameraCommand::Cycle);
                        advance(0,next.id+1);
                    }
                    if(w.seatNumber()!=next.id+1){++missing;std::cout<<"NO_SEAT "<<bay.key<<" "<<next.id+1<<std::endl;continue;}
                    if(!inspect())return false;
                }
            }
            if(std::getenv("OB42_VERIFY_DOOR")&&w.driving()){
                const auto start=std::find_if(positions.begin(),positions.end(),[&](const auto& pos){return pos.id+1==driver;});
                demand(start!=positions.end(),"No initial position");
                if(!reenter(*start)){
                    ++missing;
                    std::cout<<"NO_RETURN "<<bay.key<<" "<<driver<<std::endl;
                }else{
                    advance();
                    demand(w.firstPersonVehicleCamera()&&!w.usesOutsideHud(),"Seat offset leaked through exit and re-entry");
                }
            }
            demand(!seats||covered.size()+inaccessible.size()==positions.size(),"Seat coverage incomplete");
            restricted+=unsigned(inaccessible.size());
            return true;
        };
        while(!visit())demand(++attempt<=12,"Unable to finish observation after redeployment");
    }
    finishView();
    if(sink)fclose(sink);
    std::cout<<"SURVEY entered="<<entered<<" seats="<<visited<<" offset="<<observations<<" frames="<<views
             <<" missing="<<missing<<" images="<<images<<" controlOnly="<<restricted<<std::endl;
    demand(entered>0&&!missing,"Unusable park entries in survey");
    return 0;
}
