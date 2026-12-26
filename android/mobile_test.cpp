// SPDX-License-Identifier: GPL-3.0-or-later
#include "front.hpp"
#include "assist.hpp"
#include "camera.hpp"
#include "collision_transform.hpp"
#include "vehicle_entry.hpp"
#include "tests/seat_entry.hpp"
#include <iomanip>
#include <iostream>
using namespace mobile;

static void unitTests(){
    Controls road;
    for(int sign:{1,-1}){
        road.strafe=sign*.29f;
        demand(road.stickSteering(Ground)==0,"Small stick drift turned the vehicle");
        road.strafe=sign*.31f;
        demand(road.stickSteering(Ground)==sign,"Steering did not engage");
        road.strafe=sign*.28f;
        demand(road.stickSteering(Ground)==sign,"Steering chattered at threshold");
        road.strafe=sign*.26f;
        demand(road.stickSteering(Ground)==0,"Steering remained latched");
        for(auto mode:{Fixed,Water,Flight})demand(road.stickSteering(mode)==sign,"Steering changed other seats");
    }
    auto origin=matrix_identity_float4x4;
    auto moved=origin;moved.columns[3].xyz=V3{0,.2f,-1.25f};
    const auto reverse=VehicleRunningGear::motion(origin,moved);
    demand(reverse&&reverse->forward==-1.25f&&reverse->turn==0&&reverse->side==0,"Reverse wheel path");
    moved.columns[3].z=15;
    demand(!VehicleRunningGear::motion(origin,moved),"Teleport advanced running gear");
    auto yaw=origin;const float angle=.4f;
    yaw.columns[0].xyz=V3{std::cos(angle),0,-std::sin(angle)};
    yaw.columns[2].xyz=V3{std::sin(angle),0,std::cos(angle)};
    auto pivot=VehicleRunningGear::motion(origin,yaw);
    demand(pivot&&std::fabs(pivot->turn-angle)<.00001f,"Incorrect yaw sign");
    const GroundTravel travel{pivot->forward,pivot->turn};
    demand(std::fabs(travel.at(-2)-.8)<.00001&&std::fabs(travel.at(2)+.8)<.00001,"Stationary turn");
    const auto rim=WheelEnvelope::measure(V3{-.1f,-.5f,-.5f},V3{.1f,.5f,.5f},V3{1,1,1});
    demand(rim.radius==.5f&&rim.below(V3{1,0,0})==.5f,"Masked corners lifted a wheel");
    demand(WheelEnvelope::measure(V3{0,-.08f,-.11f},V3{0,.08f,.11f},V3{1,1,1}).radius==.11f,"Cropped roller");
    demand(!WheelEnvelope::measure(V3{-.1f,-.1f,-2},V3{.1f,.1f,2},V3{1,1,1}).radius,"Skid mistaken for a tyre");
    {
        VehicleModel m;m.nodes.resize(2);
        m.nodes[0].type="playercontrolobject";
        m.nodes[1].type="spring";m.nodes[1].parent=0;
        VehicleCollisionGraph g(m,{});
        VehicleRunningGear gear(origin);gear.wheel(g,1,.5f,true);
        auto move=[&](float dz,bool carried=false){
            auto& root=g.nodes[0]->object;
            root.world.columns[3].z+=dz;
            gear.advance(g,carried);
            auto visual=origin;demand(gear.pose(g,1,visual),"Missing landing wheel pose");
            return std::atan2(visual.columns[1].z,visual.columns[1].y);
        };
        demand(move(1)==0,"Airborne tyre spun with flight speed");
        gear.contact(1,V3{0,0,1},true);
        gear.contact(1,V3{},false);
        demand(move(1)==0,"Wheel spun on a moving deck while parked");
        gear.contact(1,V3{0,0,.5f},true);
        demand(std::fabs(move(1)-1)<.0001f,"Wheel missed relative deck motion");
        demand(std::fabs(move(1)-1)<.0001f,"Stale deck contact after takeoff");
        g.nodes[1]->terrainIntersection=true;
        demand(std::fabs(move(-.5f))<.0001f,"Ground wheel missed reverse travel");
        demand(move(1,true)==0&&move(1)==0,"Carrier motion changed a held wheel");
        demand(std::fabs(move(.5f)-1)<.0001f,"Released wheel did not resume");
    }
    const V2 delta={.12f,.02f},error={1,.15f};
    demand(simd_all(assistedDelta(delta,error,0,5,true)==delta),"Disabled assist moved the view");
    demand(simd_all(assistedDelta(V2{},error,.8f,5,false)==V2{}),"Idle drift");
    demand(simd_all(assistedDelta(-delta,error,1,5,true)==-delta),"Did not release on swipe away");
    demand(simd_all(assistedDelta(delta,error,1,.1f,true)==delta),"Outside assist area");
    demand(assistedDelta(V2{},error,.6f,5,true).x>0,"No attraction during aim");
    demand(!aimError(matrix_identity_float4x4,V3{0,0,-1},85),"Behind camera");
    demand(!aimError(matrix_identity_float4x4,V3{0,0,98},85),"Out of reach");
    auto p=aimError(matrix_identity_float4x4,V3{.4f,.5f,12},85);
    demand(p&&p->x>0&&p->y<0,"Wrong view axes");
}
static void shot(Display& display,const std::string& path){
    int bytes=display.w*display.h*4;
    std::vector<uint8_t> pixels(bytes);
    glReadPixels(0,0,display.w,display.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    for(int i=0;i<bytes;i+=4)std::swap(pixels[i],pixels[i+2]);
    uint32_t header[]={uint32_t(54+bytes),0,54,40,unsigned(display.w),unsigned(display.h),0x200001,0,unsigned(bytes),0,0,0,0};
    std::ofstream(path,std::ios::binary).write("BM",2).write((char*)header,sizeof(header)).write((char*)pixels.data(),bytes);
}
static void drive(Match& g,const std::string& vehicle,const std::string& output,bool record){
    const auto modTest=std::getenv("OB42_MOD");
    auto& w=*g.world;
    size_t i=0;
    for(;i<w.modelCount();i++)if(w.modelDefinition(i).name==vehicle&&!w.modelRemoved(i))break;
    demand(i<w.modelCount(),"Vehicle unavailable");
    auto& d=w.dynamics(i);
    auto door=testEntryDoor(d.graph);demand(bool(door),"Vehicle lacks driver entry");
    g.soldier->state().object.setPhysicsPosition(d.graph.nodes[*door]->object.worldPosition());
    Controls input;input.pressed=Controls::Use;
    auto step=[&]{g.frame(1./30,input);g.finish(1.f/30);};
    for(int f=0;f<6;f++)step();
    demand(w.drivenModel()==i,"Vehicle entry failed");
    if(w.seatNumber()!=1&&w.canSelectSeatNumber(1)){
        input.seatRequest=1;
        for(int f=0;f<6;f++)step();
    }
    std::cout<<"SEAT "<<vehicle<<" seat="<<w.seatNumber().value_or(0)<<" control="<<w.occupiedControlNode().value_or(SIZE_MAX)
             <<" driver="<<w.driving()<<" tracked="<<g.rigs[i].tracks.size()<<"\n";
    w.selectCamera(VehicleCameraCommand::Chase);
    std::map<size_t,M4> initial;
    std::map<size_t,V2> uv;
    std::map<size_t,std::vector<V3>> vertices;
    for(auto& [n,s]:d.springs)initial[n]=d.graph.nodes[n]->object.relativeTransform();
    for(auto& [n,t]:g.rigs[i].tracks){
        uv[n]=t->textureOffset;
        for(auto& p:t->mesh.parts)for(auto& v:p.vertices)vertices[n].push_back(v.position);
        std::cout<<"track "<<n<<" bones="<<t->boneNodes().size()<<" matched="<<t->matchedVertices<<" flags="<<d.graph.nodes[n]->object.flags<<"\n";
    }
    Display display;std::unique_ptr<Renderer> render;
    if(!output.empty()){
        display.open(nullptr);render=std::make_unique<Renderer>(g,[](int){});
    }
    float travel=0,spin=0,lift=0,phase=0,bend=0,split=0;
    auto origin=w.modelWorld(i,0).columns[3].xyz;
    const auto detail=std::getenv("OB42_WHEEL_TRACE");
    int hz=std::getenv("OB42_DRIVE_HZ")?std::atoi(std::getenv("OB42_DRIVE_HZ")):30;
    demand(hz>=15&&hz<=240,"Invalid wheel test cadence");
    const bool straight=std::getenv("OB42_STRAIGHT")!=nullptr;
    // These boundaries are present at all sampled display cadences, even
    // when a 15 Hz frame advances two fixed simulation steps.
    const bool synced=std::getenv("OB42_SYNC_DRIVE")!=nullptr;
    const int turnAt=synced?51:50,coastAt=synced?114:115;
    if(detail){
        std::cout<<std::setprecision(8);
        for(auto& [n,spring]:d.springs){
            auto& wheel=d.graph.model.nodes.at(n);
            auto* shape=d.graph.resolvedMesh(n);
            auto it=g.vehicles.meshes.find(wheel.mesh);
            const auto centre=wheel.model.columns[3].xyz;
            std::cout<<"WHEEL "<<n<<" "<<wheel.name<<" "<<wheel.parent<<" "<<int(d.responses.at(n).grip)
                     <<" "<<centre.x<<" "<<centre.y<<" "<<centre.z<<" "<<spring.strength<<" "<<spring.damping;
            if(shape)std::cout<<" box="<<shape->bounds.minimum.y<<"/"<<shape->bounds.maximum.y<<" scale="<<wheel.meshScale.y;
            if(it!=g.vehicles.meshes.end()){
                V3 lo={INFINITY,INFINITY,INFINITY},hi=-lo;
                for(auto& part:it->second.parts)for(auto& v:part.vertices){
                    const auto point=v.position*wheel.meshScale;
                    lo=simd::min(lo,point);hi=simd::max(hi,point);
                }
                std::cout<<" visual="<<lo.x<<"/"<<lo.y<<"/"<<lo.z<<".."<<hi.x<<"/"<<hi.y<<"/"<<hi.z;
            }
            std::cout<<" terrain="<<d.graph.nodes.at(n)->terrainIntersection<<" visible="<<wheel.initiallyVisible()<<"\n";
        }
    }
    unsigned firstFrame=w.frames();
    const int stop=std::getenv("OB42_DRIVE_TICKS")?std::atoi(std::getenv("OB42_DRIVE_TICKS")):110;
    for(int sample=0;int(w.frames()-firstFrame)<stop;++sample){
        const int f=int(w.frames()-firstFrame);
        input.forward=f<1?0:f<coastAt?1.f:f<coastAt+40?0.f:f<coastAt+120?-1.f:0.f;
        input.strafe=!straight&&f>=turnAt&&f<turnAt+30?1.f:0.f;
        demand(sample<stop*12+100,"Simulation stopped advancing");
        g.frame(1./hz,input);g.finish(1.f/hz);
        if(int(w.frames()-firstFrame)==f)continue;
        auto root=w.modelWorld(i,0);
        travel=std::max(travel,simd_distance(root.columns[3].xyz,origin));
        if(detail){
            auto p=root.columns[3].xyz;
            const auto frame=w.frames()-firstFrame;
            std::cout<<"POSE "<<frame<<" "<<p.x<<" "<<p.y<<" "<<p.z<<" "<<root.columns[2].x<<" "<<root.columns[2].y<<" "<<root.columns[2].z
                     <<" "<<root.columns[0].y<<" "<<simd_dot(d.body.linear.velocity,root.columns[2].xyz)<<" "<<d.body.linear.velocity.y<<" "<<g.terrain.facetedCollisionSurfaceAt(p.x,p.z).height<<" "<<input.forward<<" "<<input.strafe<<"\n";
            for(auto& [n,pose]:initial){
                auto& actor=d.graph.nodes[n]->object;
                const auto pos=actor.worldPosition();
                auto visual=g.vehicleVisualWorld(i,n);
                auto up=visual.columns[1].xyz;
                const auto angle=std::atan2(simd_dot(root.columns[2].xyz,up),simd_dot(root.columns[1].xyz,up));
                const auto y=actor.relativeTransform().columns[3].y;
                if(actor.parent){
                    const auto& part=d.graph.model.nodes[n];
                    const auto hub=actor.parent->worldTransform()*part.relative;
                    const auto phase=std::atan2(simd_dot(up,hub.columns[2].xyz),simd_dot(up,hub.columns[1].xyz));
                    const V3 roll=simd_cross(hub.columns[0].xyz,root.columns[1].xyz);
                    const auto pivot=part.model.columns[3].xyz;
                    // Follow the projected axle in world space, omitting
                    // vertical suspension travel from the odometer.
                    const V3 offset=root.columns[0].xyz*pivot.x+root.columns[2].xyz*pivot.z;
                    std::cout<<"ROLL "<<frame<<" "<<n<<" "<<phase<<" "<<roll.x<<" "<<roll.y<<" "<<roll.z
                             <<" "<<offset.x<<" "<<offset.y<<" "<<offset.z<<"\n";
                }
                std::cout<<"AXLE "<<frame<<" "<<n<<" "<<y<<" "<<pos.y<<" "<<visual.columns[3].y<<" "<<angle<<" "<<d.responses.at(n).spin<<" "
                         <<int(d.graph.nodes.at(n)->terrainIntersection)<<" "<<g.terrain.facetedCollisionSurfaceAt(pos.x,pos.z).height<<"\n";
            }
            for(auto& [n,t]:g.rigs[i].tracks)std::cout<<"UV "<<frame<<" "<<n<<" "<<t->textureOffset.x<<" "<<t->textureOffset.y<<"\n";
        }
        for(auto& [n,pose]:initial){
            auto current=d.graph.nodes[n]->object.relativeTransform();
            if(f==50)std::cout<<"node "<<n<<" "<<d.graph.model.nodes[n].name<<" mesh="<<d.graph.model.nodes[n].mesh
                <<" spin="<<d.responses.at(n).spin<<" dy="<<current.columns[3].y-pose.columns[3].y<<std::endl;
            spin=std::max(spin,simd_distance(pose.columns[1].xyz,current.columns[1].xyz));
            lift=std::max(lift,simd_distance(pose.columns[3].xyz,current.columns[3].xyz));
        }
        if(g.rigs[i].tracks.size()>=2){
            auto& tracks=g.rigs[i].tracks;
            split=std::max(split,std::abs(tracks.begin()->second->textureOffset.x-tracks.rbegin()->second->textureOffset.x));
        }
        for(auto& [n,t]:g.rigs[i].tracks){
            auto engine=d.trackEngineState(n);
            if(f==35||f==70)std::cout<<"BELT "<<vehicle<<" frame="<<f<<" node="<<n<<" u="<<t->textureOffset.x<<" v="<<t->textureOffset.y<<" rpm="<<engine.differentialRPM<<" ratio="<<engine.ratio<<std::endl;
            phase=std::max(phase,std::abs(t->textureOffset.x-uv.at(n).x));
            size_t j=0;
            for(auto& p:t->mesh.parts)for(auto& v:p.vertices)
                bend=std::max(bend,simd_distance(v.position,vertices.at(n).at(j++)));
        }
        if(render&&(record||f==0||f==35||f==70)){
            float side=vehicle=="willy"?3.3f:4.65f;
            if(modTest)side=std::getenv("OB42_LEFT")?-7.f:7.f;
            auto eye=originalTransformPoint(root,V3{side,.65f,-2.25f+.012f*f});
            auto target=originalTransformPoint(root,V3{0,-.26f,0});
            if(modTest)eye=originalTransformPoint(root,V3{side,0.f,-.4f});
            g.camera=originalRigidInverse(viewMatrix(eye,target));
            auto before=g.rigs[i].tracks.empty()?0:g.rigs[i].tracks.begin()->second->visualUpdates;
            render->render(display.w,display.h,1.f/30);
            shot(display,output+std::to_string(f)+".bmp");
            demand(!before||g.rigs[i].tracks.begin()->second->visualUpdates==before,"Draw advanced the texture twice");
        }
    }
    std::cout<<vehicle<<" distance="<<travel<<" springs="<<initial.size()<<" rotationDelta="<<spin
        <<" suspensionDelta="<<lift<<" phase="<<phase<<" vertexDelta="<<bend<<" leftRight="<<split<<std::endl;
    demand(travel>.1f&&spin>.01f&&lift>.0001f,"Stationary wheel or suspension");
    if(!g.rigs[i].tracks.empty()){
        const auto& nodes=d.graph.model.nodes;
        bool scroll=false,skinned=false;
        for(auto& [node,t]:g.rigs[i].tracks){
            scroll|=nodes[node].properties.count("setanimatedtexturespeed")!=0;
            skinned|=!t->boneNodes().empty();
        }
        if(scroll)demand(phase>.0001f,"Stationary belt");
        if(skinned)demand(bend>.0001f,"Rigid belt");
    }
    // The halftrack has a single animated bundle. Sherman has independent sides.
    if(!straight&&vehicle=="sherman")demand(split>.0001f,"Coupled left and right tracks");
}
int main(int argc,char** argv){
    try{
        unitTests();
        if(argc<3)return 0;
        std::string task=argv[2];
        const auto mod=std::getenv("OB42_MOD"),level=std::getenv("OB42_MAP");
        Front f(argv[1],mod?mod:"bf1942");
        f.go(task=="aim"?Page::InstantBattle:Page::CreateGame);
        auto it=std::find_if(f.levels.begin(),f.levels.end(),[&](auto& l){
            return canonical(l.archive.stem().string())==(level?canonical(level):task=="aim"?"berlin":"wake");
        });
        demand(it!=f.levels.end(),"Missing test map");
        auto coop=task=="aim";
        if(coop){f.selected=f.focus=it-f.levels.begin();f.action("Skirmish/StartSkirmish");}
        auto game=std::make_unique<Match>(it->archive,std::getenv("OB42_AXIS")?1:2,1,coop?f.settings->players-1:0,[](int){},coop?&*f.settings:nullptr,&f.mod);
        auto& g=*game;
        for(auto& p:g.world->spawnMenuGroups())if(p.team==g.team&&p.active&&g.world->chooseSpawnGroup(p.id))break;
        Controls keys;
        for(int f=0;f<852;f++){g.frame(1./30,keys);g.finish(1.f/30);}
        demand(g.world->playerState().alive,"Not spawned");
        if(task=="scan"){
            std::set<std::string> seen;
            for(size_t i=0;i<g.world->modelCount();++i){
                const auto& model=g.world->modelDefinition(i);
                if(!seen.insert(model.name).second||model.nodes.empty())continue;
                std::cout<<"MODEL "<<model.name<<" springs="<<g.world->dynamics(i).springs.size()<<" rigs="<<g.rigs[i].tracks.size()<<std::endl;
                for(size_t n=0;n<model.nodes.size();++n){
                    const auto& a=model.nodes[n];auto pos=a.relative.columns[3].xyz;
                    auto flag=[&](std::string s){return a.properties.count(s)?a.properties.at(s):"-";};
                    if(!n||a.type=="playercontrolobject")std::cout<<"PCO "<<model.name<<" "<<a.name<<" "<<flag("setvehiclecategory")<<" "<<flag("setvehicletype")<<" mobile="<<flag("hasmobilephysics")<<std::endl;
                    if(a.type=="engine"||a.type=="spring"||!a.animatedSkin.empty()||flag("setanimatedtexturespeed")!="-"||
                       a.mesh.find("track")!=std::string::npos||a.name.find("track")!=std::string::npos){
                        std::cout<<"PART "<<model.name<<" "<<n<<" "<<a.parent<<" "<<a.type<<" "<<a.name<<" "<<a.mesh<<" skin="<<a.animatedSkin<<" bones="<<a.animationBoneNodes.size()
                            <<" grip="<<flag("grip")<<" visible="<<a.initiallyVisible()<<" uv="<<flag("setanimatedtexturespeed")<<" pos="<<pos.x<<"/"<<pos.y<<"/"<<pos.z<<std::endl;
                        if(g.rigs[i].tracks.count(n)){
                            auto& t=*g.rigs[i].tracks.at(n);
                            float low=INFINITY;
                            for(auto& part:t.mesh.parts)for(auto& v:part.vertices)low=std::min(low,float(v.position.y));
                            std::vector<float> slope;
                            for(auto& part:t.mesh.parts)for(size_t k=0;k+2<part.indices.size();k+=3){
                                for(int e=0;e<3;++e){
                                    const auto& u=part.vertices[part.indices[k+e]];
                                    const auto& v=part.vertices[part.indices[k+(e+1)%3]];
                                    const auto edge=(v.position-u.position)*a.meshScale;
                                    if(std::max(u.position.y,v.position.y)>low+.28f||std::fabs(edge.z)<.10f||
                                       std::fabs(edge.x)>.12f||std::fabs(edge.y)>.3f*std::fabs(edge.z))continue;
                                    slope.push_back((v.uv.x-u.uv.x)/edge.z);
                                }
                            }
                            std::sort(slope.begin(),slope.end());
                            std::cout<<"STRIDE "<<model.name<<" "<<n<<" "<<flag("setanimatedtexturespeed")<<" "<<slope.size()<<" "<<(slope.empty()?0:slope[slope.size()/2])
                                     <<" "<<a.model.columns[3].x<<" "<<a.model.columns[2].z<<"\n";
                            std::cout<<"SKIN "<<model.name<<" "<<n<<" "<<t.matchedVertices<<"/"<<t.unmatchedVertices<<" used="<<t.boneNodes().size()<<std::endl;
                        }
                    }
                }
            }
            return 0;
        }
        if(coop){
            auto eye=g.soldier->cameraWorld().columns[3].xyz;
            int visible=0,blocked=0,friends=0;
            for(size_t i=0;i<g.bots->botCount();i++){
                auto& b=g.bots->bot(i);
                if(!b.soldier()||!b.player.alive||b.soldier()->seated())continue;
                auto p=b.soldier()->state().object.worldPosition();
                bool clear=g.bots->clearPlayerView(i,eye,p);
                if(b.player.team==2){demand(!clear,"Friendly target admitted");friends++;}
                else if(clear)visible++;else blocked++;
            }
            std::cout<<"Visibility: friendly skipped="<<friends<<" clear="<<visible<<" occluded="<<blocked<<std::endl;
            auto a=g.soldier->cameraWorld().columns[2].xyz;
            keys.gyroMode=1;keys.gyroX=3;keys.gyroY=2;
            for(int i=0;i<2;i++){g.frame(1./30,keys);g.finish(1.f/30);}
            auto b=g.soldier->cameraWorld().columns[2].xyz;
            std::cout<<"Gyro angular delta="<<simd_distance(a,b)<<" vertical="<<b.y-a.y<<std::endl;
            demand(b.y<a.y&&keys.gyroX==0&&keys.gyroY==0,"Gyroscope did not turn the camera");
            // Place the test camera near a real opponent and exercise the
            // hosted line query, including a human swipe out of the cone.
            auto& root=g.soldier->state().object;
            bool acquired=false;
            for(size_t i=0;i<g.bots->botCount()&&!acquired;i++){
                auto& bot=g.bots->bot(i);auto* actor=bot.soldier();
                if(!actor||actor->seated()||!bot.player.alive||bot.player.team==g.team)continue;
                auto point=actor->state().object.worldPosition();
                point+=(actor->cameraObjectWorld().columns[3].xyz-point)*.48f;
                auto camera=g.soldier->cameraWorld();
                auto from=point-camera.columns[2].xyz*3.f-camera.columns[0].xyz*.09f;
                root.setPhysicsPosition(root.worldPosition()+(from-camera.columns[3].xyz));
                JeepLiveInput sample{};sample.altFire=true;g.adjustAim(sample,.75f);
                if(g.assistTarget==bot.player.id){
                    std::cout<<"Visible opponent pulled by "<<sample.soldier.mouseX<<" / "<<sample.soldier.mouseY<<std::endl;
                    demand(sample.soldier.mouseX>0&&sample.soldier.mouseX<.3f,"Wrong attraction");
                    sample.soldier.mouseX=-1.f;g.adjustAim(sample,1);
                    demand(sample.soldier.mouseX==-1.f,"Could not swipe away");
                    acquired=true;
                }
            }
            demand(acquired&&friends&&blocked,"Missing visibility coverage");
        }else drive(g,task,argc>3?argv[3]:"",argc>4&&std::string(argv[4])=="record");
    }catch(std::exception& e){std::cerr<<"ERROR "<<e.what()<<std::endl;return 1;}
}

