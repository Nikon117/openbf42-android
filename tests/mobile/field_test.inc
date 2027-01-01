// SPDX-License-Identifier: GPL-3.0-or-later
// Device-only tests, compiled into mod_test, never into the game library.
if(argc>6&&std::string(argv[6]).rfind("hud=",0)==0){
    auto& w=*g->world;
    auto target=canonical(std::string(argv[6]).substr(4));
    auto tick=[&](int press=0,int held=0){
        keys={};keys.pressed=press;keys.held=held;
        g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
    };
    auto photo=[&](std::string id){
        if(target=="scene"||target=="vehicleart"||(target=="parkart"&&id.rfind("seat",0)!=0&&id.rfind("chase",0)!=0&&id!="start")){render.render(display.w,display.h,0);glFinish();}
        else draw();
        saveFrame(id);
    };

    if(target=="effects"){
        const auto list=std::getenv("OB42_EFFECTS");
        demand(list&&g->particles&&w.weaponEvent,"Missing effects test input");
        for(int i=0;i<1400&&!w.playerState().alive;++i)tick();
        demand(w.playerState().alive,"Effect listener has not entered world");
        for(int i=0;i<10;++i)tick();
        auto audio=std::make_shared<Audio>(*g);audio->open(false);
        for(auto& note:g->particleData.issues)std::cout<<"VISUAL_NOTE "<<note<<"\n";
        g->particles->onVisualError([](auto& id,auto& what){std::cout<<"SKIP_VISUAL "<<id<<" "<<what<<std::endl;});
        std::istringstream effects(list);std::vector<std::string> names;
        for(std::string name;std::getline(effects,name,',');)names.push_back(name);
        if(std::getenv("OB42_EFFECT_CATALOG")){
            // Exercise declared roots in isolation. They need not be in the
            // selected round's normal, deliberately bounded preload set.
            const auto library=ParticleEffects::load(g->assets,g->vehicles,names);
            GameplaySoundBank bank;
            const auto sounds=VehicleEffectSounds::load(g->assets,g->vehicles,bank,{},names);
            for(const auto& note:library.issues)std::cout<<"CATALOG_NOTE "<<note<<"\n";
            for(const auto& note:sounds.issues)std::cout<<"SOUND_NOTE "<<note<<"\n";
            if(std::getenv("OB42_EFFECT_CLOCK")){
                // Exact binary steps reach zero. A short parent must bound its
                // loop even when its former owner is immediately reused.
                auto bindings=std::make_shared<VehicleModels::EffectBindings>();
                auto& defs=bindings->definitions;
                defs["lamp"].type="light";
                defs["loop"]={"emitter",{{"template","lamp"},{"looping","1"},{"startatcreation","1"}}};
                defs["short"]={"effectbundle",{{"timetolive","CRD_NONE/1/0/0"}},{{"loop"}}};
                defs["impact"]={"effectbundle",{{"timetolive","CRD_NONE/0.5/0.5/0.5"}},{{"loop"}}};
                defs["wet"]=defs["short"];
                defs["wet"].properties["mindistanceunderwatersurface"]="0";
                defs["wet"].properties["maxdistanceunderwatersurface"]="2";
                VehicleModels model;model.effectBindings=bindings;
                const auto data=ParticleEffects::load(g->assets,model,{"short","wet","impact"});
                // Use a seed whose first sign sample would be negative.
                ParticleRandom rng,reference;
                ParticleScene impact(data,rng);
                impact.start(1,"impact",matrix_identity_float4x4);
                demand(rng.uniform()==reference.uniform(),"Constant effect used a random sign");
                impact.update(.25f,9.82f);
                demand(impact.activeEmitters()==1,"Finite effect never started");
                impact.update(.25f,9.82f);impact.update(.125f,9.82f);
                demand(impact.activeEmitters()==0,"Unowned impact kept its looping emitter");
                ParticleScene fx(data,77);fx.setWaterLevel(1);
                Scene scene;scene.objects={{"short","effectbundle","",1,1,-1},
                                           {"loop","emitter","",2,1,0},{"loop","emitter","",3,3,-1}};
                fx.startScenery(scene);
                fx.start(1,"short",matrix_identity_float4x4);fx.releaseOwner(1);
                fx.start(1,"loop",matrix_identity_float4x4);fx.releaseOwner(1);
                fx.start(2,"wet",matrix_identity_float4x4);
                fx.update(.125f,9.82f);
                demand(fx.activeEmitters()==4&&!fx.hasSource(1),"Owner release lost a finite effect or leaked a loop");
                for(int step=1;step<10;++step)fx.update(.125f,9.82f);
                demand(fx.activeEmitters()==1&&!fx.hasSource(2),"Finite effect survived its parent or stopped unrelated scenery");
            }
            ParticleScene probe(library,77);w.configureParticleObjects(probe);
            probe.onVisualError([](auto& id,auto& what){std::cout<<"SKIP_VISUAL "<<id<<" "<<what<<std::endl;});
            probe.setWaterLevel(g->terrain.waterLevel);
            bool missedDeadline=false;
            for(const auto& name:names){
                auto pos=g->camera.columns[3].xyz+g->camera.columns[2].xyz*10.f;
                pos.y=g->terrain.heightAt(pos.x,pos.z)+3;
                const auto pose=placementTransform(pos,V3{});
                if(const auto* limit=std::getenv("OB42_EFFECT_EXPIRY")){
                    // Unowned impacts do not receive a stop event. Check
                    // several samples, including across simulation rates.
                    const float expiry=std::stof(limit);
                    demand(std::isfinite(expiry)&&expiry>0&&expiry<=120,"Invalid effect expiry");
                    unsigned started=0,late=0;
                    size_t emitted=0,tails=0,remaining=0;
                    for(int hz:{30,60,120}){
                        ParticleScene fx(library,77);fx.setWaterLevel(g->terrain.waterLevel);
                        for(unsigned id=1;id<=32;++id){
                            fx.start(id,name,pose);
                            started+=fx.hasSource(id);
                        }
                        for(int i=0;i<=int(std::ceil(expiry*hz));++i){
                            fx.update(1.f/hz,-14.73f);
                            emitted=std::max(emitted,fx.activeParticles());
                        }
                        late+=fx.activeEmitters();tails+=fx.activeParticles();
                        for(int i=0;i<12*hz;++i)fx.update(1.f/hz,-14.73f);
                        remaining+=fx.activeParticles();
                    }
                    std::cout<<"EXPIRY "<<name<<" started="<<started<<" late="<<late<<" peak="<<emitted
                             <<" tails="<<tails<<" after12s="<<remaining<<std::endl;
                    missedDeadline|=!started||late!=0;
                }
                bool live=false;size_t peak=0,objects=0;
                std::set<std::string> layers;
                for(int pass=0;pass<2;++pass){
                    probe.reset();probe.start(1,name,pose,V3{3,0,2});
                    live|=probe.hasSource(1);
                    for(int frame=0;frame<45;++frame){
                        probe.update(1.f/30,-14.73f);
                        probe.integrateObjects(1.f/30,-14.73f);
                        peak=std::max(peak,probe.activeParticles());
                        objects=std::max(objects,probe.activeObjects());
                        if(frame%5==0)for(const auto& mesh:probe.meshes()){
                            demand(simd::all(simd::isfinite(mesh.world.columns[3].xyz)),"Invalid emitted mesh position");
                            layers.insert(mesh.mesh);
                            demand(simd::all(simd::isfinite(mesh.ambient)),"Invalid effect light");
                            if(simd::any(mesh.ambient>V3{}))layers.insert("Light.setAmbient");
                        }
                        if(frame%5==0)for(auto& sprite:probe.sprites(g->camera)){
                            layers.insert(sprite.texture);
                            demand(simd::all(simd::isfinite(sprite.center)),"Nonfinite particle centre");
                            for(const auto& xy:sprite.offsets)demand(std::isfinite(xy.x)&&std::isfinite(xy.y),"Nonfinite particle size");
                            for(const auto& uv:sprite.uv)demand(std::isfinite(uv.x)&&std::isfinite(uv.y),"Nonfinite particle UV");
                        }
                    }
                }
                if(std::getenv("OB42_EFFECT_CLOCK")){
                    // Identical simulation steps must have identical particle
                    // lifetimes, even if the renderer skips or repeats a frame.
                    auto trace=[&](unsigned cadence){
                        ParticleScene fx(library,77);
                        fx.start(1,name,pose,{});
                        std::vector<size_t> counts;
                        for(unsigned frame=0;frame<150;++frame){
                            if(frame==15)fx.stop(1);
                            fx.update(1.f/30,-14.73f);
                            counts.push_back(fx.activeParticles());
                            counts.push_back(fx.meshes().size());
                            if(cadence&&frame%cadence==0)fx.sprites(g->camera);
                        }
                        return counts;
                    };
                    auto normal=trace(1),skipped=trace(7),paused=trace(0);
                    const auto peak=*std::max_element(normal.begin(),normal.end());
                    std::cout<<"CLOCK "<<name<<" peak="<<peak<<" full="<<normal[298]<<"/"<<normal.back()
                             <<" skipped="<<skipped[298]<<"/"<<skipped.back()
                             <<" no_draw="<<paused[298]<<"/"<<paused.back()<<std::endl;
                    demand(peak>0&&normal==skipped&&normal==paused,"Draw cadence changed particle lifetime");
                }
                if(std::getenv("OB42_SOUND_POSE")){
                    // Spin and translate a real effect bundle. Every child
                    // must retain its placement, independently of the owner.
                    auto original=std::move(g->effectSounds);g->effectSounds=sounds;
                    auto play=std::move(w.weaponSound);auto move=std::move(g->moveSound);
                    std::vector<GameplaySoundEvent> started;
                    std::map<uint64_t,M4> moved;
                    size_t stopped=0;
                    w.weaponSound=[&](const GameplaySoundEvent& s){
                        if(s.stop)++stopped;else started.push_back(s);
                    };
                    g->moveSound=[&](uint64_t owner,M4 p,std::optional<bool>){moved[owner]=p;};
                    VehicleWeaponEvent ev;ev.owner=0xf043200000000105ULL;
                    ev.effect=name;ev.world=pose;
                    using Kind=VehicleWeaponEvent::Kind;
                    ev.kind=Kind::ProjectileStart;w.weaponEvent(ev);
                    ev.kind=Kind::ProjectileMove;
                    ev.world=placementTransform(pos+V3{3,2,-8},V3{30,5,-13});w.weaponEvent(ev);
                    const auto& defs=sounds.effect(name);
                    float error=0;
                    demand(!defs.empty()&&started.size()==defs.size(),"Missing nested sound source");
                    for(size_t i=0;i<started.size();++i){
                        const auto current=moved.at(started[i].owner);
                        const auto expected=originalMatrixMultiply(defs[i].relative,ev.world);
                        for(int a=0;a<4;++a)error=std::max(error,simd::length(current.columns[a].xyz-expected.columns[a].xyz));
                    }
                    ev.kind=Kind::ProjectileStop;ev.effect.clear();w.weaponEvent(ev);
                    g->effectSounds=std::move(original);w.weaponSound=std::move(play);g->moveSound=std::move(move);
                    std::cout<<"SOUND_POSE "<<name<<" sources="<<started.size()<<" stopped="<<stopped<<" error="<<error<<std::endl;
                    demand(error<.001f&&stopped==started.size(),"Moving sound lost its local placement");
                }
                if(std::getenv("OB42_CHECK_GROUPED_SUPPLY")){
                    auto fx=probe.emittedObjectWorld().lock();
                    probe.reset();probe.start(1,name,pose,{});
                    demand(fx&&fx->supplies.size()==2,"Expected both grouped supply depots");
                    auto moved=pose;moved.columns[3].z+=8;
                    probe.move(1,moved,{},0);
                    for(int i=0;i<2;++i){
                        const V3 p=fx->supplies[i]->object.worldPosition();
                        demand(simd::length(p-moved.columns[3].xyz-V3{i?.5f:-.5f,0,0})<.001f,"Wrong supply placement");
                    }
                    for(int step=0;step<895;++step)probe.update(1.f/30,-14.73f);
                    demand(fx->supplies.size()==2,"Grouped supply expired too early");
                    for(int step=0;step<10;++step)probe.update(1.f/30,-14.73f);
                    demand(fx->supplies.empty(),"Supply outlived its group");
                    probe.start(2,name,pose,{});probe.stop(2);
                    demand(fx->supplies.empty(),"Retired group retained its depots");
                    std::cout<<"GROUPED_SUPPLY "<<name<<" children=2 moved=1 expired=1 cleared=1"<<std::endl;
                }
                if(std::getenv("OB42_CHECK_LOCAL_LIGHT")&&layers.count("Light.setAmbient")){
                    bool lit=false;std::set<std::string> parts;
                    probe.reset();probe.start(1,name,pose,{});
                    probe.update(1.f/30,-14.73f);
                    for(auto& mesh:probe.meshes())if(mesh.ambient.x>0&&mesh.ambient.y==0&&mesh.ambient.z==0)lit=true;
                    for(auto& sprite:probe.sprites(g->camera))if(sprite.additive)parts.insert(sprite.texture);
                    demand(lit&&parts.size()==2,"Incomplete light or flare stack");
                    auto away=g->camera;
                    away.columns[0]=-away.columns[0];away.columns[2]=-away.columns[2];
                    demand(probe.sprites(away).empty(),"Flare behind viewer");
                    for(int step=0;step<35;++step){probe.update(1.f/30,-14.73f);probe.sprites(g->camera);}
                    demand(probe.sprites(g->camera).empty()&&!probe.hasSource(1)&&probe.meshes().empty(),"Stale light or flare");
                    std::cout<<"LOCAL_LIGHT "<<name<<" parts="<<parts.size()<<" expired=1 behind=0"<<std::endl;
                }
                std::cout<<"LAYERS "<<name;
                for(const auto& layer:layers)std::cout<<" "<<layer;
                std::cout<<"\n";
                std::cout<<"CATALOG "<<name<<" active="<<live<<" particles="<<peak
                         <<" objects="<<objects<<" sounds="<<sounds.effect(name).size()<<std::endl;
            }
            probe.reset();
            demand(!missedDeadline,"Missing transient effect or emitter outlived its expected duration");
            std::cout<<"PASS catalog "<<names.size()<<" effects"<<std::endl;
            return 0;
        }
        const unsigned duration=std::getenv("OB42_DURATION")?std::stoul(std::getenv("OB42_DURATION")):450;
        const auto center=g->camera.columns[3].xyz+g->camera.columns[2].xyz*7.f;
        std::set<std::string> seen,heard;
        size_t maxObjects=0,maxChild=0,maxParticles=0,maxMeshes=0;
        for(unsigned frame=0;frame<duration;++frame){
            if(frame%30==0&&frame/30<names.size()){
                VehicleWeaponEvent e;e.kind=VehicleWeaponEvent::Kind::EndEffect;e.effect=names[frame/30];
                V3 at=center+g->camera.columns[0].xyz*(float(frame/30%3)-1.f)*4.f;
                // On bridges the terrain may be far below the listener.
                if(std::getenv("OB42_EFFECT_LISTENER"))at=g->camera.columns[3].xyz+g->camera.columns[2].xyz*2.f;
                else at.y=g->terrain.heightAt(at.x,at.z)+2;
                e.world=placementTransform(at,V3{});
                const auto id=g->serial+1;
                w.weaponEvent(e);
                std::cout<<"SPAWN_FX "<<e.effect<<" active="<<g->particles->hasSource(id)
                         <<" sounds="<<g->effectSounds.effect(e.effect).size()<<std::endl;
            }
            tick();audio->update(1.f/30);
            float pcm[3200]{};
            for(auto& v:audio->checkVoices())if(v.owner>=(uint64_t(3)<<60)&&v.owner<(uint64_t(4)<<60)&&heard.insert(v.performance).second)
                std::cout<<"CUE "<<frame<<" "<<v.performance<<" "<<v.recording<<std::endl;
            audio->checkBlock(pcm,1600,48000);
            for(float x:pcm)demand(std::isfinite(x),"Invalid effects PCM");
            if(frame%6==1)draw();
            size_t children=0;
            for(auto& [key,src]:g->active)if(!key.first&&(key.second>>56)==0xf1)++children;
            maxChild=std::max(maxChild,children);
            maxObjects=std::max(maxObjects,g->particles->activeObjects());
            maxParticles=std::max(maxParticles,g->particles->activeParticles());
            auto models=g->particles->meshes();
            maxMeshes=std::max(maxMeshes,models.size());
            for(auto& m:models){
                demand(simd::all(simd::isfinite(m.world.columns[3].xyz)),"Nonfinite emitted object");
                if(seen.insert(m.mesh).second)std::cout<<"PROP "<<frame<<" "<<m.mesh<<std::endl;
            }
            if(frame+1==duration||frame%120==119)
                std::cout<<"LIFE "<<frame<<" objects="<<g->particles->activeObjects()<<" children="<<children
                         <<" particles="<<g->particles->activeParticles()<<" meshes="<<models.size()<<std::endl;
        }
        std::cout<<"PASS visual objects="<<maxObjects<<" children="<<maxChild<<" particles="<<maxParticles
                 <<" meshes="<<maxMeshes<<" kinds="<<seen.size()<<" sounds="<<heard.size()<<std::endl;
        return 0;
    }
    if(target=="scene"){
        // Compare fixed poses and a sub-pixel camera translation. A plain
        // geometry pass provides a reference for the instanced draw path.
        const auto* coordinates=std::getenv("OB42_SCENE_EYE");
        V3 eye=g->camera.columns[3].xyz;
        if(coordinates){
            std::istringstream input(coordinates);
            float x,y,z;char sep;
            demand(bool(input>>x>>sep>>y>>sep>>z),"Invalid test eye");
            eye={x,y,z};
        }
        auto capture=[&](std::string id,V3 p,V3 aim){
            g->camera=originalRigidInverse(viewMatrix(p,aim));
            photo("qc"+id);
            std::cout<<"SCENE "<<id<<" cells="<<render.terrainCells<<" objects="<<render.sceneInstances
                     <<" calls="<<render.sceneCalls<<" eye="<<p.x<<"/"<<p.y<<"/"<<p.z<<std::endl;
            demand(render.terrainCells>0,"No visible terrain");
        };
        for(int i=0;i<4;++i){
            V3 d={float(i==1)-float(i==3),-.26f,float(i==0)-float(i==2)};
            auto id=std::to_string(i);
            render.enableSceneGpu(true);
            capture(id,eye,eye+100.f*d);
            if(std::getenv("OB42_SCENE_COMPARE")){
                capture(id+"r",eye,eye+100.f*d);
                render.enableSceneGpu(false);capture(id+"s",eye,eye+100.f*d);
                render.enableSceneGpu(true);
                const V3 shift={.004f,0,.004f};
                capture(id+"m",eye+shift,eye+shift+100.f*d);
            }
        }
        std::cout<<"PASS scene "<<map<<std::endl;return 0;
    }
    if(target=="kitdrops"){
        // Exercise the actual death callbacks and Android world pass. A Kit
        // can remain in the pickup grid without drawing a single pixel.
        phase="kit/death";
        SoldierPlayerOwner* bot=nullptr;
        for(int n=0;n<1250;++n){
            tick();
            if(!w.playerState().alive||w.driving())continue;
            if(!g->bots)break;
            for(size_t b=0;b<g->bots->botCount();++b){
                auto& owner=g->bots->bot(b);
                if(owner.player.alive&&owner.soldier()&&!owner.soldier()->seated()&&owner.hand.kitRoot){
                    bot=&owner;break;
                }
            }
            if(bot)break;
        }
        demand(w.playerState().alive&&!w.driving()&&(!g->bots||bot),"Need on-foot Kit owners");
        auto check=[&](SoldierPlayerOwner& owner){
            const auto id=owner.hand.kitOwner;
            auto* root=owner.hand.kitRoot;
            auto* actor=owner.soldier();
            demand(id&&root&&actor,"Missing equipped Kit");
            const auto position=actor->state().object.worldPosition();
            if(owner.bot)actor->damageAt(100000.f,position);
            else w.damageSoldier(*actor,100000.f,position,{});
            demand(!owner.player.alive&&!owner.hand.kitOwner,"Death did not release Kit");
            auto drops=w.droppedSoldierKits();
            auto found=std::find_if(drops.begin(),drops.end(),[&](const auto& d){return d.identity==id;});
            demand(found!=drops.end()&&found->definition&&found->definition->worldGeometry,"Missing world Kit");
            const auto& geo=*found->definition->worldGeometry;
            demand(!geo.geometry.parts.empty(),"Choose a Kit with a pickup mesh for this test");
            auto focus=originalTransformPoint(found->world,(geo.geometry.bounds.minimum+geo.geometry.bounds.maximum)*.5f*geo.scale);
            auto sample=[&]{
                render.render(display.w,display.h,0);
                std::vector<uint32_t> pixels(256*256);
                glReadPixels(display.w/2-128,display.h/2-128,256,256,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
                demand(glGetError()==GL_NO_ERROR,"Kit framebuffer read failed");
                return pixels;
            };
            // Freeze the simulation and vary only the dropped root's disabled
            // flag. Require repeatable differences, not moving background pixels.
            auto visiblePixels=[&](V3 offset){
                g->camera=originalRigidInverse(viewMatrix(focus+offset,focus));
                auto visible=sample();
                root->updateFlags(1);
                auto hidden=sample();
                root->updateFlags(0,1);
                auto restored=sample();
                unsigned changed=0;
                for(size_t i=0;i<visible.size();++i)
                    if(visible[i]==restored[i]&&visible[i]!=hidden[i])++changed;
                return changed;
            };
            // A nearby vehicle or wall may occlude one side of the drop.
            auto changed=visiblePixels(V3{.55f,1.35f,-.85f});
            if(changed<=16)changed=visiblePixels(V3{-.55f,1.35f,.85f});
            std::cout<<"DROP_PIXELS "<<(owner.bot?"bot":"player")<<" "<<found->definition->name
                     <<" mesh="<<geo.mesh<<" pixels="<<changed<<std::endl;
            return changed;
        };
        const auto localPixels=check(w.localPlayerOwner());
        const auto botPixels=bot?check(*bot):0;
        demand(localPixels>16&&(!bot||botPixels>16),"Dropped Kit did not render");
        w.clearRoundKits();
        demand(w.droppedSoldierKits().empty(),"Disabled Kits survived round cleanup");
        render.render(display.w,display.h,0);
        std::cout<<"KIT_DROPS_OK"<<std::endl;
        return 0;
    }
    if(target=="skyframes"){
        const float half=g->terrain.worldSize*.5f;
        const V3 eye={half,g->terrain.heightAt(half,half)+40.f,half};
        for(int pitch:{10,55,85}){
            g->camera=placementTransform(eye,V3{0,float(-pitch),0});
            for(int phase=0;phase<2;++phase){
                render.render(display.w,display.h,phase?3.f:0.f);
                glFinish();demand(glGetError()==GL_NO_ERROR,"Sky GL error");
                std::vector<uint8_t> pixels(display.w*display.h*4);
                glReadPixels(0,0,display.w,display.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
                for(size_t i=0;i<pixels.size();i+=4)std::swap(pixels[i],pixels[i+2]);
                const auto bytes=uint32_t(pixels.size());
                uint32_t header[]={54+bytes,0,54,40,unsigned(display.w),unsigned(display.h),0x200001,0,bytes,0,0,0,0};
                auto file=std::string(argv[1])+"/sky"+std::to_string(pitch)+"_"+std::to_string(phase)+".bmp";
                std::ofstream(file,std::ios::binary).write("BM",2).write((char*)header,sizeof(header)).write((char*)pixels.data(),bytes);
            }
        }
        std::cout<<"SKY_FRAMES_OK"<<std::endl;
        return 0;
    }
    if(target=="media"){
        auto capture=[&](std::string label){
            render.render(display.w,display.h,1.f/30);glFinish();
            demand(glGetError()==GL_NO_ERROR,"Media capture GL error");
            std::vector<uint8_t> rgba(display.w*display.h*4);
            glReadPixels(0,0,display.w,display.h,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
            for(size_t n=0;n<rgba.size();n+=4)std::swap(rgba[n],rgba[n+2]);
            const auto bytes=unsigned(rgba.size());
            uint32_t header[]={54u+bytes,0,54,40,unsigned(display.w),unsigned(display.h),0x200001,0,bytes,0,0,0,0};
            std::ofstream(std::string(argv[1])+"/"+label+".bmp",std::ios::binary).write("BM",2)
                .write((char*)header,sizeof(header)).write((char*)rgba.data(),bytes);
        };
        const float half=g->terrain.worldSize*.5f;
        auto option=[](const char* name,float def){auto v=std::getenv(name);return v?std::stof(v):def;};
        const V3 eye={half,g->terrain.heightAt(half,half)+option("OB42_MEDIA_HEIGHT",7.f),half};
        unsigned blends=0;
        for(const auto& inst:g->scene.instances){
            const auto& mesh=g->scene.meshes.at(inst.mesh);
            if(mesh.bounds.originRadius()<250)continue;
            for(auto& p:mesh.parts)if(p.transparent){
                std::cout<<"LARGE_ALPHA "<<inst.mesh<<" tex="<<p.texture<<" depth="<<p.depthWrite
                         <<" ref="<<p.alphaTestRef<<" moving="<<inst.moving<<" pos="
                         <<inst.matrix.columns[3].x<<"/"<<inst.matrix.columns[3].y<<"/"<<inst.matrix.columns[3].z<<"\n";
                ++blends;
            }
        }
        for(int p:{0,20,55,85}){
            g->camera=placementTransform(eye,V3{0,float(-p),0});capture("sky"+std::to_string(p));
        }
        g->camera=placementTransform(eye,V3{});capture("empty");
        auto fx=std::getenv("OB42_EXPLOSION");
        demand(bool(g->particles),"No map effects");
        // Optional layer-isolation images supplement the original scene.
        const auto* selected=std::getenv("OB42_MEDIA_LAYER");
        if(selected){
            auto& t=g->particleData.textures;
            for(auto i=t.begin();i!=t.end();)if(i->first!=selected)i=t.erase(i);else ++i;
            if(std::string(selected)!="mesh")g->particleData.meshes.clear();
        }
        g->particles->start(0x1324,fx?fx:"e_explgrenade",placementTransform(eye+V3{0,0,option("OB42_MEDIA_RANGE",12.f)},{}));
        for(int i=1;i<=22;++i){
            g->particles->update(1.f/30,9.82f);
            if(i==1||i==2||i==4||i==7||i==11||i==15||i==22)capture("burst"+std::to_string(i));
            for(const auto& v:g->particles->meshes()){
                if(selected&&std::string(selected)!="mesh")continue;
                const auto& mesh=g->particleData.meshes.at(v.mesh);
                for(const auto& p:mesh.parts)
                    std::cout<<"MESH_FX "<<i<<" "<<v.mesh<<" "<<p.texture<<" size="<<v.scale.x<<"/"<<v.scale.y
                             <<" opacity="<<int(v.alpha)<<" blended="<<p.transparent<<" ref="<<p.alphaTestRef<<"\n";
            }
        }
        std::cout<<"MEDIA_OK large_alpha="<<blends<<std::endl;
        return 0;
    }
    if(target=="parkart"){
        for(int t=0;t<180&&!w.playerState().alive;++t)tick();
        demand(w.playerState().alive&&w.parkBays().size(),"Not in a vehicle park");
        for(int t=0;t<20;++t)tick();
        demand(g->scene.instances.size()>=w.parkBays().size(),"Incomplete parking signs");
        auto shot=[&](const std::string& label,V3 from,V3 to){
            g->camera=originalRigidInverse(viewMatrix(from,to));photo(label);
        };
        photo("start");
        shot("apron",V3{3060,72,3814},V3{3048,69,3873});
        shot("north",V3{3068,147,3800},V3{3072,68,4570});
        shot("vehicle",V3{2998,73,3993},V3{3016,69,4032});
        shot("view",V3{2925,99,3772},V3{3250,68,3950});
        shot("tower",V3{3655,99,3852},V3{3790,86,3928});
        shot("basin",V3{5392,193,3870},V3{5450,63,4268});
        shot("ramp",V3{1347,118,3802},V3{1282,70,4570});
        for(size_t i=0;i<w.parkBays().size();++i){
            if(i>0&&w.parkBays()[i].code.front()==w.parkBays()[i-1].code.front())continue;
            if(!w.visitParkBay(i))continue;
            for(int j=0;j<3;++j)tick();
            photo("seat"+w.parkBays()[i].code);
            w.selectCamera(VehicleCameraCommand::Chase);
            for(int j=0;j<4;++j)tick();
            photo("chase"+w.parkBays()[i].code);
        }
        std::cout<<"PARK_ART instances="<<g->scene.instances.size()<<" signs="<<w.parkBays().size()<<std::endl;
        return 0;
    }
#ifdef OPENBF42_COMPONENT_TEST
    if(target=="vehicleart"){
        for(const auto& [tag,locations]:g->overlay.visualOffsets())
            std::cout<<"VISUAL_OFFSET "<<tag<<" count="<<locations.size()<<std::endl;
        const bool album=std::getenv("OB42_PARK_ALBUM");
        std::map<std::string,std::pair<std::string,size_t>> entries;
        std::stringstream names;
        if(album){
            for(size_t i=0;i<w.parkBays().size();++i){
                const auto& bay=w.parkBays()[i];
                const auto actual=w.parkVehicle(i);
                demand(actual.has_value(),"Missing live park model");
                entries[bay.vehicle]={bay.code,*actual};names<<bay.vehicle<<" ";
            }
        }else if(auto provided=std::getenv("OB42_VEHICLE_VIEWS"))names<<provided;
        size_t found=0;
        for(std::string name;names>>name;){
            size_t i=0;
            if(album)i=entries.at(name).second;
            else for(;i<w.modelCount();++i)if(!w.modelRemoved(i)&&w.modelDefinition(i).name==name)break;
            if(i==w.modelCount())continue;
            ++found;
            const auto& model=w.modelDefinition(i);
            auto root=w.modelWorld(i,0);
            for(size_t n=0;n<model.nodes.size();++n){
                const auto& node=model.nodes[n];
                if(node.mesh.empty()&&node.seatedMesh.empty())continue;
                auto a=node.model.columns[3].xyz;
                auto b=originalTransformPoint(originalRigidInverse(root),w.modelWorld(i,n).columns[3].xyz);
                std::cout<<"PART "<<name<<" "<<n<<" "<<node.name<<" parent="<<node.parent<<" mesh="<<node.mesh
                         <<" seated="<<node.seatedMesh<<" base="<<a.x<<"/"<<a.y<<"/"<<a.z
                         <<" current="<<b.x<<"/"<<b.y<<"/"<<b.z<<std::endl;
            }
            if(std::getenv("OB42_SIDE_ONLY")){
                const bool frameHull=std::getenv("OB42_HULL_BOUNDS")!=nullptr;
                V3 lo={INFINITY,INFINITY,INFINITY},hi=-lo;
                // The guide needs a complete, centred silhouette even on a
                // long barrel, a tall gun or an aircraft with folded wings.
                // Fit the rendered vertices against the four perspective
                // planes, including the live rotation of each weapon pivot.
                const bool fit=frameHull&&album;
                const auto forward=simd::normalize(originalTransformDirection(root,V3{-.91f,-.42f,-.78f}));
                const auto right=cameraRight(forward),up=simd::cross(forward,right);
                const float ty=.77f*std::tan(.5f*g->fov),tx=ty*float(display.w)/display.h;
                float leftEdge=-INFINITY,rightEdge=-INFINITY,topEdge=-INFINITY,bottomEdge=-INFINITY,minDepth=INFINITY;
                std::vector<bool> framing;
                float floor=-INFINITY;
                if(fit){
                    const char group=entries.at(name).first.front();
                    if(group=='G'||group=='F')
                        floor=g->terrain.heightAt(root.columns[3].x,root.columns[3].z);
                    // Culling markers, beam volumes and foundations below
                    // the surface do not bound a usable display. For a bank
                    // of independent controls spread over a whole ship or
                    // tower, frame a real station. All parts still render.
                    struct Extent {size_t index;V3 center;float size;};
                    std::vector<Extent> shapes;
                    float widest=0;
                    for(size_t j=0;j<model.nodes.size();++j){
                        const auto& n=model.nodes[j];
                        auto geo=g->vehicles.meshes.find(n.mesh);
                        if(geo==g->vehicles.meshes.end()||!n.initiallyVisible()||n.type=="effectbundle"||
                           n.mesh.find("_dummy")!=std::string::npos||n.mesh.find("_thing_")!=std::string::npos||
                           n.mesh.find("invis")!=std::string::npos||n.mesh.find("/1p_")!=std::string::npos||
                           simd_length(n.model.columns[3].xyz)>300.f)continue;
                        if(model.componentBinding&&model.componentBinding(model.name.c_str(),n.mesh.c_str(),"viewhelper"))continue;
                        const auto& bounds=geo->second.bounds;
                        const auto a=bounds.minimum*n.meshScale,b=bounds.maximum*n.meshScale;
                        const auto middle=originalTransformPoint(w.modelWorld(i,j),(a+b)*.5f);
                        const float span=simd_length(b-a);
                        if(middle.y+span*.5f<floor||span<.05f||!std::isfinite(span))continue;
                        if(n.type!="firearms")widest=std::max(widest,span);
                        shapes.push_back({j,middle,span});
                    }
                    if(widest>0)shapes.erase(std::remove_if(shapes.begin(),shapes.end(),[&](auto& shape){
                        return model.nodes[shape.index].type=="firearms"&&shape.size>std::max(60.f,8.f*widest);
                    }),shapes.end());
                    if(!shapes.empty()){
                        framing.assign(model.nodes.size(),false);
                        float biggest=0;for(auto& shape:shapes)biggest=std::max(biggest,shape.size);
                        V3 anchor=root.columns[3].xyz;
                        float nearest=INFINITY;
                        for(auto& shape:shapes){
                            if(shape.size<.5f*biggest)continue;
                            float gap=simd_distance(root.columns[3].xyz,shape.center);
                            if(gap<nearest){anchor=shape.center;nearest=gap;}
                        }
                        for(auto& shape:shapes)framing[shape.index]=
                            simd_distance(shape.center,anchor)<=std::max(4.f,1.65f*biggest);
                    }
                }
                for(size_t j=0;j<model.nodes.size();++j){
                    if(!framing.empty()&&!framing[j])continue;
                    const auto& node=model.nodes[j];
                    auto geo=g->vehicles.meshes.find(node.mesh);
                    if(geo==g->vehicles.meshes.end()||!node.initiallyVisible())continue;
                    if(std::getenv("OB42_SHOW_MATERIAL"))for(auto& part:geo->second.parts)
                        std::cout<<"MATERIAL "<<name<<" "<<j<<" "<<node.name<<" "<<part.material<<" tex="<<part.texture
                                 <<" triangles="<<part.indices.size()/3<<" transparent="<<part.transparent<<std::endl;
                    if(frameHull){
                        if(model.componentBinding&&model.componentBinding(model.name.c_str(),node.mesh.c_str(),"viewhelper"))continue;
                        if(!node.initiallyVisible()||(!fit&&node.type=="firearms")||node.type=="effectbundle"||
                           node.mesh.find("/1p_")!=std::string::npos||simd_length(node.model.columns[3].xyz)>300.f)continue;
                    }else if(node.type!="animatedbundle"&&node.type!="spring")continue;
                    const auto actual=fit?w.modelWorld(i,j):node.model;
                    for(auto& part:geo->second.parts)for(auto& v:part.vertices){
                        auto q=originalTransformPoint(actual,v.position*node.meshScale);
                        if(fit){
                            q.y=std::max(q.y,floor);
                            const auto r=q-root.columns[3].xyz;
                            const float x=simd::dot(r,right)/tx,y=simd::dot(r,up)/ty,z=simd::dot(r,forward);
                            rightEdge=std::max(rightEdge,x-z);leftEdge=std::max(leftEdge,-x-z);
                            topEdge=std::max(topEdge,y-z);bottomEdge=std::max(bottomEdge,-y-z);
                            minDepth=std::min(minDepth,z);
                        }else{
                            lo=simd::min(lo,q);hi=simd::max(hi,q);
                        }
                    }
                }
                auto center=simd::all(simd::isfinite(lo))?(lo+hi)*.5f:V3{};
                float length=simd::all(simd::isfinite(hi))?std::clamp(float(hi.z-lo.z),4.f,40.f):7.f;
                center.y+=.12f*length;
                auto eye=center+V3{1.33f*length,.14f*length,.13f*length};
                if(frameHull&&simd::all(simd::isfinite(hi))){
                    center=(lo+hi)*.5f;
                    length=std::clamp(std::max({float(hi.z-lo.z),float(hi.x-lo.x),1.6f*float(hi.y-lo.y)}),2.f,350.f);
                    eye=center+(album?V3{.91f*length,.42f*length,.78f*length}:V3{1.08f*length,.44f*length,-.62f*length});
                }
                if(std::getenv("OB42_SIDE_LEFT"))eye.x=-eye.x;
                if(fit&&std::isfinite(minDepth)){
                    const float distance=std::max({(rightEdge+leftEdge)*.5f,(topEdge+bottomEdge)*.5f,.85f-minDepth});
                    const auto focus=root.columns[3].xyz+right*(tx*(rightEdge-leftEdge)*.5f)+up*(ty*(topEdge-bottomEdge)*.5f);
                    auto origin=focus-distance*forward;
                    g->camera=originalRigidInverse(viewMatrix(origin,origin+forward*std::max(1.f,std::abs(distance))));
                }else{
                    g->camera=originalRigidInverse(viewMatrix(originalTransformPoint(root,eye),originalTransformPoint(root,center)));
                }
                if(album)name=entries.at(name).first;
                std::replace(name.begin(),name.end(),'/','+');
                photo(name);
                if(std::getenv("OB42_VISUAL_LAYERS")){
                    auto& graph=w.dynamics(i).graph;
                    std::vector<unsigned> saved;
                    for(auto& n:graph.nodes)saved.push_back(n->object.flags);
                    for(int group=0;group<3;++group){
                        for(size_t n=0;n<graph.nodes.size();++n){
                            auto& def=model.nodes[n];
                            int type=def.type=="spring"?1:def.type=="animatedbundle"?2:0;
                            graph.nodes[n]->object.flags=type==group?saved[n]:saved[n]&~2u;
                        }
                        photo(name+std::to_string(group));
                    }
                    for(size_t n=0;n<graph.nodes.size();++n)graph.nodes[n]->object.flags=saved[n];
                }
                std::cout<<"SIDE_VIEW "<<name<<" parts="<<render.vehiclePartsDrawn(i)<<std::endl;continue;
            }
            if(auto requested=std::getenv("OB42_FOCUS_NODE")){
                auto it=std::find_if(model.nodes.begin(),model.nodes.end(),[&](const auto& n){return n.name==requested;});
                demand(it!=model.nodes.end(),"Focus node absent");
                auto center=w.modelWorld(i,size_t(it-model.nodes.begin())).columns[3].xyz;
                int side=0;
                for(V3 local:{V3{2.45f,.2f,1.18f},V3{-2.f,.68f,2.f},V3{0,.15f,3.5f}}){
                    auto eye=center+root.columns[0].xyz*local.x+root.columns[1].xyz*local.y+root.columns[2].xyz*local.z;
                    g->camera=originalRigidInverse(viewMatrix(eye,center));
                    photo(name+"focus"+std::to_string(side++));
                }
            }
            float size=std::getenv("OB42_VIEW_SIZE")?std::stof(std::getenv("OB42_VIEW_SIZE")):1.f;
            int j=0;
            for(V3 eye:{V3{8,5,-16},V3{0,18,-1},V3{0,2,17},V3{16,1,-1}}){
                g->camera=originalRigidInverse(viewMatrix(originalTransformPoint(root,eye*size),
                    originalTransformPoint(root,V3{0,0,-1}*size)));
                photo(name+std::to_string(j++));
                std::cout<<"DRAWN "<<name<<" parts="<<render.vehiclePartsDrawn(i)<<std::endl;
            }
        }
        demand(found&&(!album||found==w.parkBays().size()),"Incomplete vehicle presentation");
        std::cout<<"VEHICLE_VIEWS "<<found<<std::endl;return 0;
    }
#endif
    if(target=="results"){
        phase="debrief";
        auto& game=*w.conquestState();
        // Exhaust a team using the normal ticket/availability API.
        std::array<ConquestTeamAvailability,3> available{};
        available[2].groups=1;available[2].alive=true;
        for(unsigned i=0;i<1200&&game.playing();++i)game.advanceTickets(1.f,i+1,available);
        demand(!game.playing(),"Test did not reach the debriefing");
        for(int n=0;n<70;++n)tick();
        photo("results");
        auto initial=ui.endValues;
        auto buttons=ui.frame.buttons;
        std::set<ConquestRoundAction> fired;
        for(auto& b:buttons){
            const auto box=b.rectangle;
            auto point=V2{box[0]+box[2]*.5f,box[1]+box[3]*.5f};
            auto xy=paint.ui.unproject(paint.ui.project(point));
            ui.result=ConquestRoundAction::None;ui.endValues=initial;
            ui.click(xy);
            for(int n=0;n<100&&ui.result==ConquestRoundAction::None;++n)ui.update(1.f/30);
            std::cout<<"BUTTON "<<b.action<<" at="<<point.x<<"/"<<point.y<<" action="
                <<(ui.result==ConquestRoundAction::Done?"abort":ui.result==ConquestRoundAction::Replay?"replay":"none")<<std::endl;
            if(ui.result!=ConquestRoundAction::None)fired.insert(ui.result);
        }
        demand(fired.size()==2,"Debriefing action not delivered");
        std::cout<<"HUD_OK results"<<std::endl;return 0;
    }
    for(int i=0;i<1400&&!w.playerState().alive;++i)tick();
    demand(w.playerState().alive,"No live player for HUD");
    for(int i=0;i<70;++i)tick();
    if(target=="feedback"){checkFeedbackRound(*g);return 0;}
    if(target=="burst"){checkWeaponPlayback(*g);return 0;}
    if(target=="motionaudio"){
        auto audio=std::make_shared<Audio>(*g);audio->open(false);
        const auto profile=SoldierSoundProfile::load(g->assets);
        const auto& bank=audio->inspectBank();
        demand(!bank.performances.empty(),"Empty gameplay mixer");
        for(size_t i=0;i<profile.performances.size();++i){
            const auto& file=profile.performances[i];
            if(!file.empty()&&i!=SoldierSoundProfile::voiceSlot)
                demand(bank.performances.count(file),"Lost declared soldier performance");
        }
        // Include holes in the extension table. They may not shift the next
        // valid registration, and trigger selection must remain one-based.
        auto extended=profile;extended.performances.emplace_back();
        extended.performances.emplace_back("extra.ssc");
        SoldierSoundState sound(std::move(extended));
        auto selected=sound.update(.033f,unsigned(profile.performances.size()+2),[]{return 0u;});
        demand(selected&&selected->performance=="extra.ssc","Extended soldier sound index shifted");
        unsigned audible=0,walking=0,weapon=0;float peak=0;
        auto andThen=w.weaponSound;
        const auto owner=w.localPlayerOwner().hand.presentationOwner;
        w.weaponSound=[&](const GameplaySoundEvent& e){
            if(e.owner==owner&&!e.stop)++weapon;
            andThen(e);
        };
        const auto shots=w.weaponShots();
        for(unsigned i=0;i<220;++i){
            keys={};
            if(i<95){keys.forward=1;keys.held=Controls::Walk;}
            if(i==110||i==180)keys.pressed=keys.held=Controls::Fire;
            g->frame(1./30,keys);ui.update(1.f/30);audio->update(1.f/30);
            float pcm[3200]{};audio->checkBlock(pcm,1600,48000);
            float local=0;
            for(float v:pcm){demand(std::isfinite(v),"Nonfinite audio");local=std::max(local,std::abs(v));}
            peak=std::max(local,peak);
            if(local>1.e-6f){++audible;if(i<95)++walking;}
            g->finish(1.f/30);
        }
        w.weaponSound=andThen;
        audio->auditSources(std::cout);
        std::cout<<"AUDIO slots="<<profile.performances.size()<<" bank="<<bank.performances.size()<<" audible="<<audible
                 <<" walk="<<walking<<" peak="<<peak<<" fire_events="<<weapon<<" shots="<<w.weaponShots()-shots<<std::endl;
        demand(peak>0&&audible&&walking&&weapon&&w.weaponShots()>shots,"Movement or shooting audio missing");
        std::cout<<"MOTION_AUDIO_OK"<<std::endl;return 0;
    }
    if(target=="walk"){
        demand(!w.driving(),"Movement test needs infantry");
        for(int mode:{0,1,0}){
            std::string last;
            for(unsigned step=0;step<52;++step){
                keys={};keys.forward=1;keys.held=mode?Controls::Walk:0;
                auto probe=keys;
                demand(probe.sample(w).soldier.walk==bool(mode),"Walk input did not reach the player");
                g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
                demand(w.playerState().alive&&!w.driving(),"Movement fixture lost the selected soldier");
                const auto& name=g->soldier->lowerAnimation()->name();
                if(name!=last||step==51){
                    last=name;
                    std::cout<<"WALK tick="<<step<<" active="<<mode<<" state="<<name<<" velocity="
                             <<simd_length(g->soldier->state().physics.velocity)<<"\n";
                }
            }
        }
        std::cout<<"WALK_OK on=1 off=1"<<std::endl;
        return 0;
    }
    if(target=="localvoice"){
        auto audio=std::make_shared<Audio>(*g);audio->open(false);
        const uint64_t id=w.localPlayerOwner().hand.presentationOwner;
        auto prior=w.weaponSound;unsigned start=0,stop=0,release=0;
        w.weaponSound=[&](const GameplaySoundEvent& e){
            if(e.owner==id){
                if(e.stop){++stop;if(!e.patches.empty())++release;}
                else if(e.patches==std::vector<unsigned>{5})++start;
            }
            prior(e);
        };
        auto step=[&](int pressed,int held,float move){
            keys={};keys.pressed=pressed;keys.held=held;keys.forward=move;
            g->frame(1./30,keys);ui.update(1.f/30);audio->update(1.f/30);
            float buf[3200]{};audio->checkBlock(buf,1600,48000);
            unsigned active=0;
            for(auto& v:audio->checkVoices())if(v.owner==id&&v.loop)++active;
            g->finish(1.f/30);
            return active;
        };
        for(int n=0;n<48;++n)step(0,0,0);
        auto& h=w.localPlayerOwner().hand;
        std::cout<<"LOCAL selected="<<h.presentedItem<<" slot="<<h.presentedSlot<<std::endl;
        const auto initial=h.presentedSlot;
        unsigned sounded=0,released=0;
        for(int pass=0;pass<3;++pass){
            auto before=start;unsigned peak=0;
            for(int n=0;n<12;++n)peak=std::max(peak,step(n?0:Controls::Fire,Controls::Fire,pass==1?1.f:0.f));
            if(start>before&&peak)++sounded;
            if(pass==2&&std::getenv("OB42_LOCAL_DEATH")){
                w.setSoldierWeaponWorld({});
                auto& actor=*g->soldier;
                w.damageSoldier(actor,100000.f,actor.state().object.worldPosition(),{});
                demand(!w.playerState().alive,"Missing local death");
            }
            int late=0;
            for(int n=0;n<70;++n){
                int press=0;
                if(pass==2&&!std::getenv("OB42_LOCAL_DEATH")){
                    const auto* menu=w.soldierWeaponSelection();
                    if(n<12&&h.presentedSlot==initial&&menu){
                        if(!menu->visible||menu->directSelection||menu->selected==initial)press=Controls::Next;
                        else press=Controls::Fire;
                    }
                }
                if(pass==1&&n<55)w.setSoldierWeaponWorld({});
                auto voices=step(press,0,pass==1&&n<26?1.f:0.f);
                if(n>39)late+=voices;
            }
            released+=!late;
            if(peak&&pass==1)demand(!late,"Release paused during a pose gap");
            std::cout<<"LOCAL_PASS n="<<pass<<" events="<<start-before<<" peak="<<peak<<" late="<<late<<" selected="<<h.presentedItem<<std::endl;
        }
        w.weaponSound=prior;
        std::cout<<"LOCALVOICE started="<<start<<" stop="<<stop<<" release="<<release<<" sounded="<<sounded<<" clean="<<released
            <<" death="<<bool(std::getenv("OB42_LOCAL_DEATH"))<<std::endl;
        demand(sounded>0&&released==3&&stop>0,"No loop coverage or a loop survived the local presentation");
        if(!std::getenv("OB42_LOCAL_DEATH"))demand(h.presentedSlot>=0&&h.presentedSlot!=initial,"Item switch not observed");
        return 0;
    }
    if(target=="voicelife"){
        auto audio=std::make_shared<Audio>(*g);audio->open(false);
        const auto& bank=audio->inspectBank();
        auto advance=[&](unsigned n){
            while(n--){
                audio->update(1.f/30);
                float pcm[3200]{};
                audio->checkBlock(pcm,1600,48000);
            }
        };
        auto count=[&](uint64_t owner){
            size_t n=0;
            for(auto& v:audio->checkVoices())if(v.owner==owner&&v.loop)++n;
            return n;
        };
        advance(3);
        demand(g->bots&&g->bots->botCount(),"Voice lifetime test requires bots");
        unsigned candidates=0,started=0,stale=0;
        const bool skipPose=std::getenv("OB42_NO_POSE");
        if(auto delay=std::getenv("OB42_VOICE_DELAY"))for(int n=std::stoi(delay);n>0;--n){tick();advance(1);}
        const auto* boarding=std::getenv("OB42_BOARD_AUDIO");
        size_t model=0;
        if(boarding){
            while(model<w.modelCount()&&w.modelDefinition(model).name!=boarding)++model;
            demand(model<w.modelCount(),"Test vehicle missing");
        }
        auto sink=w.weaponSound;
        for(size_t i=0;i<g->bots->botCount()&&started<4;++i){
            auto& bot=g->bots->bot(i);auto& h=bot.hand;auto* actor=bot.soldier();
            if(!bot.player.alive||!actor||actor->seated()||!h.inventory||!h.world||!h.sounds.count(h.presentedSlot))continue;
            if(boarding&&bot.player.team!=int(w.modelDefinition(model).team))continue;
            auto* current=h.inventory->selectedItem();if(!current||h.presentedSlot!=h.inventory->selectedIndex())continue;
            const auto& scripts=current->firearms().definition().soundScripts;
            if(scripts.empty()||!bank.performances.count(scripts.front()))continue;
            auto& performance=bank.performances.at(scripts.front());
            bool loop=false;
            for(size_t n:{0u,5u})if(n<performance.patches.size())for(auto& l:performance.patches[n].layers)loop|=l.sound.loop&&bool(l.sound.sample);
            if(!loop)continue;
            ++candidates;
            const auto id=AiHostedRound::presentationId(h.presentationOwner);
            // Use the same producer and server identity as hosted playback,
            // placing the listener nearby to make all distance checks repeatable.
            auto pose=g->camera;pose.columns[3].xyz+=g->camera.columns[2].xyz;
            for(auto e:h.sounds.at(h.presentedSlot)->observeInput(true,0,0,true,h.presentationOwner,pose)){
                e.owner=AiHostedRound::presentationId(e.owner);sink(e);
            }
            advance(4);
            if(!count(id))continue;
            ++started;
            auto script=scripts.front();
            bool right=false,wrong=false;
            w.weaponSound=[&](const GameplaySoundEvent& e){
                if(e.stop&&e.performance==script){
                    right|=e.owner==id;wrong|=e.owner==h.presentationOwner&&e.owner!=id;
                }
                sink(e);
            };
            if(skipPose)h.world.reset();
            if(boarding){
                auto& graph=w.dynamics(model).graph;
                const auto entry=testEntryDoor(graph);
                demand(bool(entry),"No entry for audit");
                actor->state().object.setPhysicsPosition(graph.nodes[*entry]->object.worldPosition());
                demand(g->bots->auditBotVehicleEntry(i,model),"No free seat for audit");
                tick();demand(actor->seated(),"Seat transition did not run");
            }else{
                w.damageSoldier(*actor,100000.f,actor->state().object.worldPosition(),{w.playerState().id,false,false,{}});
                demand(!bot.player.alive,"Death transition did not run");
            }
            w.weaponSound=sink;
            advance(90);auto remaining=count(id);
            std::cout<<"VOICE owner="<<id<<" script="<<script<<" missingPose="<<skipPose<<" matched="<<right
                     <<" mismatched="<<wrong<<" remaining="<<remaining<<std::endl;
            stale+=!right||wrong||remaining>0;
            if(boarding)break;
        }
        std::cout<<"LIFETIME candidates="<<candidates<<" started="<<started<<" stale="<<stale<<std::endl;
        demand(started,"No currently active loop script for the transition");
        demand(!stale,"Detached voice after bot lifetime");
        return 0;
    }
    if(target=="soundworld"){
        auto audio=std::make_shared<Audio>(*g);audio->open(false);
        const bool watching=std::getenv("OB42_HAPTICS_WATCH");
        auto oldSound=w.weaponSound;
        auto oldEvent=w.weaponEvent;
        unsigned otherFire=0,falseFire=0,blasts=0;
        if(watching){
            g->haptics.enabled=true;
            w.weaponSound=[&](const GameplaySoundEvent& e){
                if(!e.stop&&e.playback==GameplaySoundEvent::Playback::WhileHeld&&e.patches==std::vector<unsigned>{5})
                    ++otherFire;
                oldSound(e);
            };
            w.weaponEvent=[&](const VehicleWeaponEvent& e){
                if(e.kind==VehicleWeaponEvent::Kind::Blast)++blasts;
                oldEvent(e);
            };
        }
        const auto& bank=audio->inspectBank();
        if(std::getenv("OB42_SCAN_AUDIO")){
            unsigned total=0,missing=0,heard=0;
            for(const auto& [name,program]:bank.performances){
                ++total;
                GameplaySoundBank part;part.performances.emplace(name,program);
                AnimationRandomStream rng{17};
                GameplaySoundScene test(std::move(part),[&]{return rng.next();});
                size_t layers=0;for(auto& patch:program.patches)for(auto& layer:patch.layers)layers+=bool(layer.sound.sample);
                float peak=0;
                if(layers)for(float distance:{1.f,10.f,100.f}){
                    test.reset();
                    GameplaySoundEvent e;e.owner=1;e.position=V3{0,0,distance};e.performance=name;
                    e.controls.engine=1;e.controls.external1=.85f;e.controls.speed=42;e.controls.acceleration=25;
                    test.event(e);
                    for(int i=0;i<30;++i){
                        if(i==24){e.stop=true;test.event(e);}
                        test.update(1.f/15,matrix_identity_float4x4);
                        float buf[1024]{};test.mix(buf,512,48000);
                        for(auto sample:buf){demand(std::isfinite(sample),"Non-finite sound sample");peak=std::max(peak,std::abs(sample));}
                        if(peak>1.e-6f)break;
                    }
                    if(peak>1.e-6f)break;
                }
                if(!layers)++missing;
                if(peak>1.e-6f)++heard;
                std::cout<<"PERFORMANCE "<<name<<" layers="<<layers<<" peak="<<peak<<"\n";
            }
            std::cout<<"LIBRARY total="<<total<<" no_samples="<<missing<<" output="<<heard<<std::endl;
        }
        size_t silent=0,local=0,remote=0,worldAudio=0,motion=0,transient=0,maxActive=0;
        unsigned peakAlive=0,afterStart=0;
        const size_t slots=g->bots?g->bots->botCount():0;
        if(auto count=std::getenv("OB42_BOTS"))demand(slots==std::stoul(count),"Different audio test bot count");
        std::set<std::pair<uint64_t,std::string>> captured;
        std::map<uint64_t,size_t> soldiers;
        for(size_t n=0;n<slots;++n)soldiers[AiHostedRound::presentationId(g->bots->bot(n).hand.presentationOwner)]=n;
        std::map<std::pair<uint64_t,std::string>,unsigned> detached;
        unsigned longest=0,tracked=0;
        float peak=0;int steps=std::getenv("OB42_STEPS")?std::stoi(std::getenv("OB42_STEPS")):900;
        for(int i=0;i<steps;++i){
            keys={};keys.forward=i%150<100?1:-1;
            if(i%150==104)keys.pressed=Controls::Jump;
            g->frame(1./30,keys);ui.update(1.f/30);audio->update(1.f/30);
            if(watching){
                const auto f=g->haptics.frame;
                falseFire+=f.fire;
            }
            if(i%90==0)draw();
            float block[3200]{};
            for(int k=0;k<1600;k+=160)audio->checkBlock(block+2*k,160,48000);
            bool nonzero=false;
            for(float v:block){demand(std::isfinite(v)&&std::abs(v)<=1,"Invalid mixed sample");peak=std::max(peak,std::abs(v));nonzero|=std::abs(v)>1.e-6f;}
            if(!nonzero){++silent;if(i>0)++afterStart;}
            peakAlive=std::max(peakAlive,g->botLives());
            auto observed=audio->checkVoices();maxActive=std::max(maxActive,observed.size());
            std::set<std::pair<uint64_t,std::string>> inactive;
            for(auto& v:observed){
                if(v.loop&&soldiers.count(v.owner)){
                    ++tracked;
                    auto& bot=g->bots->bot(soldiers.at(v.owner));
                    auto* actor=bot.soldier();
                    const auto* item=bot.hand.inventory?bot.hand.inventory->selectedItem():nullptr;
                    bool attached=bot.player.alive&&actor&&!actor->dead()&&!actor->removed()&&!actor->seated()&&item;
                    if(attached){
                        auto& scripts=item->firearms().definition().soundScripts;
                        attached=!scripts.empty()&&scripts.front()==v.performance;
                    }
                    if(!attached)inactive.emplace(v.owner,v.performance);
                }
                if(!captured.emplace(v.owner,v.recording).second)continue;
                const auto group=v.owner>>56;
                std::string kind;
                if(group==0x40){kind="local";++local;}
                else if(group==0xb1){kind="bot";++remote;}
                else if(group==0xa1){kind="ambient";++worldAudio;}
                else if(group==0xa2){kind="mechanical";++motion;}
                else if(group==0xb2){kind="moving";++transient;}
                else kind="scene";
                std::cout<<"HEARD "<<kind<<" "<<v.recording<<" "<<v.performance<<"\n";
            }
            for(auto it=detached.begin();it!=detached.end();)
                if(inactive.count(it->first))++it;else it=detached.erase(it);
            for(auto& id:inactive)longest=std::max(longest,++detached[id]);
            g->finish(1.f/30);
        }
        if(watching){
            w.weaponSound=oldSound;w.weaponEvent=oldEvent;
            std::cout<<"WATCH otherFire="<<otherFire<<" falseFire="<<falseFire<<" blasts="<<blasts<<std::endl;
            demand(!falseFire,"Non-local fire or blast triggered shot feedback");
        }
        std::cout<<"TRACKED voice_frames="<<tracked<<" max_detached_frames="<<longest<<std::endl;
        demand(longest<90,"Sustained orphan voice");
        audio->auditSources(std::cout);
        std::cout<<"SOUNDWORLD steps="<<steps<<" peak="<<peak<<" silent="<<silent<<" local="<<local<<" remote="<<remote
            <<" ambient="<<worldAudio<<" motion="<<motion<<" moving="<<transient<<" maxActive="<<maxActive<<" slots="<<slots
            <<" peakAlive="<<peakAlive<<" silentAfterFirst="<<afterStart<<std::endl;
        demand(peak>0&&silent<size_t(steps),"No sound during round");
        return 0;
    }
    if(target=="botposes"){
        demand(bool(g->bots),"Requires hosted AI");
        std::map<const SoldierPreview*,int> held;
        std::map<std::string,int> observations;
        std::set<std::string> photos;
        unsigned worst=0,total=0,stale=0,wrong=0;
        float greatest=-10;
        int count=std::getenv("OB42_STEPS")?std::atoi(std::getenv("OB42_STEPS")):3200;
        for(int i=0;i<count;++i){
            keys={};g->frame(1./30,keys);ui.update(1.f/30);
            for(auto& life:g->bots->soldierLives()){
                auto* a=life.actor;
                if(!life.body||!a||!life.owner||!life.owner->hand.inventory||a->dead()||a->removed()||a->seated()||a->pose()!=2){
                    held.erase(a);continue;
                }
                if(++held[a]<36)continue;
                auto& l=*a->lowerAnimation();auto& u=*a->upperAnimation();
                if(canonical(l.name()).rfind("lb_lie",0)!=0||canonical(l.name()).rfind("lb_lieto",0)==0)continue;
                auto& p=life.body->body.skeleton();
                auto hand=p.find("Bip01 R Hand"),left=p.find("Bip01 L Hand"),head=p.find("Bip01 Head");
                if(hand<0||head<0||left<0)continue;
                auto R=p.world.at(hand).columns[3].xyz,L=p.world.at(left).columns[3].xyz,H=p.world.at(head).columns[3].xyz;
                auto item=canonical(life.owner->hand.inventory->itemName());if(item.empty())continue;
                auto root=a->state().object.worldTransform();
                auto clip=u.activeClip()?u.activeClip()->path:"-";
                std::string label=item+" "+l.name()+" "+u.name()+" "+clip;
                auto& obs=observations[label];++obs;++total;
                const float high=std::max(R.y,L.y);
                if(high>greatest)greatest=high;
                if(std::getenv("OB42_BONE_TRACE")&&(high>-.32f||item=="fg42sniper"||item=="brenlmg")&&i%10==0){
                    SkeletalPose reference=p;
                    auto force=[&](const AnimationInstance& state){
                        if(auto selected=state.activeClip()){
                            auto path=canonical(selected->path);if(path.find(".baf")==std::string::npos)path+=".baf";
                            decodeBoneAnimation(g->assets.read(path)).apply(reference,state.phase,1.f,selected->loop);
                        }
                    };
                    force(l);force(u);
                    reference.clearAllIk();reference.resetDisabledBoneTree();
                    reference.transform(soldierBodySkeletonRoot(life.body->definition.characterHeight,life.body->body.movementTwist()));
                    int pelvis=p.find("Bip01 Pelvis");
                    auto hgt=[&](int idx){return p.world.at(idx).columns[3].y;};
                    auto rh=[&](int idx){return reference.world.at(idx).columns[3].y;};
                    auto& look=a->look();
                    std::cout<<"BONE "<<i<<" id="<<life.owner->player.id<<" "<<label<<" y="<<hgt(hand)<<"/"<<hgt(left)<<"/"<<hgt(head)<<"/"<<hgt(pelvis)
                        <<" ref="<<rh(hand)<<"/"<<rh(left)<<"/"<<rh(head)<<"/"<<rh(pelvis)
                        <<" ik="<<p.ikTargets.size()<<" disabled="<<p.disabledTree<<" blend="<<u.blend<<"/"<<l.blend
                        <<" angle="<<look.pitch<<"/"<<look.yaw<<" phase="<<u.phase<<"/"<<l.phase<<std::endl;
                }
                if(high>-.05f)++worst;
                if(!p.ikTargets.empty())++stale;
                if(u.name().rfind("Ub_StandAim",0)==0||u.name().rfind("Ub_Fire",0)==0||u.name().rfind("Ub_Idle",0)==0)++wrong;
                const auto* focus=std::getenv("OB42_POSE_FILTER");
                const bool shot=focus?item==focus:(high>-.05f||canonical(u.name()).find("lie")==std::string::npos||item.find("sniper")!=std::string::npos);
                if(shot&&photos.size()<10&&photos.emplace(label).second){
                    std::cout<<"OBS "<<i<<" "<<label<<" heights="<<R.y<<"/"<<L.y<<"/"<<H.y<<" pitch="<<a->look().pitch<<" overlay="<<(a->overlayAnimation()?a->overlayAnimation()->name():"-")<<" photo="<<photos.size()<<std::endl;
                    auto eye=originalTransformPoint(root,V3{2.7f,.21f,.15f});
                    auto saved=g->camera;
                    g->camera=originalRigidInverse(viewMatrix(eye,originalTransformPoint(root,V3{0,-.32f,0})));
                    photo("bot"+std::to_string(photos.size()));g->camera=saved;
                }
            }
            if(i%60==0)draw();
            g->finish(1.f/30);
        }
        for(auto& [label,n]:observations)std::cout<<"PRONE "<<n<<" "<<label<<"\n";
        std::cout<<"BOTS total="<<total<<" high="<<worst<<" max="<<greatest<<" stale="<<stale<<" wrong="<<wrong<<std::endl;
        return 0;
    }
    if(target=="isolated"||target=="destruction"){
        demand(bool(g->particles)&&bool(w.weaponEvent),"Missing effect path");
        AnimationRandomStream stream{17};
        GameplaySoundScene mixer(std::move(g->soundBank),[&]{return stream.next();});
        size_t calls=0,rejected=0;
        std::string last;
        w.weaponSound=[&](const GameplaySoundEvent& s){
            if(!s.stop){++calls;last=s.performance;}
            if(mixer.definition().performances.count(canonical(s.performance)))mixer.event(s);
        };
        auto listener=g->camera;
        auto mix=[&]{
            float peak=0;
            for(unsigned k=0;k<12;++k){
                float pcm[3200]{};mixer.update(1.f/30,listener);mixer.mix(pcm,1600,48000);
                for(auto x:pcm){demand(std::isfinite(x),"Invalid PCM");peak=std::max(peak,std::abs(x));}
            }
            return peak;
        };
        if(target=="isolated"){
            if(auto fixture=std::getenv("OB42_MALFORMED")){
                g->assets.mount(fixture);
                std::vector<std::string> roots{"ob42_test_parent"};
                auto catalog=ParticleEffects::load(g->assets,g->vehicles,roots);
                GameplaySoundBank bank;
                auto sounds=VehicleEffectSounds::load(g->assets,g->vehicles,bank,{},roots);
                ParticleScene test(catalog,g->effects);
                unsigned errors=0;
                test.onVisualError([&](const auto&,const auto&){++errors;});
                auto pose=listener;pose.columns[3].xyz+=pose.columns[2].xyz*12.f;
                size_t visible=0;
                for(int n=0;n<3;++n){
                    test.start(100+n,roots[0],pose);
                    for(int k=0;k<10;++k){test.update(1.f/30,-14.73f);visible+=test.sprites(listener).size();}
                }
                std::cout<<"RESOURCE errors="<<errors<<" visible="<<visible<<" sounds="<<sounds.effect(roots[0]).size()<<std::endl;
                demand(errors&&visible&&!sounds.effect(roots[0]).empty(),"Malformed sibling suppressed a valid resource");
            }
            auto* original=g->particles.get();
            original->onVisualError([&](const auto& n,const auto& why){
                ++rejected;std::cout<<"ISOLATED "<<n<<" "<<why<<std::endl;
            });
            auto point=listener.columns[3].xyz+listener.columns[2].xyz*9.f;
            for(unsigned run=0;run<5;run++){
                VehicleWeaponEvent event;event.kind=VehicleWeaponEvent::Kind::Impact;
                event.owner=53;event.effect="e_explgranade";event.speed=50;event.angle=1;
                const V3 normals[]={{0,0,1},{0,0,-1},{0,0,0},{0,1,0},{0,1.e-7f,1}};
                event.world=collisionEffectTransform(point,normals[run]);
                auto* axes=event.world.columns;
                float volume=simd_dot(axes[0].xyz,simd_cross(axes[1].xyz,axes[2].xyz));
                demand(std::abs(volume-1)<.0001f,"Collapsed contact transform");
                if(run==1){
                    // Deliberately bad imported transform beside a valid event.
                    auto bad=event.world;
                    for(int i=0;i<3;++i)bad.columns[i].xyz=V3{};
                    original->start(88888,event.effect,bad);
                }
                calls=0;mixer.reset();w.weaponEvent(event);
                size_t visible=0;
                for(int k=0;k<65;++k){
                    w.effectsUpdated(1.f/30);w.effectsIntegrated(1.f/30);
                    demand(original==g->particles.get(),"Particle scene replaced");
                    auto sprites=original->sprites(listener);
                    if(k<12)for(auto& s:sprites)if(simd_length(s.center-point)<8)++visible;
                }
                auto peak=mix();
                std::cout<<"REPEAT "<<run<<" calls="<<calls<<" peak="<<peak<<" sprites="<<visible<<std::endl;
                demand(calls&&peak>1.e-6f&&visible,"Lost repeated audiovisual event");
            }
            demand(rejected>0,"Bad transform did not exercise isolation");
            auto scene=std::move(g->particles);
            calls=0;mixer.reset();VehicleWeaponEvent sound;
            sound.kind=VehicleWeaponEvent::Kind::Impact;sound.effect="e_explgranade";
            sound.world=collisionEffectTransform(point,V3{0,1,0});sound.angle=1;sound.speed=50;
            w.weaponEvent(sound);auto peak=mix();g->particles=std::move(scene);
            demand(calls&&peak>1.e-6f,"Audio depended on visual availability");
            g->particles->onVisualError({});w.weaponSound={};
            std::cout<<"ISOLATION_OK rejected="<<rejected<<" audio_only="<<peak<<std::endl;return 0;
        }
        int checked=0,silent=0;
        for(size_t j=0;j<w.modelCount();++j){
            auto& body=w.dynamics(j);
            for(auto& [n,a]:body.armor){
                if(!a.parameters.enabled||a.removed||a.destroyed||!a.updateEffects||
                   !(a.parameters.explosionDamage>.001f&&a.parameters.explosionRadius>0))continue;
                ++checked;
                auto hp=a.hitpoints;listener=matrix_identity_float4x4;
                listener.columns[3].xyz=body.graph.nodes.at(n)->object.worldPosition()-V3{0,0,4};
                for(unsigned cycle=0;cycle<2;++cycle){
                    a.destroyed=false;a.hitpoints=hp;a.updateEffects();
                    mixer.reset();calls=0;last.clear();a.hitpoints=0;a.destroyed=true;
                    a.updateEffects();auto first=calls;a.updateEffects();
                    demand(first==calls,"Duplicate destruction cue in one life");
                    auto peak=mix();bool ok=calls&&peak>1e-6f;if(!ok)++silent;
                    std::cout<<"TERMINAL "<<j<<" "<<body.graph.model.name<<" "<<n<<" cycle="<<cycle<<" cues="<<calls
                        <<" peak="<<peak<<" clip="<<last<<" "<<(ok?"ok":"silent")<<std::endl;
                }
                a.destroyed=false;a.hitpoints=hp;a.updateEffects();
            }
        }
        w.weaponSound={};
        std::cout<<"DESTRUCTION checked="<<checked<<" silent="<<silent<<std::endl;
        demand(!silent,"Silent destruction audio");return 0;
    }
    if(target=="layers"){
        std::set<std::string> names;
        for(const auto& [name,p]:g->weapons.projectiles){
            for(int material:{p.material,p.secondaryMaterial})
                for(const auto& s:g->effectSounds.collisionTemplateNames(material))names.insert(s);
            if(!p.endEffect.empty())names.insert(p.endEffect);
        }
        for(auto& name:g->vehicles.vehicleEffectResources)names.insert(name);
        for(auto& name:g->vehicles.spawnerEffectResources)names.insert(name);
        std::cout<<"GRAPH "<<names.size()<<std::endl;
        names.insert("e_wdirtwheel");names.insert("e_wdirtpanz");
        auto pose=g->camera;pose.columns[3].xyz+=pose.columns[2].xyz*12.f;
        unsigned failed=0,emitted=0,muted=0,played=0;
        AnimationRandomStream stream{17};
        GameplaySoundScene mixer(std::move(g->soundBank),[&]{return stream.next();});
        uint64_t owner=12345;
        for(const auto& issue:mixer.definition().issues)std::cout<<"BANK "<<issue<<"\n";
        for(const auto& name:names){
            if(name.empty())continue;
            unsigned runs=0,sounding=0,voiced=0;
            auto& sounds=g->effectSounds.effect(name);
            for(unsigned n=0;n<3;n++){
                ++owner;
                ParticleScene scene(g->particleData,g->effects);
                scene.setWaterLevel(g->terrain.waterLevel);w.configureParticleObjects(scene);
                try{
                    if(std::getenv("OB42_NORMALS")){
                        V3 normal=n==0?V3{0,0,1}:n==1?V3{0,0,-1}:V3{0,0,0};
                        pose=collisionEffectTransform(pose.columns[3].xyz,normal);
                    }
                    scene.start(owner,name,pose,{12,0,0},.85f);
                    unsigned peak=0;
                    for(int i=0;i<40;++i){
                        scene.update(1.f/30,-14.73f);
                        scene.integrateObjects(1.f/30,-14.73f);
                        auto sprites=scene.sprites(g->camera);
                        peak=std::max<unsigned>(peak,sprites.size()+scene.meshes().size());
                    }
                    if(peak)++runs;
                }catch(const std::exception& e){std::cout<<"PARTICLE_ERROR "<<name<<" "<<e.what()<<std::endl;++failed;}
                if(!sounds.empty()){
                    ++voiced;
                    for(auto& sound:sounds){
                        GameplaySoundEvent s;s.owner=owner;s.performance=sound.performance;s.pose=pose*sound.relative;
                        s.position=s.pose->columns[3].xyz;s.controls.engine=70;s.controls.speed=s.controls.external1=1;
                        if(mixer.definition().performances.count(canonical(s.performance)))mixer.event(s);
                    }
                    float peak=0;
                    for(int frame=0;frame<12;++frame){
                        float out[3200]{};mixer.update(1.f/30,g->camera);mixer.mix(out,1600,48000);
                        for(auto sample:out)peak=std::max(peak,std::abs(sample));
                    }
                    if(peak>1e-6f)++sounding;
                    mixer.remove(owner);
                }
            }
            if(voiced){played+=sounding;muted+=voiced-sounding;}
            emitted+=runs;
            std::cout<<"LAYER "<<name<<" pictures="<<runs<<"/3 audio="<<sounding<<"/"<<voiced<<std::endl;
        }
        w.configureParticleObjects(*g->particles);
        std::cout<<"LAYERS "<<names.size()<<" visible="<<emitted<<" audible="<<played<<" silent="<<muted<<" failed="<<failed<<std::endl;
        demand(!failed,"Particle setup or step failed");return 0;
    }
    #include "attachment_test.inc"
    #include "hand_trace_test.inc"
    if(target=="slots"){
        auto* inv=w.soldierInventory();auto* menu=w.soldierWeaponSelection();
        demand(inv&&menu&&inv->selectedItem(),"Missing live infantry items");
        const auto* only=std::getenv("OB42_FIRE_SLOT");
        unsigned confirmed=0;
        for(const auto& [slot,item]:inv->items()){
            if(slot<1||slot>8||(only&&slot!=std::stoi(only)))continue;
            std::cout<<"SLOT "<<slot<<" "<<item->definition().name<<" count="<<menu->count<<std::endl;
            demand(slot<=menu->count,"Item beyond authored strip");
            const auto oldSerial=item->firearms().fireSerial();
            for(int n=0;n<=menu->count&&(!menu->visible||menu->directSelection||menu->selected!=slot);++n)
                tick(Controls::Next);
            demand(menu->visible&&!menu->directSelection&&menu->selected==slot,"Could not browse to item");
            draw();
            tick(Controls::Fire);
            demand(w.soldierInventory()==inv&&inv->selectedIndex()==slot,"Item not equipped");
            demand(item->firearms().fireSerial()==oldSerial,"Selection fired a shot");
            for(int n=0;n<32;++n)tick();
            draw();
            ++confirmed;
        }
        demand(confirmed>0,"No numbered items checked");
        std::cout<<"PASS slots "<<confirmed<<" "<<inv->kit()->name<<std::endl;return 0;
    }
    if(target=="stance"||target=="chain"||target=="poseaudit"){
        auto name=[&](){auto inv=w.soldierInventory();return inv?canonical(inv->itemName()):std::string();};
        auto* expected=std::getenv("OB42_ITEM");
        auto* inv=w.soldierInventory();auto* menu=w.soldierWeaponSelection();
        demand(inv&&menu,"No live kit");
        int index=0;
        for(const auto& [slot,hand]:inv->items()){
            std::cout<<"ITEM "<<slot<<" "<<hand->definition().name<<std::endl;
            if(expected&&canonical(hand->definition().name)==expected)index=slot;
        }
        if(expected&&name()!=expected&&index>0){
            for(int i=0;i<=menu->count&&(menu->directSelection||!menu->visible||menu->selected!=index);++i)tick(Controls::Next);
            demand(menu->visible&&!menu->directSelection&&menu->selected==index,"Could not highlight item");
            tick(Controls::Fire);
            for(int f=0;f<75;++f)tick();
        }
        std::cout<<"ACTIVE "<<name()<<std::endl;
        demand(!expected||name()==expected,"Requested held item unavailable");
        auto& player=*g->soldier;
        if(target=="poseaudit"){
            auto& a=g->animations;
            for(const auto* list:{&a.missingClips,&a.unresolvedReferences,&a.omittedCopies,&a.diagnostics})
                for(auto& s:*list)if(canonical(s).find("sniper")!=std::string::npos||
                    canonical(s).find("springfield")!=std::string::npos)std::cout<<"ASM "<<s<<"\n";
            for(int view=0;view<2;view++){
                std::string prev;
                for(int frame=0;frame<1300;frame++){
                    int pressed=(frame==300||frame==890)?Controls::Prone:
                        (frame==125||frame==185||frame==530||frame==594)?Controls::Alt:
                        (frame==730||frame==1090)?Controls::Fire:0;
                    if(view==0)tick(pressed);
                    else{
                        keys={};keys.pressed=pressed;
                        player.setFirstPersonAnimation(false);
                        w.update(1./30,player,[&](bool){return keys.sample(w);});
                        auto root=player.state().object.worldTransform();
                        auto eye=originalTransformPoint(root,V3{2.f,.32f,.35f});
                        g->camera=originalRigidInverse(viewMatrix(eye,originalTransformPoint(root,V3{0,-.19f,.2f})));
                        g->finish(1.f/30);
                    }
                    auto& u=*player.upperAnimation();auto& l=*player.lowerAnimation();
                    auto scene=l.name()+"/"+u.name()+" "+(u.activeClip()?u.activeClip()->path:"-");
                    if(prev!=scene)std::cout<<"ANIM "<<view<<" t="<<frame<<" flags="<<player.pose()<<" "<<scene<<"\n";
                    prev=scene;
                    if(view&&std::getenv("OB42_TRANSITION")&&(frame==3||frame==208||frame==894||frame==910||frame==938||frame==953))
                        photo("rise"+std::to_string(frame));
                    if(std::getenv("OB42_CAPTURE")&&(frame==80||frame==270||frame==430||frame==700||frame==870||frame==1070||frame==1299))
                        photo(std::string(view?"body":"hands")+std::to_string(frame));
                    if(frame%75==0)draw();
                }
            }
            std::cout<<"AUDITED "<<name()<<std::endl;return 0;
        }
        if(target=="stance"){
            for(int view=0;view<2;view++){
                for(int frame=0;frame<240;frame++){
                    int press=(frame==92||frame==190)?Controls::Prone:0;
                    if(view==0)tick(press);
                    else{
                        keys={};keys.pressed=press;
                        player.setFirstPersonAnimation(false);
                        w.update(1./30,player,[&](bool){return keys.sample(w);});
                        auto root=player.state().object.worldTransform();
                        auto eye=originalTransformPoint(root,V3{2.4f,.38f,.62f});
                        g->camera=originalRigidInverse(viewMatrix(eye,originalTransformPoint(root,V3{0,-.19f,.2f})));
                        g->finish(1.f/30);
                    }
                    if(frame==88||frame==178||frame==238){
                        auto& u=*player.upperAnimation();
                        std::cout<<"POSE view="<<view<<" stance="<<player.pose()<<" lower="<<player.lowerAnimation()->name()
                            <<" upper="<<u.name()<<" clip="<<(u.activeClip()?u.activeClip()->path:"-")<<" item="<<name()<<std::endl;
                        photo(std::string(view?"body":"hands")+std::to_string(frame));
                        std::cout<<"VISUAL_PASS view="<<view<<" step="<<frame<<" attachments="<<render.attachmentDraws[view]<<std::endl;
                        if(std::getenv("OB42_EXPECT_ATTACHMENT"))demand(render.attachmentDraws[view]>0,"Missing held visual");
                    }
                }
            }
            std::cout<<"STANCE_OK "<<name()<<std::endl;return 0;
        }
        int frame=0,events=0,fxSounds=0;
        auto prior=w.weaponEvent;
        w.weaponSound=[&](const GameplaySoundEvent& sound){
            if(!sound.stop&&sound.owner>=(uint64_t(3)<<60)){
                ++fxSounds;
                std::cout<<"SOUND "<<frame<<" "<<sound.performance<<" id="<<sound.owner<<std::endl;
            }
        };
        w.weaponEvent=[&](const VehicleWeaponEvent& e){
            using K=VehicleWeaponEvent::Kind;
            auto before=g->serial;
            if(prior)prior(e);
            if(e.kind==K::Impact||e.kind==K::EndEffect||e.kind==K::ProjectileStart||e.kind==K::ProjectileStop){
                auto effect=e.effect;
                if((e.kind==K::Impact&&effect.empty())||(e.kind==K::EndEffect&&(e.materialEffect||e.attackerMaterial!=UINT32_MAX)))
                    effect=g->effectSounds.collisionTemplate(e.attackerMaterial,e.targetMaterial,e.effectSelectionAngle);
                auto xyz=[](V3 a){std::cout<<a.x<<","<<a.y<<","<<a.z<<" ";};
                if(e.kind==K::Impact){std::cout<<"AXES ";for(unsigned i=0;i<3;++i)xyz(e.world.columns[i].xyz);std::cout<<std::endl;}
                std::cout<<"EVENT "<<frame<<" kind="<<int(e.kind)<<" effect="<<effect<<" material="<<e.attackerMaterial<<"/"<<e.targetMaterial
                    <<" dispatched="<<(g->serial-before)<<" possible="<<g->effectSounds.effect(effect).size()<<std::endl;++events;
            }
        };
        for(frame=1;frame<=550;++frame){
            if(frame==53&&std::getenv("OB42_FX_INSERT")){
                auto effect=std::getenv("OB42_FX_INSERT");
                auto pose=g->camera;pose.columns[3].xyz+=pose.columns[2].xyz*10.f;
                g->particles->start(888888,effect,pose,{10,0,0});
                std::cout<<"INSERT "<<effect<<" pending="<<g->particles->hasSource(888888)<<std::endl;
            }
            const int phase=frame%70;
            tick(phase==1?Controls::Fire:0,phase>=1&&phase<6?Controls::Fire:0);
            if(frame%4==0)draw();
            if(!g->particles){std::cout<<"LOST_SCENE frame="<<frame<<std::endl;if(!std::getenv("OB42_CONTINUE"))break;}
            if(g->particles&&frame%35==0)std::cout<<"SCENE "<<frame<<" impacts="<<w.projectileImpacts()<<" particles="<<g->particles->activeParticles()
                <<" sources="<<g->particles->activeEmitters()<<" objects="<<g->particles->activeObjects()<<std::endl;
        }
        w.weaponSound={};w.weaponEvent=prior;
        std::cout<<"SUMMARY "<<name()<<" events="<<events<<" fxSounds="<<fxSounds<<std::endl;
        demand(bool(g->particles),"Global scene lost");
        return 0;
    }
    if(target=="names"){
        demand(g->bots!=nullptr,"Needs single player");
        for(int team=1;team<=2;++team){
            bool confirmed=false;
            for(size_t i=0;i<g->bots->botCount()&&!confirmed;++i){
                auto& b=g->bots->bot(i);auto* actor=b.soldier();
                if(b.player.team!=team||!b.player.alive||!actor||actor->seated())continue;
                V3 point=actor->state().object.worldPosition();
                point+=(actor->cameraObjectWorld().columns[3].xyz-point)*.55f;
                for(int side:{1,-1}){
                    V3 eye=point+V3{float(side)*4,1.15f,-6};
                    g->camera=originalRigidInverse(viewMatrix(eye,point));
                    for(int n=0;n<3;++n){ui.update(1.f/30);ui.paint(paint);}
                    auto st=ui.field.tags.players.find(b.player.id);
                    if(st==ui.field.tags.players.end()||st->second.hold<=0||ui.field.lastAimed!=b.player.id)continue;
                    confirmed=ui.field.tagCount>0;
                    std::cout<<"TAG team="<<team<<" aimed="<<ui.field.lastAimed<<" bot="<<b.player.id<<" count="<<ui.field.tagCount<<" name="<<g->bots->botName(i)<<std::endl;
                    photo("team"+std::to_string(team));break;
                }
            }
            demand(confirmed,"No targeted name tag for team");
        }
        ui.responses.begin(ui.field.lastAimed);
        demand(ui.responses.wheel.open,"No radio wheel");
        photo("radio");
        ui.responses.pointer({400,185},true);
        demand(!ui.responses.wheel.open&&ui.responses.radio.messageCount()>0,"Radio selection failed");
        tick();photo("message");
        std::cout<<"RADIO count="<<ui.responses.radio.messageCount()<<" shown="<<ui.feed.radioMessages().size()<<std::endl;
        std::cout<<"HUD_OK names"<<std::endl;return 0;
    }
    if(target=="trackfleet"){
        for(int f=0;f<3;++f)tick();
        size_t count=0,total=0;
        for(size_t i=0;i<w.modelCount();++i){
            if(w.modelRemoved(i)||g->rigs.at(i).tracks.empty())continue;
            const auto& model=w.modelDefinition(i);
            for(const auto& [node,belt]:g->rigs.at(i).tracks){
                const auto& def=model.nodes.at(node);
                const auto& base=g->vehicles.meshes.at(def.mesh);
                demand(belt&&belt->matchedVertices&&belt->visualUpdates,"Inactive track");
                demand(belt->mesh.parts.size()==base.parts.size(),"Lost track part");
                float horizontal=0,height=0;
                for(size_t p=0;p<base.parts.size();++p){
                    auto& before=base.parts[p].vertices;
                    auto& now=belt->mesh.parts[p].vertices;
                    demand(before.size()==now.size(),"Lost track vertex");
                    for(size_t v=0;v<now.size();++v){
                        auto delta=now[v].position-before[v].position;
                        demand(simd::all(simd::isfinite(delta)),"Invalid track position");
                        horizontal=std::max(horizontal,std::hypot(float(delta.x),float(delta.z)));
                        height=std::max(height,std::abs(float(delta.y)));
                    }
                }
                std::cout<<"FLEET model="<<model.name<<" node="<<def.name<<" matched="<<belt->matchedVertices
                         <<" unbound="<<belt->unmatchedVertices<<" horizontal="<<horizontal<<" travel="<<height<<std::endl;
                ++total;
            }
            ++count;
        }
        std::cout<<"TRACKFLEET instances="<<count<<" tracks="<<total<<std::endl;return 0;
    }
    size_t id=0;
    for(;id<w.modelCount();++id)if(!w.modelRemoved(id)&&w.modelDefinition(id).name==target)break;
    if(id==w.modelCount())for(size_t j=0;j<w.modelCount();++j)std::cout<<"INSTANCE "<<w.modelDefinition(j).name<<"\n";
    demand(id<w.modelCount(),"Requested model missing");
    #include "buoyancy_test.inc"
    if(auto expected=std::getenv("OB42_ATTACHED_SOUND")){
        auto audio=std::make_shared<Audio>(*g);audio->open(false);
        const auto range=std::getenv("OB42_SOUND_RANGE");
        const auto distance=range?std::stof(range):30.f;
        unsigned active=0;float peak=0;
        for(int i=0;i<90;++i){
            keys={};g->frame(1./30,keys);
            g->camera=w.modelWorld(id,0);g->camera.columns[3].z-=distance;
            audio->update(1.f/30);
            bool heard=false;
            for(auto& voice:audio->checkVoices())if(voice.performance==expected&&voice.loop){
                heard=true;
                if(i==45)std::cout<<"ATTACHED_SOURCE "<<voice.owner<<" "<<voice.performance<<" "<<voice.recording
                    <<" "<<voice.patch<<" "<<voice.cursor<<std::endl;
            }
            if(heard)++active;
            float pcm[3200]{};audio->checkBlock(pcm,1600,48000);
            for(auto x:pcm){demand(std::isfinite(x),"Invalid vehicle PCM");peak=std::max(peak,std::abs(x));}
            g->finish(1.f/30);
        }
        std::cout<<"ATTACHED_SOUND "<<target<<" frames="<<active<<" peak="<<peak<<std::endl;
        demand(active&&peak>0,"Vehicle has no audible attached source");
        return 0;
    }
    auto& graph=w.dynamics(id).graph;auto entry=testEntryDoor(graph);
    demand(bool(entry),"Missing seat entry");
    if(const auto* cue=std::getenv("OB42_CONTROL_CUE")){
        auto audio=std::make_shared<Audio>(*g);audio->open(false);
        unsigned starts=0,heard=0;bool prior=false;
        auto listen=[&](int input=0){
            tick(input);audio->update(1.f/30);
            bool active=false;
            for(auto& v:audio->checkVoices())if(v.recording.find(cue)!=std::string::npos){
                demand(w.drivenModel()==id,"Control sound outside its occupied station");
                if(!prior&&!active)std::cout<<"CUE "<<w.frames()<<" "<<v.performance<<" "<<v.recording<<std::endl;
                active=true;
                heard+=std::max(std::abs(v.left),std::abs(v.right))>0;
            }
            if(active&&!prior)++starts;
            prior=active;
            float pcm[3200]{};audio->checkBlock(pcm,1600,48000);
            for(float v:pcm)demand(std::isfinite(v),"Nonfinite station audio");
        };
        for(int turn=1;turn<=2;++turn){
            auto pose=g->soldier->state().object.worldTransform();
            pose.columns[3].xyz=graph.nodes[*entry]->object.worldPosition();
            g->soldier->relocateLiving(pose);
            for(int n=0;n<5;++n)listen();
            for(int n=0;n<3&&!w.driving();++n){
                listen(Controls::Use);
                for(int j=0;j<5;++j)listen();
            }
            demand(w.drivenModel()==id,"Could not enter station for sound test");
            for(int n=0;n<65;++n){
                if(n==5)w.selectCamera(VehicleCameraCommand::Chase);
                if(n==13)w.selectCamera(VehicleCameraCommand::Cockpit);
                listen();
            }
            demand(starts==unsigned(turn)&&heard>0,"Station cue missing or repeated");
            listen(Controls::Use);
            for(int n=0;n<35;++n)listen();
            demand(!w.driving(),"Could not leave station for sound test");
        }
        std::cout<<"PASS station "<<target<<" starts="<<starts<<" heard="<<heard<<std::endl;return 0;
    }
    for(int a=0;a<4&&!w.driving();++a){
        auto pose=g->soldier->state().object.worldTransform();pose.columns[3].xyz=graph.nodes[*entry]->object.worldPosition();
        g->soldier->relocateLiving(pose);tick(Controls::Use);for(int n=0;n<15;++n)tick();
    }
    demand(w.drivenModel()==id,"Entry failed");
    std::cout<<"HUD "<<target<<" profile="<<touchProfile(w)<<" crew="<<ui.field.seats.size()<<std::endl;
    for(auto& seat:ui.field.seats)std::cout<<"SEAT "<<seat.id<<" occ="<<seat.occupied<<" local="<<seat.localPlayer<<" xy="<<seat.x<<"/"<<seat.y<<std::endl;
    demand(!ui.field.seats.empty()&&std::any_of(ui.field.seats.begin(),ui.field.seats.end(),[](const auto& s){return s.occupied&&s.localPlayer;}),"No local seat indicator");
    if(auto debris=std::getenv("OB42_RADAR_CONTACT")){
        // A live collision root from an emitter must be sensed on the first
        // HUD paint, then lose its ID when its own scripted life ends.
        const auto definition=EmittedObjectDefinition::load(g->vehicles.emittedObjects.at(canonical(debris)),g->particleData.meshes);
        auto objects=g->particles->emittedObjectWorld().lock();
        demand(objects&&definition.collision&&definition.destroyed,"Expected timed collidable debris");
        ObjectNode* sensor=nullptr;
        for(size_t seat=0;seat<ui.field.seats.size()&&w.drivenModel()==id;++seat){
            if(auto control=w.occupiedControlNode();control&&vehicleRadarInput(w).enabled)
                sensor=vehicleSeatSonar(graph.nodes.at(*control)->object,graph.context);
            if(sensor)break;
            const int next=w.nextSeatNumber(1);
            if(!next)break;
            keys={};keys.seatRequest=next;
            g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
            for(int n=0;n<4;++n)tick();
        }
        demand(sensor,"No available radar station");
        const auto settings=VehicleSonar::load(graph.model.nodes.at(graph.index(*sensor)));
        const float offset=std::min(24.f,settings.radius*.3f);
        const V3 point=sensor->worldPosition()+V3{offset,settings.radarMode?offset:-offset,offset};
        objects->spawn(definition,placementTransform(point,V3{}),V3{},V3{});
        const auto radar=vehicleRadarInput(w);
        const auto hit=std::find_if(radar.sensed.begin(),radar.sensed.end(),[&](const auto& contact){
            return simd_length_squared(contact.position-point)<.0001f;
        });
        demand(hit!=radar.sensed.end()&&radar.registeredPosition(hit->id),"Live radar contact missing");
        draw();
        for(int n=0;n<int(std::ceil(definition.lifetime*30))+5;++n)tick();
        demand(!radar.registeredPosition(hit->id),"Expired radar contact retained its world ID");
        draw();
        std::cout<<"RADAR_OK "<<definition.name<<" id="<<hit->id<<" contacts="<<radar.sensed.size()
            <<" seat="<<w.seatNumber().value_or(0)<<" upward="<<settings.radarMode<<std::endl;
        return 0;
    }
    if(std::getenv("OB42_TILT_ONLY")){checkGyro(w,4);std::cout<<"TILT_OK "<<target<<std::endl;return 0;}
    if(std::getenv("OB42_INSPECT_SEATS")){
        std::cout<<"CABIN_ENTRY "<<target<<" "<<*w.seatNumber()<<" door="<<*entry<<std::endl;
        auto take=[&](const char* phase){
            auto n=w.occupiedControlNode();
            demand(n.has_value(),"No active seat owner");
            std::cout<<"CABIN "<<target<<" "<<*w.seatNumber()<<" "<<graph.model.nodes[*n].name<<" "<<phase
                     <<" mode="<<int(w.vehicleCameraMode())<<" outside="<<w.usesOutsideHud()<<" fov="<<g->vehicleFov
                     <<" lift="<<hasVerticalControls(w)<<std::endl;
            photo(std::string(phase)+std::to_string(*w.seatNumber()));
            if(w.firstPersonVehicleCamera()){
                for(size_t j=0;j<graph.model.nodes.size();++j){
                    const auto& shell=graph.model.nodes[j];
                    if(!shell.seatedAlternative||shell.parent<0||graph.modelIndex.controlOwner(j)!=n)continue;
                    auto local=w.vehicleEyeSpace(shell.parent,matrix_identity_float4x4).columns[3].xyz;
                    auto delta=graph.nodes.at(shell.parent)->object.worldPosition()-g->camera.columns[3].xyz;
                    std::cout<<"CABIN_LOD "<<phase<<" "<<*w.seatNumber()<<" "<<graph.model.nodes[shell.parent].name
                             <<" local="<<local.x<<"/"<<local.y<<"/"<<local.z
                             <<" distance2="<<simd_length_squared(local)<<" view2="<<simd_length_squared(delta)
                             <<" limit="<<shell.seatedDistanceLimit<<" selected="<<w.vehicleInteriorSelected(j,g->vehicleFov)
                             <<" panels="<<render.panelDraws<<" parts="<<render.vehiclePartsDrawn(id)<<std::endl;
                }
            }
        };
        std::set<int> seen;
        for(int i=1;i<=9&&w.driving();++i){
            keys={};keys.seatRequest=i;g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);for(int n=0;n<4;++n)tick();
            if(!w.driving()||!seen.insert(*w.seatNumber()).second)continue;
            take("seat");
            for(int n=0;n<25;++n)tick(0,Controls::FreeLook);
            take("held");
            if(std::getenv("OB42_SIGHT_FIRE")){
                const auto before=w.weaponShots();
                for(int n=0;n<5;++n)tick(n?0:Controls::Fire,Controls::FreeLook|Controls::Fire);
                take("shot");
                std::cout<<"SIGHT_FIRE "<<*w.seatNumber()<<" rounds="<<w.weaponShots()-before<<std::endl;
            }
            for(int n=0;n<10;++n)tick();
            take("release");
            w.selectCamera(VehicleCameraCommand::Cycle);tick();
            take("cycle");
            for(int n=0;n<18;++n)tick();
            take("settle");
            if(std::getenv("OB42_SIGHT_CYCLE")){
                w.selectCamera(VehicleCameraCommand::Chase);
                for(int n=0;n<8;++n)tick();
                take("external");
            }
            w.selectCamera(VehicleCameraCommand::Cockpit);
            if(w.usesOutsideHud())w.toggleOutsideHud();
            tick();
            take("return");
        }
        std::cout<<"CABINS_OK "<<target<<" "<<seen.size()<<std::endl;return 0;
    }
    #include "seat_transition_test.inc"
    #include "visual_test.inc"
    #include "flight_test.inc"
    if(std::getenv("OB42_FEEDBACK")||std::getenv("OB42_GUN_SOUND")){
        if(const auto* request=std::getenv("OB42_FEEDBACK_SEAT")){
            const int number=std::stoi(request);
            keys={};keys.seatRequest=number;g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
            for(int n=0;n<5;++n)tick();
            demand(w.drivenModel()==id&&w.seatNumber()==number,"Requested feedback station was not entered");
            std::cout<<"FEEDBACK_SEAT "<<number<<std::endl;
        }
        if(std::getenv("OB42_GUN_SOUND"))checkWeaponPlayback(*g);
        else checkFeedbackRound(*g);
        return 0;
    }
    photo("seat");
    if(auto mode=std::getenv("OB42_AUDIO_RENDER")){
        const unsigned rate=std::getenv("OB42_AUDIO_RATE")?std::stoul(std::getenv("OB42_AUDIO_RATE")):48000u;
        const int hz=std::getenv("OB42_AUDIO_HZ")?std::stoi(std::getenv("OB42_AUDIO_HZ")):60;
        const int duration=std::getenv("OB42_AUDIO_SEC")?std::stoi(std::getenv("OB42_AUDIO_SEC")):18;
        demand(hz>1&&hz<=240&&duration>0&&rate>=8000&&rate<=192000,"Invalid audio test rate");
        auto audio=std::make_shared<Audio>(*g);audio->open(false);
        std::vector<float> block(2*(rate/hz+1));
        std::ofstream buffer(std::string(argv[1])+"/flight.f32",std::ios::binary);
        std::ofstream log(std::string(argv[1])+"/voices.txt");
        float peak=0,highest=0,fastest=0;unsigned steps=0,silent=0;
        const auto base=w.modelWorld(id,0).columns[3].y;
        const auto offset=std::getenv("OB42_PITCH")?std::stof(std::getenv("OB42_PITCH")):0.f;
        const bool stress=std::getenv("OB42_AUDIO_CONTENTION")!=nullptr;
        const bool chase=std::getenv("OB42_AUDIO_CHASE")!=nullptr;
        const auto from=std::getenv("OB42_LIFT_AT")?std::stof(std::getenv("OB42_LIFT_AT")):8.7f;
        unsigned blocked=0,blockedSilent=0;
        for(int frame=0;frame<hz*duration&&w.driving();++frame){
            keys={};const float t=float(frame)/hz;
            keys.forward=t<1?0:1;
            if(t>=from&&t<from+4.5f)keys.dy=offset;
            if(std::getenv("OB42_MOTION_AUDIO")){
                if(t>=2&&t<5)keys.dx=7;
                if(t>=6&&t<9)keys.dx=-7;
                if(t>=10&&t<13)keys.dy=2;
                if(t>=13)keys.forward=0;
            }
            if(std::getenv("OB42_GEAR_AUDIO")&&(frame==hz*3||frame==hz*7||frame==hz*11))w.togglePilotLandingGear();
            if(chase&&frame==hz*4)w.selectCamera(VehicleCameraCommand::Chase);
            double dt=1./hz;
            g->frame(dt,keys);audio->update(float(dt));
            auto center=w.modelWorld(id,0).columns[3].xyz;
            auto speed=simd_length(w.dynamics(id).body.linear.velocity);
            highest=std::max(highest,center.y-base);fastest=std::max(fastest,speed);
            log<<"T "<<frame<<" "<<w.frames()<<" "<<center.y-base<<" "<<speed<<" "<<g->camera.columns[2].y<<"\n";
            audio->checkEngines(log,id,frame);
            for(auto& v:audio->checkVoices()){
                log<<"V "<<frame<<" "<<v.instance<<" "<<v.layer<<" "<<v.owner<<" "<<v.left<<" "<<v.right<<" "<<v.pitch<<" "<<v.cursor<<" "<<v.loop<<" "<<v.recording<<" "<<v.performance<<"\n";
            }
            const int frames=(int64_t(frame+1)*rate/hz)-(int64_t(frame)*rate/hz);
            for(int pos=0;pos<frames;pos+=192){
                int len=std::min(192,frames-pos);
                const bool busy=stress&&t>5&&frame%(hz/2)==0&&pos<384;
                audio->checkBlock(block.data()+2*pos,len,rate,busy);
                if(busy){
                    ++blocked;
                    if(std::all_of(block.begin()+2*pos,block.begin()+2*(pos+len),[](float x){return !x;}))++blockedSilent;
                }
            }
            float level=0;
            for(int k=0;k<2*frames;++k){
                demand(std::isfinite(block[k]),"Bad PCM");level=std::max(level,std::abs(block[k]));
            }
            if(t>3&&level==0)++silent;
            if(*mode=='1')buffer.write(reinterpret_cast<const char*>(block.data()),frames*2*sizeof(float));
            peak=std::max(peak,level);++steps;
            if(frame%hz==0)draw();
            if(frame==hz*15)photo("airborne");
            g->finish(float(dt));
        }
        std::cout<<"FLIGHT "<<target<<" hz="<<hz<<" blocks="<<steps<<" ascent="<<highest<<" speed="<<fastest<<" silent="<<silent<<" contention="<<blocked<<" dropouts="<<blockedSilent<<" peak="<<peak<<" issues="<<audio->recordingIssues()<<std::endl;
        return 0;
    }
    if(std::getenv("OB42_CHECK_EVENTS")){
        auto old=w.weaponEvent;unsigned events=0,cues=0,expectedSounds=0,starts=0;
        unsigned observedSources=0;
        bool timed=false;
        for(const auto& node:w.modelDefinition(id).nodes){
            auto spec=g->weapons.weapons.find(node.name);
            if(spec==g->weapons.weapons.end())continue;
            auto p=g->weapons.projectiles.find(spec->second.projectile);
            if(p!=g->weapons.projectiles.end()&&p->second.onTimeEffect)timed=true;
        }
        w.weaponSound=[&](const GameplaySoundEvent& s){if(!s.stop&&s.owner>=(uint64_t(3)<<60)&&s.owner<(uint64_t(4)<<60))++cues;};
        w.weaponEvent=[&](const VehicleWeaponEvent& event){
            auto start=g->serial;auto sounds=cues;
            old(event);
            if(event.kind==VehicleWeaponEvent::Kind::ProjectileStart)++starts;
            using K=VehicleWeaponEvent::Kind;
            if((event.kind==K::Impact||event.kind==K::EndEffect)&&g->serial!=start){
                ++events;
                auto effect=event.effect;
                if((event.kind==K::Impact&&effect.empty())||(event.kind==K::EndEffect&&(event.materialEffect||event.attackerMaterial!=UINT32_MAX)))
                    effect=g->effectSounds.collisionTemplate(event.attackerMaterial,event.targetMaterial,event.effectSelectionAngle);
                auto count=g->effectSounds.effect(effect).size();expectedSounds+=count;
                if(g->particles->hasSource(start+1))++observedSources;
                demand(cues-sounds==count,"Mounted effect did not deliver its declared sound list");
                std::cout<<"DISPATCH "<<w.frames()<<" kind="<<int(event.kind)<<" material="<<event.attackerMaterial<<"/"<<event.targetMaterial
                   <<" effect="<<effect<<" audio="<<cues-sounds<<std::endl;
            }
        };
        if(auto look=std::getenv("OB42_MOUNT_VIEW"))for(int i=0;i<60;++i){
            keys={};keys.dy=std::atof(look);
            g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
        }
        std::cout<<"ORIGIN "<<w.frames()<<" cameraY="<<g->camera.columns[2].y<<std::endl;
        for(int n=0;n<630&&w.driving();++n){
            tick(n%90==1?Controls::Fire:0,n%90<20?Controls::Fire:0);
            if(n%12==0)draw();
            demand(bool(g->particles),"Lost mounted effects");
        }
        w.weaponEvent=old;w.weaponSound={};
        std::cout<<"MOUNTED "<<target<<" events="<<events<<" cues="<<cues<<" declared="<<expectedSounds
            <<" sources="<<observedSources<<" starts="<<starts<<" timed="<<timed<<std::endl;
        if(std::getenv("OB42_EXPECT_CONTACT_ONLY"))
            demand(events>=2&&observedSources>=2&&expectedSounds==0&&cues==0,"Expected visual-only contact sequence");
        else if(std::getenv("OB42_EXPECT_NO_TIMER"))
            demand(starts>=2&&!timed&&!events&&!cues,"Expected a non-timed off-map sequence");
        else demand(events>=2&&observedSources>=2&&expectedSounds>=2&&cues==expectedSounds,"No repeated mounted effect");
        std::cout<<"MOUNT_OK"<<std::endl;return 0;
    }
    if(touchProfile(w)==Flight){
        if(std::getenv("OB42_VIEW")){
            w.selectCamera(VehicleCameraCommand::Chase);
            auto center=w.modelWorld(id,0).columns[3].xyz;
            if(auto marker=w.mapVehicleOccupant(id);marker)std::cout<<"LOCAL "<<marker->player.id<<std::endl;
            for(float elevation:{120.f,450.f,850.f}){
                auto eye=center+V3{0,elevation,elevation*.7f};
                g->camera=originalRigidInverse(viewMatrix(eye,center));
                photo("view"+std::to_string(int(elevation)));
                unsigned visible=0;
                for(size_t j=0;j<w.modelCount();++j)if(render.vehiclePartsDrawn(j))++visible;
                std::cout<<"AIR_VIEW height="<<elevation<<" vehicles="<<visible<<" objects="<<w.modelCount()
                    <<" terrain="<<render.terrainCells<<" draws="<<render.terrainCalls<<std::endl;
                demand(render.terrainCells&&render.terrainCalls<=render.terrainCells,"Missing flight terrain");
                if(std::getenv("OB42_GROUND_TARGET"))demand(render.vehiclePartsDrawn(id)>0,"Ground reference missing in flight");
                if(elevation==450){
                    g->camera=originalRigidInverse(viewMatrix(eye,eye+V3{0,-.28f,-1}));
                    photo("approach");
                }
            }
        }
        for(float value:{-1.f,-.27f,0.f,.04f,.62f,1.f}){
            Controls input;input.forward=value;auto sample=input.sample(w);
            bool tilt=value<0&&tiltingLift(w);
            demand(sample.aircraft.throttle==(tilt?-value:value)&&(!tilt||sample.aircraft.pitch<0),"Lost continuous aircraft input");
            std::cout<<"THROTTLE "<<value<<" mapped="<<sample.aircraft.throttle<<" pitch="<<sample.aircraft.pitch<<std::endl;
        }
        if(std::getenv("OB42_MOTION")){
            auto origin=w.modelWorld(id,0);
            for(auto& e:graph.model.nodes)if(e.type=="engine"&&e.parent>=0){
                auto& parent=graph.model.nodes.at(e.parent);
                std::cout<<"ENGINE "<<e.name<<" vertical="<<e.model.columns[2].y<<" parent="<<parent.type
                    <<" pitch="<<(parent.properties.count("setinputtopitch")?parent.properties.at("setinputtopitch"):"none")<<std::endl;
            }
            for(int n=0;n<120;++n){
                keys={};keys.forward=-1;
                g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
            }
            auto finish=w.modelWorld(id,0);V3 axis=origin.columns[2].xyz;axis.y=0;
            float travel=simd_dot(finish.columns[3].xyz-origin.columns[3].xyz,simd_normalize(axis));
            std::cout<<"REVERSE signedTravel="<<travel<<" heightChange="<<finish.columns[3].y-origin.columns[3].y<<std::endl;
            demand(travel<-.02f,"No reverse motion");
        }
    }
    if(std::getenv("OB42_TEST_ALT")){
        auto prev=w.weaponAmmo(id,"105mm_howitzercannon_tracgunbarrel");
        if(std::getenv("OB42_LOOK_UP")){
            for(int i=0;i<36;++i){
                keys={};keys.dy=std::atof(std::getenv("OB42_LOOK_UP"));
                g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
            }
        }
        std::cout<<"GUIDE_MODELS "<<g->previewObjects.size()<<std::endl;
        for(auto& [name,width]:g->previewObjects){
            const auto& node=g->weapons.projectiles.at(name).model.nodes.front();
            auto geo=g->weapons.meshes.find(node.mesh);
            if(geo==g->weapons.meshes.end())continue;
            VisualBox b(geo->second);
            auto size=b.high-b.low;
            std::cout<<"GUIDE_MODEL "<<name<<" "<<node.mesh<<" dims="<<size.x<<"/"<<size.y<<"/"<<size.z
                <<" width="<<width<<" parts="<<geo->second.parts.size()<<" scale="<<node.meshScale.x<<std::endl;
        }
        photo("idle");
        for(int i=0;i<93;++i){
            tick(0,Controls::Alt);
            if(i!=6&&i!=12&&i!=30&&i!=60&&i!=92)continue;
            photo("preview"+std::to_string(i));
            unsigned count=0;
            for(auto& q:w.projectileVisuals(true)){
                auto& info=g->weapons.projectiles.at(q.projectile);
                if(q.projectile.find("tracer")==std::string::npos)continue;
                if(!count)std::cout<<"SOURCE "<<q.projectile<<" hidden="<<info.invisible<<" mesh="<<info.model.nodes.front().mesh<<" effects="<<info.childEffects.size()<<std::endl;
                if(i==92){
                    auto delta=q.world.columns[3].xyz-g->camera.columns[3].xyz;
                    auto z=simd_dot(g->camera.columns[2].xyz,delta);
                    auto scale=display.h*.5f/std::tan(g->vehicleFov*.5f)/z;
                    std::cout<<"DOT "<<q.projectile<<" "<<g->previewObjects.count(q.projectile)<<" depth="<<z
                        <<" screen="<<display.w*.5f+simd_dot(g->camera.columns[0].xyz,delta)*scale<<"/"
                        <<display.h*.5f-simd_dot(g->camera.columns[1].xyz,delta)*scale<<std::endl;
                }
                ++count;
            }
            std::cout<<"SAMPLES frame="<<i<<" count="<<count<<std::endl;
        }
        if(prev){
            auto now=w.weaponAmmo(id,"105mm_howitzercannon_tracgunbarrel");
            std::cout<<"PREVIEW before="<<*prev<<" after="<<now.value_or(-1)<<std::endl;
            demand(now&&*now<*prev,"Secondary preview control did not activate");
        }
    }
    if(ui.field.seats.size()>1){
        tick(Controls::Seat);for(int i=0;i<7;++i)tick();
        for(auto& seat:ui.field.seats)std::cout<<"MOVED "<<seat.id<<" occ="<<seat.occupied<<" local="<<seat.localPlayer<<std::endl;
        photo("changed");
    }
    std::cout<<"HUD_OK "<<target<<std::endl;return 0;
}
