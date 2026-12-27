// SPDX-License-Identifier: GPL-3.0-or-later
// Native regression checks. Each process owns a fresh map, AI and mixer.
#include "front.hpp"
#include "game_ui.hpp"
#include "camera.hpp"
#include "collision_transform.hpp"
#include <iostream>
#include <fstream>
#include <limits>
using namespace mobile;
namespace fs=std::filesystem;
struct Stats {
    int models=0,boxes=0,points=0,ai=0,stages=0,sounds=0,ships=0,frames=0,errors=0;
    void fail(const std::string& note){std::cout<<"ERROR "<<note<<std::endl;++errors;}
};
static void photo(Display& d,fs::path path){
    const int bytes=4*d.w*d.h;
    std::vector<uint8_t> pixels(bytes);
    glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    for(int i=0;i<bytes;i+=4)std::swap(pixels[i],pixels[i+2]);
    uint32_t header[]={uint32_t(54+bytes),0,54,40,unsigned(d.w),unsigned(d.h),0x200001,0,unsigned(bytes),0,0,0,0};
    std::ofstream(path,std::ios::binary).write("BM",2).write((char*)header,sizeof(header)).write((char*)pixels.data(),bytes);
}
static void checkBox(Stats& stats,const Mesh& geo,const M4& world,V3 scale,const std::string& id){
    VisualBox box(geo);if(!box.valid)return;
    ++stats.boxes;
    // Each corner is tested with an inward and an outward-looking camera.
    // The mesh origin is deliberately on the wrong side in the second case.
    for(unsigned i=0;i<8;i++){
        V3 corner;
        for(int a=0;a<3;a++)corner[a]=((i>>a)&1?box.high[a]:box.low[a])*scale[a];
        auto point=originalTransformPoint(world,corner);
        if(!simd_all(simd::isfinite(point))){stats.fail("nonfinite mesh transform "+id);return;}
        for(int side:{-1,1}){
            auto eye=point+V3{float(side),.2f,.5f};
            auto camera=originalRigidInverse(viewMatrix(eye,point));
            ViewVolume v;v.set(camera,1.18f,.55f,620);
            if(!v.intersects(box,world,scale))stats.fail("incorrectly rejected "+id);
            ++stats.points;
        }
    }
}
static void checkTemplates(Stats& stats,Match& g){
    std::set<std::string> seen;
    auto inspect=[&](const VehicleModel& model){
        if(model.nodes.empty())return;
        if(seen.insert(model.name).second){
            std::cout<<"MODEL "<<model.name<<" "<<model.nodes.front().type<<"\n";++stats.models;
        }
        auto check=[&](const std::string& name,const M4& pose,V3 scale){
            if(name.empty())return;
            const auto v=g.vehicles.meshes.find(name);
            const auto p=g.weapons.meshes.find(name);
            auto mesh=v!=g.vehicles.meshes.end()?&v->second:p!=g.weapons.meshes.end()?&p->second:nullptr;
            if(!mesh){stats.fail("missing visual "+model.name+" "+name);return;}
            checkBox(stats,*mesh,pose,scale,model.name+"/"+name);
        };
        for(auto& node:model.nodes){
            check(node.mesh,model.world*node.model,node.meshScale);
            check(node.seatedMesh,model.world*node.seatedRelative,node.seatedScale);
            if(node.type=="firearms")std::cout<<"OWNER "<<model.name<<" "<<node.name<<"\n";
        }
        for(auto& a:model.distanceRender)for(auto& n:a.levels)check(n.mesh,model.world*n.relative,n.meshScale);
        for(auto& a:model.engineRender)for(auto& l:a.levels)for(auto& n:l)check(n.mesh,model.world*n.relative,n.meshScale);
        for(auto& a:model.destroyedRender)for(auto& n:a.nodes)check(n.mesh,model.world*n.relative,n.meshScale);
    };
    auto all=[&](const VehicleModel& m){
        inspect(m);
        if(m.variantTrees)for(auto& b:m.variantTrees->outcomes)inspect(b.model);
    };
    for(auto& model:g.vehicles.vehicles)all(model);
    for(auto& [name,model]:g.vehicles.spawnTemplates)all(model);
    for(auto& [name,model]:g.vehicles.weaponTargets)all(model);
    for(auto& [name,p]:g.weapons.projectiles){
        for(auto& fx:p.childEffects)if(!p.aiVisualChildRadius)std::cout<<"UNRESOLVED_FX "<<name<<" "<<fx.effect<<"\n";
        for(size_t i=1;i<p.model.nodes.size();i++){
            auto& n=p.model.nodes[i];
            std::cout<<"BRANCH "<<name<<" "<<n.name<<" "<<n.type<<" parent="<<n.parent<<" mesh="<<n.mesh<<" sound="<<n.soundScripts.size();
            for(auto& [k,v]:n.properties)if(k.find("physics")!=std::string::npos)std::cout<<" "<<k<<"="<<v;
            std::cout<<"\n";
        }
    }
    for(auto& object:g.scene.instances){
        auto& mesh=g.scene.meshes.at(object.mesh);
        checkBox(stats,mesh,object.matrix,V3{1,1,1},object.mesh);
    }
    for(auto& [name,def]:g.weapons.weapons){
        if(def.projectile.empty()||def.guidedControlTarget)continue;
        try{
            auto init=g.world->initializeAiWeaponProjectile(def,0);
            demand(init&&std::isfinite(init->boundingRadius)&&init->boundingRadius>=0,"invalid AI bounds");
            std::cout<<"AI_OK "<<name<<" "<<def.projectile<<"\n";++stats.ai;
        }catch(const std::exception& e){stats.fail(name+" "+def.projectile+" "+e.what());}
    }
}
static void checkSound(Stats& stats,Match& g){
    AnimationRandomStream random{1};
    GameplaySoundScene mixer(std::move(g.soundBank),[&]{return random.next();});
    std::vector<GameplaySoundEvent> audio;
    auto& w=*g.world;
    w.weaponSound=[&](const auto& e){if(!e.stop)audio.push_back(e);};
    std::map<std::string,float> peaks;
    for(size_t model=0;model<w.modelCount();++model){
        auto& d=w.dynamics(model);
        for(auto& [n,a]:d.armor){
            if(!a.parameters.enabled||a.removed||a.destroyed)continue;
            auto tag=d.graph.model.name+"/"+d.graph.model.nodes[n].name;
            if(!a.updateEffects){stats.fail("unbound "+tag);continue;}
            ++stats.stages;
            // Exercise the real armor callback in isolation, after all draw tests.
            // No damage simulation or secondary blasts are needed for this check.
            audio.clear();a.hitpoints=0;a.destroyed=true;a.updateEffects();
            size_t first=audio.size();a.updateEffects();
            if(first!=audio.size())stats.fail("repeated sound "+tag);
            bool blast=a.parameters.explosionDamage>.001f&&a.parameters.explosionRadius>0;
            if(!first&&blast)stats.fail("silent blast "+tag);
            if(!first){std::cout<<"NONBLAST "<<tag<<"\n";continue;}
            for(auto& e:audio){
                if(!peaks.count(e.performance)){
                    mixer.reset();mixer.event(e);
                    M4 listener=matrix_identity_float4x4;listener.columns[3].xyz=e.position-V3{0,0,3};
                    float peak=0;
                    for(int t=0;t<30;t++){
                        mixer.update(1.f/60,listener);
                        float samples[1470]{};mixer.mix(samples,735,44100);
                        for(float value:samples)peak=std::max(peak,std::abs(value));
                    }
                    peaks.emplace(e.performance,peak);
                }
                float peak=peaks.at(e.performance);
                if(!(std::isfinite(peak)&&peak>0))stats.fail("silent PCM "+tag+" "+e.performance);
                else ++stats.sounds;
                std::cout<<"SOUND "<<tag<<" "<<e.performance<<" "<<peak<<" blast="<<blast<<"\n";
            }
        }
    }
    w.weaponSound={};
}
static void checkDraws(Stats& stats,Match& g,const std::string& output){
    auto& w=*g.world;
    Display d;d.open(nullptr);
    Renderer render(g,[](int){});
    auto draw=[&]{
        render.render(d.w,d.h,1.f/30);glFinish();
        demand(glGetError()==GL_NO_ERROR,"GLES frame failed");++stats.frames;
    };
    auto pos=g.camera.columns[3].xyz;
    for(int i=0;i<4;i++){g.camera=placementTransform(pos,V3{90.f*i,0,0});draw();}
    for(size_t i=0;i<w.modelCount();i++){
        const auto& model=w.modelDefinition(i);
        if(w.modelRemoved(i))continue;
        auto root=w.modelWorld(i,0);
        auto inv=originalRigidInverse(root);
        float low=0,high=0;
        for(size_t n=0;n<model.nodes.size();n++){
            auto& node=model.nodes[n];
            auto found=g.vehicles.meshes.find(node.mesh);if(found==g.vehicles.meshes.end())continue;
            auto relative=inv*w.modelWorld(i,n);
            for(auto& part:found->second.parts)for(auto& v:part.vertices){
                auto p=originalTransformPoint(relative,v.position*node.meshScale);
                low=std::min(low,p.z);high=std::max(high,p.z);
            }
        }
        if(std::max(-low,high)<=65)continue;
        for(int dir:{-1,1}){
            float end=dir==1?high:low;
            if(std::abs(end)<68)continue;
            float z=end*.78f;
            auto eye=originalTransformPoint(root,V3{0,22,z});
            auto target=originalTransformPoint(root,V3{0,5,end});
            g.camera=originalRigidInverse(viewMatrix(eye,target));draw();
            if(!render.vehiclePartsDrawn(i))stats.fail("vanished at end "+model.name);
            std::cout<<"LARGE "<<model.name<<" z="<<z<<" end="<<end<<" drawn="<<render.vehiclePartsDrawn(i)<<"\n";
            if(!output.empty())photo(d,fs::path(output)/(model.name+(dir<0?"-stern.bmp":"-bow.bmp")));
            ++stats.ships;
        }
    }
}
static void facades(Match& g,const fs::path& dest,const std::string& filter){
    Display d;d.open(nullptr);Renderer render(g,[](int){});
    std::set<std::string> seen;
    for(auto& inst:g.scene.instances){
        if(inst.mesh.find(filter)==std::string::npos||!seen.insert(inst.mesh).second)continue;
        const auto& mesh=g.scene.meshes.at(inst.mesh);
        VisualBox box(mesh);if(!box.valid)continue;
        auto center=(box.high+box.low)*.5f;
        auto target=originalTransformPoint(inst.matrix,center);
        for(auto& p:mesh.parts)
            std::cout<<"FACADE "<<inst.mesh<<" "<<p.texture<<" test="<<p.alphaTest<<" ref="<<p.alphaTestRef
                <<" two="<<p.twoSided<<" blend="<<p.transparent<<" fade="<<p.textureFade<<" max="<<inst.textureFadeMaxDistance<<std::endl;
        for(int axis:{0,2})for(int sign:{-1,1}){
            auto offset=center;
            offset[axis]=(sign<0?box.low:box.high)[axis]+sign*std::clamp((box.high.y-box.low.y)*.8f,5.f,18.f);
            auto eye=originalTransformPoint(inst.matrix,offset);
            g.camera=originalRigidInverse(viewMatrix(eye,target));
            render.render(d.w,d.h,1.f/30);glFinish();
            demand(glGetError()==GL_NO_ERROR,"Facade draw failed");
            photo(d,dest/(fs::path(inst.mesh).stem().string()+"_"+std::to_string(axis)+"_"+std::to_string(sign)+".bmp"));
        }
        if(seen.size()>=6)break;
    }
    demand(!seen.empty(),"No building matched");
}
int main(int argc,char** argv){
    if(argc<4)return 2;
    try{
        auto level=fs::path(argv[1])/"Mods/bf1942/Archives/bf1942/levels"/argv[2];
        std::string mode=argv[3];unsigned team=mode=="axis"?1:2;
        FrontMatchSettings match;match.team=team;match.cooperative=mode=="coop";match.versusAI=mode!="cq";
        auto mod=GameModCatalog::discover(argv[1]).activate(argc>6?argv[6]:"bf1942");
        for(auto& file:mod.levelArchives())if(canonical(file.filename().string())==canonical(argv[2]))level=file;
        auto g=std::make_unique<Match>(level,team,1,match.versusAI?7:0,[](int){},&match,&mod);
        if(argc>7&&std::string(argv[4])=="facade"){facades(*g,argv[5],argv[7]);return 0;}
        if(argc>5&&std::string(argv[5])=="inspect"){
            for(auto& file:g->assets.names()){
                if(file.rfind("objects/",0)!=0||fs::path(file).extension()!=".con")continue;
                std::istringstream lines(g->assets.text(file));std::string line;bool found=false;
                while(std::getline(lines,line)){
                    auto text=canonical(line);
                    if(text.find("objecttemplate.create ")!=std::string::npos){
                        for(auto name:{"e_expldirt","e_britainfactory_smokestacks","e_scrapmetal_ju88a","e_scrapmetal_radartower",
                                "e_ptboatwreck","e_scrappak40","e_type38wreck"})
                            if(text.find(name)!=std::string::npos)std::cout<<"DECL "<<file<<" "<<line<<"\n";
                        found=text.find("boomerang")!=std::string::npos||text.find("sggrenade")!=std::string::npos||
                              text.find("bargrenade")!=std::string::npos;
                    }
                    if(found&&(text.find("geometry ")!=std::string::npos||text.find("invisible")!=std::string::npos||
                        text.find("timedelayonoverheat")!=std::string::npos||text.find("objecttemplate.create ")!=std::string::npos))
                        std::cout<<"ASSET "<<file<<" "<<line<<"\n";
                }
            }
            std::set<std::string> names;
            for(auto& [key,p]:g->weapons.projectiles)if(!p.aiVisualChildRadius)
                for(auto& fx:p.childEffects)names.insert(canonical(fx.effect));
            for(auto& file:g->assets.names())if(file.find("objects/effects/")==0&&file.find("/effects.con")!=std::string::npos){
                auto script=g->assets.text(file);auto text=canonical(script);
                for(auto& name:names)if(text.find(name)!=std::string::npos){std::cout<<"FX_FILE "<<file<<"\n"<<script<<"\n";break;}
            }
        }
        Stats stats;
        for(auto& note:g->weapons.issues)std::cout<<"CATALOG_NOTE "<<note<<"\n";
        for(auto& note:g->effectSounds.issues)std::cout<<"SOUND_NOTE "<<note<<"\n";
        checkTemplates(stats,*g);
        Controls keys;
        for(auto& p:g->world->spawnMenuGroups())if(p.team==int(team)&&p.active&&g->world->chooseSpawnGroup(p.id))break;
        for(int i=0;i<12;i++){g->frame(1./30,keys);g->finish(1.f/30);}
        if(argc>4&&std::string(argv[4])=="draw")checkDraws(stats,*g,argc>5?argv[5]:"");
        checkSound(stats,*g);
        std::cout<<(stats.errors?"FAIL ":"PASS ")<<level.stem().string()<<" "<<mode
            <<" models="<<stats.models<<" boxes="<<stats.boxes<<" corners="<<stats.points
            <<" ai="<<stats.ai<<" armor="<<stats.stages<<" sounds="<<stats.sounds
            <<" ends="<<stats.ships<<" frames="<<stats.frames<<" errors="<<stats.errors<<std::endl;
        return stats.errors?1:0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<argv[2]<<" "<<argv[3]<<" "<<e.what()<<std::endl;return 1;}
}
