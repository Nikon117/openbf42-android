// SPDX-License-Identifier: GPL-3.0-or-later
static void checkLevelSkies(const std::string& directory,const std::string& mod){
    auto active=GameModCatalog::discover(directory).activate(mod);
    std::ifstream list(directory+"/skies.txt");
    std::map<std::string,std::filesystem::path> archives;
    for(auto& file:active.levelArchives())archives.try_emplace(canonical(file.stem().string()),file);
    unsigned total=0,failures=0,wanted;
    std::string name;
    while(list>>name>>wanted){
        ++total;
        try{
            Vfs v;active.mountLevel(v,archives.at(name));
            auto sky=SkyAppearance::load(v,v.levelPrefix());
            unsigned faces=0;
            for(auto& p:sky.mesh.parts)if(!p.indices.empty())++faces;
            std::cout<<"SKY "<<name<<" "<<sky.meshPath<<" faces="<<faces<<" clouds="<<sky.clouds.size()
                     <<" fog="<<sky.cloudFog<<" rotation="<<sky.rotationDegrees<<" offset="<<sky.heightOffset<<std::endl;
            for(auto& layer:sky.clouds){
                for(auto& p:layer.mesh.parts)if(!p.indices.empty()){
                    const auto bytes=v.read(p.texture);
                    auto image=std::filesystem::path(p.texture).extension()==".tga"?decodeMenuTGA(bytes):decodeDDS(bytes);
                    demand(image.width&&image.height,"Invalid cloud image");
                    std::cout<<"CLOUD "<<name<<" "<<layer.name<<" "<<layer.meshPath<<" "<<p.texture
                             <<" scale="<<layer.scale<<" height="<<layer.height<<" speed="<<layer.speed.x<<"/"<<layer.speed.y<<std::endl;
                }
            }
            demand(faces>0&&sky.clouds.size()==wanted,"Unexpected sky layers");
        }catch(const std::exception& e){++failures;std::cout<<"SKY_ERROR "<<name<<" "<<e.what()<<std::endl;}
    }
    std::cout<<"SKIES maps="<<total<<" errors="<<failures<<std::endl;
    demand(total&&!failures,"Sky test failed");
}
// Use an isolated fixture to check include precedence independently of
// whichever sound scripts the installed game currently supplies.
static void checkSoundPaths(const std::string& directory){
    Vfs files;files.setOriginalSearchRoots({directory+"/fixtures"});
    std::ifstream list(directory+"/soundpaths.txt");
    std::string query,expected;
    unsigned tested=0;
    while(list>>query>>expected){
        auto actual=sharedSoundScript(files,localSoundScript(files,query));
        if(actual!=expected)throw std::runtime_error("Unexpected SSC selection for "+query+": "+actual);
        ++tested;
    }
    GameplaySoundBank bank;GameplaySoundPerformance p;
    demand(tested&&bank.parseObjectTemplate(files,"objects/fixture/sounds/start.ssc",p),"No SSC fixture");
    demand(p.patches.size()==2&&p.patches.front().layers.size()==1&&p.patches.back().layers.size()==1,
           "Lost sound layers across a missing or repeated include");
    demand(bank.missingIncludes.size()==1,"Inferred a recursive include or hid a missing script");
    auto mounts=[&](std::string component,int count,std::string declared,bool split=false){
        VehicleModels set;
        for(int copy=0;copy<2;++copy){
            auto& model=set.vehicles.emplace_back();
            model.nodes.resize(2);
            for(int n=0;n<count;++n){
                auto& engine=model.nodes.emplace_back();
                engine.type="engine";engine.source="objects/fixture/physics.con";
                engine.name=component;engine.parent=split?n%2:0;
                engine.soundScripts.push_back("objects/fixture/sounds/"+declared+".ssc");
            }
        }
        GameplaySoundBank b;
        return VehicleEngineSounds::load(files,set,b);
    };
    auto numbered=mounts("motor",2,"absent");
    demand(numbered.bindings.size()==4&&numbered.issues.empty(),"Incomplete numbered engine bindings");
    auto& group=numbered.bindings;
    demand(group[0].script->layers[0].path=="sound/44khz/first.wav"&&
           group[1].script->layers[0].path=="sound/44khz/second.wav"&&
           group[0].script==group[2].script&&group[1].script==group[3].script,"Wrong numbered engine order");
    auto explicitSet=mounts("motor",2,"shared");
    demand(explicitSet.bindings.size()==4&&explicitSet.bindings[0].script==explicitSet.bindings[1].script&&
           explicitSet.bindings[0].script->layers[0].path=="sound/44khz/direct.wav","Replaced declared engine");
    demand(mounts("motor",3,"absent").bindings.empty()&&mounts("motor",2,"absent",true).bindings.empty()&&
           mounts("extra",2,"absent").bindings.empty()&&mounts("invalid",2,"absent").bindings.empty()&&
           mounts("gap",2,"absent").bindings.empty()&&mounts("zero",2,"absent").bindings.empty()&&
           mounts("motor",2,"blank").bindings.empty(),"Guessed a partial or unrelated engine group");
    std::cout<<"MOUNTED_AUDIO_OK templates=9 instances=18"<<std::endl;
    std::cout<<"SOUND_PATHS_OK checks="<<tested<<" slots="<<p.patches.size()<<std::endl;
}
// An optional list is supplied by a fixture, without changing any archives.
// Emit integer samples for independent comparison only for compressed files.
static void checkMountedRecordings(const std::string& directory,const std::string& mod){
    auto activation=GameModCatalog::discover(directory).activate(mod);
    Vfs files;activation.mountShared(files);
    std::ifstream list(directory+"/recordings.txt");
    demand(bool(list),"No recording fixture");
    std::ofstream pcm(directory+"/decoded.pcm",std::ios::binary);
    size_t total=0,empty=0,errors=0;
    for(std::string name;std::getline(list,name);){
        if(!name.empty()&&name.back()=='\r')name.pop_back();
        if(name.empty())continue;
        try{
            auto data=files.read(name);
            if(data.empty()){std::cout<<"EMPTY_INPUT "<<name<<"\n";++empty;continue;}
            auto sample=SoundSample::decode(data);
            const unsigned channels=sample.right.empty()?1:2;
            demand(channels==1||sample.mono.size()==sample.right.size(),"Uneven WAV channels");
            for(unsigned output:{44100u,48000u})
                demand(std::fabs(soundSourceStep(sample.rate,1,output)*output-sample.rate)<.0001,"Sample rate drift");
            bool compressed=false;
            for(size_t n=12;n+10<=data.size();){
                if(!std::memcmp(data.data()+n,"fmt ",4)){compressed=data[n+8]==17;break;}
                uint32_t size=0;std::memcpy(&size,data.data()+n+4,4);
                n+=8+size_t(size)+(size&1);
            }
            size_t offset=size_t(pcm.tellp());
            if(compressed){
                std::vector<int16_t> decoded;decoded.reserve(sample.mono.size()*channels);
                for(size_t i=0;i<sample.mono.size();++i){
                    decoded.push_back(int16_t(sample.mono[i]*32768.f));
                    if(channels>1)decoded.push_back(int16_t(sample.right[i]*32768.f));
                }
                pcm.write(reinterpret_cast<const char*>(decoded.data()),decoded.size()*sizeof(int16_t));
            }
            std::cout<<"DECODE "<<sample.rate<<" "<<channels<<" "<<sample.mono.size()<<" "<<compressed<<" "<<offset<<" "<<name<<"\n";
            ++total;
        }catch(const std::exception& e){
            std::cout<<"WAV_ERROR "<<name<<" "<<e.what()<<"\n";++errors;
        }
    }
    std::cout<<"RECORDINGS total="<<total<<" empty="<<empty<<" errors="<<errors<<std::endl;
    demand(total&&!errors&&pcm.good(),"WAV fixture failed");
}
static void checkWeaponLayouts(const std::string& directory,const std::string& mod){
    auto activation=GameModCatalog::discover(directory).activate(mod);
    Vfs files;activation.mountShared(files);
    std::ifstream list(directory+"/weapons.txt");
    demand(bool(list),"No nested weapons fixture");
    // Direct empty slots and slots whose recordings never loaded must
    // remain in the authored order even in a seven-group performance.
    GameplaySoundBank direct;direct.performances["blank.ssc"].patches.resize(7);
    direct.loadWeapon(files,"blank.ssc");
    demand(direct.performances.at("blank.ssc").patches.size()==7,"Discarded a numbered empty group");
    unsigned count=0,failures=0;
    for(std::string name;list>>name;){
        GameplaySoundBank bank;bank.load(files,name,"");
        const auto before=bank.performances.at(name);
        bank.loadWeapon(files,name);bank.loadWeapon(files,name);
        const auto& after=bank.performances.at(name);
        demand(after.patches.size()==6&&before.patches.size()>after.patches.size(),"Did not reconcile the shared include boundary");
        demand(!after.patches[0].layers.empty()&&after.patches[0].layers.front().sound.silentRecording(),"Silence marker changed");
        demand(!after.patches[5].layers.empty(),"Missing weapon recordings");
        const auto gun=after.patches[5].layers.front().sound.path;
        for(int sampleRate:{44100,48000}){
            auto rnd=[](){return 12u;};
            GameplaySoundScene scene(bank,rnd);VehicleWeaponSoundState control({name},rnd);
            auto pose=matrix_identity_float4x4;
            int signal=0,late=0,crossings=0;
            for(int n=0;n<225;++n){
                pose.columns[3].z=(n/3)%2?.75f:1.25f;
                scene.move(41,pose);
                bool held=n<90;const bool fire=held&&n%4==0;
                for(auto& e:control.observeInput(held,fire?0.f:.1f,0,fire,41,pose))scene.event(e);
                for(auto& e:control.update(1.f/30,30,100,41,pose))scene.event(e);
                scene.update(1.f/30,matrix_identity_float4x4);
                float pcm[3200]{};scene.mix(pcm,sampleRate/30,sampleRate);
                float peak=0;
                for(float f:pcm){demand(std::isfinite(f),"Invalid weapon PCM");peak=std::max(peak,std::abs(f));}
                if(held&&peak>1.e-6f)++signal;
                if(held&&n%3==0&&peak>1.e-6f)++crossings;
                if(n>180)for(const auto& v:scene.audibleSources())if(v.loop)++late;
            }
            std::cout<<"PROFILE "<<name<<" raw="<<before.patches.size()<<" slots="<<after.patches.size()
                     <<" fire="<<gun<<" rate="<<sampleRate<<" audible="<<signal<<" crossings="<<crossings<<" late="<<late<<"\n";
            if(!signal||!crossings||late)++failures;
        }
        ++count;
    }
    std::cout<<"PROFILES cases="<<count<<" failures="<<failures<<std::endl;
    demand(count&&failures==0,"Incomplete nested weapon playback");
}
// Native QA executable only. Trace the performing weapon independently of
// ambient PCM and other seats, including the exact layers selected on release.
static void checkWeaponPlayback(Match& match){
    auto& world=*match.world;
    auto audio=std::make_shared<Audio>(match);audio->open(false);
    auto previous=world.weaponSound;
    std::set<std::pair<uint64_t,std::string>> tracked;
    std::set<std::string> described;
    unsigned frame=0,events=0,stops=0,heard=0,loopFrames=0,late=0,holes=0,longest=0;
    world.weaponSound=[&](const GameplaySoundEvent& e){
        if(e.playback==GameplaySoundEvent::Playback::WhileHeld){
            const auto name=canonical(e.performance);
            if(!e.stop){tracked.emplace(e.owner,name);++events;}else ++stops;
            std::cout<<"WEAPON_EVENT "<<frame<<" "<<e.owner<<" "<<name<<" stop="<<e.stop<<" slots=";
            for(auto i:e.patches)std::cout<<i<<",";
            std::cout<<" distance="<<simd_length(e.position-match.camera.columns[3].xyz)<<"\n";
            if(described.insert(name).second){
                const auto& performance=audio->inspectBank().performances.at(name);
                for(size_t n=0;n<performance.patches.size();++n){
                    std::cout<<"WEAPON_GROUP "<<name<<" "<<n;
                    for(const auto& layer:performance.patches[n].layers)std::cout<<" "<<layer.sound.path<<"@"<<
                        (layer.sound.sample?layer.sound.sample->rate:0)<<"/"<<layer.sound.loop<<"/"<<layer.finishSample;
                    std::cout<<"\n";
                }
            }
        }
        previous(e);
    };
    const auto before=world.weaponShots();
    for(;frame<295;++frame){
        Controls input;
        if((frame>=24&&frame<120)||(frame>=150&&frame<184)){
            input.held=std::getenv("OB42_ALT_BURST")?Controls::Alt:Controls::Fire;
            if(frame==24||frame==150)input.pressed=input.held;
        }
        match.frame(1./30,input);audio->update(1.f/30);
        bool fired=false,looped=false;
        for(auto& voice:audio->checkVoices()){
            if(!tracked.count({voice.owner,voice.performance}))continue;
            const auto& patch=audio->inspectBank().performances.at(voice.performance).patches.at(voice.patch);
            auto& layer=patch.layers.at(voice.layer);
            if(!layer.sound.sample||layer.sound.silentRecording())continue;
            std::cout<<"WEAPON_VOICE "<<frame<<" "<<voice.owner<<" "<<voice.patch<<" "<<voice.layer<<" "
                     <<voice.recording<<" loop="<<voice.loop<<" cursor="<<voice.cursor<<" pitch="<<voice.pitch
                     <<" l="<<voice.left<<" r="<<voice.right<<"\n";
            if(voice.patch==0||voice.patch==5||voice.loop){fired=true;looped|=voice.loop;}
        }
        if(frame>=30&&frame<120){
            heard+=fired;loopFrames+=looped;
            if(fired)holes=0;else longest=std::max(longest,++holes);
        }
        late+=frame>270&&looped;
        float pcm[3200]{};audio->checkBlock(pcm,1600,48000);
        for(float x:pcm)demand(std::isfinite(x),"Invalid mixed sample");
        match.finish(1.f/30);
    }
    world.weaponSound=previous;
    std::cout<<"WEAPON_RESULT shots="<<world.weaponShots()-before<<" events="<<events<<" stops="<<stops
        <<" audible="<<heard<<" loopFrames="<<loopFrames<<" longestGap="<<longest<<" late="<<late<<std::endl;
    demand(world.weaponShots()>before&&events&&heard,"Firing weapon did not produce its own audible source");
    demand(!late,"Held weapon still looping after release");
}
