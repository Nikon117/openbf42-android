// SPDX-License-Identifier: GPL-3.0-or-later
// Test-only diagnostics for the Android sound graph.
static void checkSoundState(){
    {
        const auto sample=VehicleSoundScript::parse("newPatch\nload fx.wav\nminDistance 1\npan 0.5\nstop ImmediateReset\n");
        auto layer=sample.layers.at(0);
        std::array<float,3> levels{.5f,.75f,.8f};layer.balance(levels);
        demand(layer.resetOnStop&&levels[0]==.5f&&levels[1]==.75f,"Centred balance changed spatial gain");
        layer.pan=0;layer.balance(levels);
        demand(levels[0]==.5f&&levels[1]==0&&levels[2]==.8f,"Left balance or attenuation changed");
        levels={1,1,1};layer.pan=1;layer.balance(levels);
        demand(levels[0]==0&&levels[1]==1,"Right balance did not mute left channel");
    }
    auto pcmHeader=[](unsigned length,unsigned declaredLength,unsigned channels){
        std::vector<uint8_t> bytes(44+length,0);
        auto word=[&](unsigned pos,unsigned value){for(unsigned i=0;i<4;++i)bytes[pos+i]=uint8_t(value>>(8*i));};
        std::memcpy(bytes.data(),"RIFF",4);word(4,36+declaredLength);
        std::memcpy(bytes.data()+8,"WAVEfmt ",8);word(16,16);bytes[20]=1;bytes[22]=uint8_t(channels);
        word(24,44100);word(28,44100*channels*2);bytes[32]=uint8_t(channels*2);bytes[34]=16;
        std::memcpy(bytes.data()+36,"data",4);word(40,declaredLength);bytes.back()=64;
        return bytes;
    };
    for(unsigned channels:{1u,2u}){
        auto bytes=pcmHeader(16,20,channels);
        auto sample=SoundSample::decode(bytes);
        demand(sample.mono.size()==8/channels&&(channels==1?sample.mono:sample.right).back()==.5f,"PCM tail lost");
        auto rejected=[](const std::vector<uint8_t>& b){
            try{(void)SoundSample::decode(b);}
            catch(const std::exception&){return true;}
            return false;
        };
        bytes[40]=16;
        demand(rejected(bytes)&&rejected(pcmHeader(15,19,channels))&&rejected(pcmHeader(16,24,channels)),
               "Invalid PCM tail accepted");
    }
    std::cout<<"PCM_TAIL accepted=2 rejected=6"<<std::endl;
    {
        // One nine-sample stereo IMA block. Opposite signs verify grouping
        // and nibble order. A malformed step must not read beyond its table.
        std::vector<uint8_t> data(64);
        std::memcpy(data.data(),"RIFF",4);data[4]=56;
        std::memcpy(data.data()+8,"WAVEfmt ",8);data[16]=20;
        data[20]=17;data[22]=2;data[24]=0x44;data[25]=0xac;data[32]=16;
        data[34]=4;data[36]=2;data[38]=9;
        std::memcpy(data.data()+40,"data",4);data[44]=16;
        data[56]=7;data[60]=15;
        const auto lr=SoundSample::decode(data);
        demand(lr.mono.size()==9&&lr.right.size()==9&&lr.mono[1]*32768==11&&lr.right[1]*32768==-11,
               "IMA stereo sample order or precision");
        data[50]=89;bool bad=false;
        try{(void)SoundSample::decode(data);}catch(const std::exception&){bad=true;}
        demand(bad,"IMA accepted an invalid predictor index");
        std::cout<<"IMA_STEREO_OK samples=9 invalid_index_rejected=1"<<std::endl;
    }
    demand(originalSoundScriptPath("objects/mod/sfx/a.ssc","../../../../objects/common/b.ssc")=="objects/common/b.ssc"
        &&originalSoundScriptPath("objects/mod/sfx/a.ssc","../b.ssc")=="objects/mod/b.ssc",
        "Unexpected SSC path resolution");
    for(unsigned rate:{32000u,44100u,48000u,96000u}){
        GameplaySoundBank bank;
        auto layer=[&](const std::string& name,float level){
            GameplaySoundLayer result;
            auto sample=std::make_shared<SoundSample>();
            sample->rate=rate;sample->mono.assign(8192,level);
            result.sound.sample=sample;result.sound.spatial=false;result.sound.path=name;
            return result;
        };
        auto& first=bank.performances["random"].patches.emplace_back();
        first.randomPlay=true;first.layers={layer("a",.3f),layer("b",-.3f)};
        auto& moving=bank.performances["moving"].patches.emplace_back();
        moving.layers={layer("c",.1f)};
        auto& loop=moving.layers[0].sound;loop.loop=true;
        loop.effects.push_back({SoundEnvelope::Source::Speed,false,false,{0,1,0,1}});
        auto delayed=layer("later",.2f);
        delayed.sound.effects.push_back({SoundEnvelope::Source::Time,false,false,{.9f,.9f,0,1}});
        bank.performances["later"].patches.push_back({{delayed},false});
        auto looping=layer("linked",.1f);looping.sound.loop=true;
        auto tail=layer("release",.7f);
        tail.sound.loop=tail.sound.release=true;
        bank.performances["release"].patches.push_back({{tail},false});
        auto fading=tail;
        fading.sound.effects.push_back({SoundEnvelope::Source::Release,false,false,{0,1,1,-1}});
        bank.performances["fade"].patches.push_back({{fading},false});
        auto timed=looping;
        timed.sound.effects.push_back({SoundEnvelope::Source::Time,false,false,{.35f,.8f,1,-1}});
        auto waiting=layer("volume",.2f);waiting.volumeTrigger=true;
        waiting.sound.effects.push_back({SoundEnvelope::Source::Engine,false,false,{0,1,0,1}});
        bank.performances["impact"].patches.push_back({{looping,timed,waiting,tail},false});
        auto step=layer("delayed-step",.4f);step.volumeTrigger=true;
        step.sound.effects.push_back({SoundEnvelope::Source::Time,false,false,{.15f,.15f,0,1}});
        step.sound.effects.push_back({SoundEnvelope::Source::Distance,false,false,{1,3,1,-1}});
        bank.performances["step"].patches.push_back({{step},false});
        bank.performances["live-trigger"].patches.push_back({{waiting},false});
        auto& mixed=bank.performances["mixed"].patches;
        mixed.push_back({{looping,layer("tail",.1f)},false});
        mixed.resize(7);mixed[4].layers={looping};mixed[6].layers={looping};
        auto shot=layer("shot",.25f);
        shot.sound.resetOnStop=true;
        bank.performances["wreck"].patches.push_back({{looping,shot,timed,waiting},false});
        auto& fire=bank.performances["fire"].patches;
        fire.resize(6);fire[5].layers={shot};
        bank.performances["other"].patches=fire;
        auto& ranged=bank.performances["ranged"].patches;
        ranged=fire;
        ranged[5].layers.front().sound.effects.push_back({SoundEnvelope::Source::Distance,false,false,{1,3,1,-1}});
        auto& phased=bank.performances["phased"].patches;
        phased=fire;
        phased[5].layers.front().sound.effects.push_back({SoundEnvelope::Source::Release,false,false,{0,.2f,1,-1}});
        phased[5].layers.push_back(looping);
        bank.performances["background"].patches.push_back({{layer("d",.1f)},false});
        unsigned draw=0;
        GameplaySoundScene scene(std::move(bank),[&]{return (draw++>>1)&1u;});
        const auto pose=matrix_identity_float4x4;
        auto update=[&]{scene.update(.08f,pose);};
        auto mix=[&]{
            float pcm[1024]{};scene.mix(pcm,512,rate);
            for(float v:pcm)demand(std::isfinite(v),"Invalid PCM state");
            return pcm[1023];
        };
        GameplaySoundEvent e;e.performance="random";e.owner=1;
        scene.event(e);update();demand(mix()>0,"Missing initial sound");
        scene.event(e);update();
        demand(scene.activeVoices()==1&&mix()<0,"Previous random choice leaked");
        scene.remove(1);demand(mix()==0,"Removed actor still audible");
        e.performance="moving";e.owner=2;
        scene.event(e);scene.move(2,pose,V3{1,0,0});update();demand(mix()>0,"Missing motion sound");
        scene.move(2,pose,V3{});update();demand(mix()==0&&mix()==0,"Stationary source audible");
        scene.move(2,pose,V3{1,0,0});update();
        auto active=scene.audibleSources();
        // Source rate equals device rate here. Three 512-frame blocks have
        // elapsed, including both muted blocks, also on a 96 kHz device.
        const auto expected=1536;
        demand(active.size()==1&&active[0].cursor==expected,"Muted loop lost its phase");
        e.stop=true;scene.event(e);e.stop=false;scene.event(e);update();
        active=scene.audibleSources();
        demand(active.size()==1&&active[0].cursor==0&&mix()>0,"Rapid stop/start ignored");
        e.stop=true;scene.event(e);update();demand(mix()==0,"Stopped loop leaked");
        scene.remove(2);
        e.owner=5;e.performance="later";e.stop=false;scene.event(e);
        for(int n=0;n<11;++n){update();demand(mix()==0,"Early delayed sound");}
        update();demand(mix()>0,"Timed one-shot lost before opening edge");scene.remove(5);
        scene.event(e);update();e.stop=true;scene.event(e);
        for(int n=0;n<12;++n)update();
        demand(mix()==0&&scene.residentPatches()==0,"Cancelled sound began late");
        Scene map;map.objects.emplace_back().objectId=1;
        AmbientSoundCatalog catalog;
        catalog.objects.push_back({3,0,"background",{},false});
        catalog.objects.push_back({4,1,"background",{},false});
        AmbientSoundState ambient(std::move(catalog),map);
        ambient.frame(V3{},scene);update();
        demand(ambient.definition().issues.size()==1&&ambient.definition().objects.size()==1&&mix()>0,
               "Invalid object muted neighbouring source");
        scene.remove(4);demand(scene.activeVoices()==0&&mix()==0,"Ambient owner leaked");
        // A linked loop in group zero, ordinary tails and a second
        // independent owner must not be confused with one another.
        auto send=[&](const auto& events){for(auto& x:events)scene.event(x);};
        VehicleWeaponSoundState a({"mixed"},[]{return 0u;}),b({"mixed"},[]{return 0u;});
        send(a.observeInput(true,0,0,true,10,pose));send(b.observeInput(true,0,0,true,11,pose));
        update();mix();
        demand(scene.activeVoices()==4,"Duplicate or missing simultaneous voice");
        for(int n=0;n<5;++n)send(a.update(1.f/30,30,1,10,pose));
        update();mix();
        auto sources=scene.audibleSources();
        demand(sources.size()==3,"Linked release clipped another layer");
        for(auto& v:sources)demand(v.owner==11||!v.loop,"Linked loop survived");
        send(b.stop(11,{}));update();mix();
        demand(scene.activeVoices()==1,"One source stopped another");
        const unsigned blocks=(8192u*rate/std::min(rate,48000u))/512u+1;
        for(unsigned n=0;n<blocks;++n)mix();
        update();
        demand(!scene.residentPatches(),"Normal tail never finished");
        // A finite shot in the group normally used for automatic fire has
        // its own sample lifetime, even when the magazine empties immediately.
        VehicleWeaponSoundState gun({"fire"},[]{return 0u;});
        auto press=[&](uint64_t id){
            send(gun.observeInput(true,0,0,true,id,pose));
            update();demand(mix()>0,"Missing shot");
        };
        press(20);
        for(int i=0;i<4;++i)send(gun.update(1.f/30,30,0,20,pose));
        update();demand(mix()>0,"Trigger release clipped a finite shot");
        press(20);
        auto pair=scene.audibleSources();
        demand(pair.size()==2&&pair[0].cursor>pair[1].cursor,"Retrigger lost the previous shot");
        for(unsigned i=0;i<blocks;++i)mix();
        update();demand(!scene.residentPatches(),"Gunshots did not expire naturally");
        press(20);press(20);send(gun.stop(20,pose));update();
        demand(mix()==0&&!scene.activeVoices(),"Emitter teardown missed an old shot");
        VehicleWeaponSoundState gated({"phased"},[]{return 0u;});
        send(gated.observeInput(true,0,0,true,22,pose));update();mix();
        for(int i=0;i<5;++i)send(gated.update(1.f/30,30,0,22,pose));
        update();auto releasing=scene.audibleSources();
        demand(releasing.size()==1&&!releasing[0].loop&&mix()>0,"Release stopped the wrong layer");
        update();update();demand(!scene.activeVoices(),"One-shot ignored its release curve");
        // The same sample is shared by two performances. The oldest shots
        // expire first even when their actor is still active.
        for(unsigned i=0;i<10;++i){
            GameplaySoundEvent x;x.owner=30+i;x.performance=i%2?"fire":"other";x.patches={5};
            x.playback=GameplaySoundEvent::Playback::WhileHeld;scene.event(x);
            update();mix();
        }
        auto pool=scene.audibleSources();
        demand(pool.size()==8&&pool.front().owner==32&&pool.back().owner==39,"Weapon channel budget or age ordering");
        for(unsigned i=0;i<blocks;++i)mix();
        update();demand(!scene.residentPatches(),"Retired channels leaked");
        press(20);
        GameplaySoundEvent farGun;farGun.performance="ranged";farGun.patches={5};
        farGun.playback=GameplaySoundEvent::Playback::WhileHeld;farGun.position={0,0,10};
        for(unsigned id=40;id<51;++id){farGun.owner=id;scene.event(farGun);}
        update();mix();
        auto audible=scene.audibleSources();
        demand(audible.size()==1&&audible[0].owner==20,"Silent distant shots displaced an audible voice");
        for(unsigned id=40;id<51;++id)scene.move(id,V3{0,0,.1f*float(id-40)});
        update();audible=scene.audibleSources();
        demand(audible.size()==8&&audible.front().owner==40&&audible.back().owner==47&&
               audible[0].cursor>0,"Entering range lost phase or retained the wrong channels");
        scene.reset();
        for(unsigned slot:{4u,6u}){
            GameplaySoundEvent x;x.performance="mixed";x.owner=10;x.patches={slot};
            x.playback=GameplaySoundEvent::Playback::Once;scene.event(x);update();
            demand(mix()>0,"Missing finite tail");
            for(unsigned n=0;n<blocks;++n)mix();
            update();
            demand(!scene.residentPatches(),"One-shot inherited infinite repeat");
        }
        GameplaySoundEvent wreck;wreck.owner=81;wreck.performance="wreck";
        scene.event(wreck);update();mix();
        demand(scene.activeVoices()==3,"Missing mixed wreck layers");
        wreck.stop=true;wreck.playback=GameplaySoundEvent::Playback::Detached;
        scene.event(wreck);update();
        demand(scene.activeVoices()==2&&mix()>0,"Wreck removal cut the blast or kept the fire loop");
        for(unsigned i=0;i<blocks;++i)mix();
        demand(scene.activeVoices()==1,"Timed blast loop lost its envelope");
        for(int i=0;i<16;++i){update();mix();}
        demand(!scene.residentPatches(),"Removed wreck retained an audio voice");
        GameplaySoundEvent marker;
        marker.performance="release";marker.owner=901;
        scene.event(marker);update();demand(mix()==0,"Release played before stop");
        marker.stop=true;scene.event(marker);update();
        demand(mix()>0,"Missing projectile stop recording");
        for(unsigned i=0;i<40;++i){mix();update();}
        demand(!scene.activeVoices()&&!scene.residentPatches(),"Looped projectile release did not finish");
        marker.performance="fade";marker.stop=false;scene.event(marker);update();
        marker.stop=true;scene.event(marker);update();
        for(unsigned i=0;i<24;++i)mix();
        demand(mix()>0,"Release envelope lost its repeated tail");
        for(int i=0;i<18;++i){update();mix();}
        demand(!scene.activeVoices()&&!scene.residentPatches(),"Release envelope never ended");
        VehicleSoundScript script;script.layers.push_back(tail.sound);
        VehicleSoundScene motor(std::move(script),1);
        std::vector<EngineSoundInput> in(1);
        in[0].running=true;
        motor.update(.08f,in,pose);
        demand(!motor.activeVoices(),"Release-only engine layer started early");
        in[0].running=false;motor.update(.08f,in,pose);
        demand(motor.activeVoices()==1,"Engine stop sound missing");
        float pcm[1024]{};
        for(int i=0;i<40;++i){motor.render(pcm,512,rate);motor.update(.08f,in,pose);}
        demand(!motor.activeVoices(),"Released engine loop restarted");
        in[0].running=true;motor.update(.08f,in,pose);
        in[0].running=false;motor.update(.08f,in,pose);
        in[0].removed=true;motor.update(.001f,in,pose);
        demand(!motor.activeVoices(),"Deleted vehicle kept a release voice");
        marker.stop=false;marker.performance="impact";
        for(auto playback:{GameplaySoundEvent::Playback::Once,GameplaySoundEvent::Playback::Detached}){
            marker.playback=playback;scene.event(marker);update();
            demand(scene.activeVoices()==2&&mix()>0,"Lost impact onset");
            for(unsigned i=0;i<20;++i)mix();
            demand(scene.activeVoices()==(playback==GameplaySoundEvent::Playback::Once?0:1),"Impact loop length");
            for(int i=0;i<15;++i){update();mix();}
            demand(!scene.residentPatches(),"Detached effect waited for an impossible trigger");
        }
        marker.playback=GameplaySoundEvent::Playback::Authored;
        marker.performance="step";marker.position=V3{0,0,25};
        scene.event(marker);update();
        demand(scene.residentPatches()==1&&mix()==0,"Dropped a future time trigger");
        update();demand(mix()==0,"An inaudible step emitted samples");
        scene.move(marker.owner,V3{0,0,1});update();
        auto steps=scene.audibleSources();
        demand(steps.size()==1&&steps.front().cursor>0,"Late step did not retain phase");
        for(int n=0;n<26;++n)mix();
        update();demand(!scene.residentPatches(),"Completed step still resident");
        // Remaining out of range until after the original sample's end
        // must not let many old events pile up and play on approach.
        for(unsigned i=0;i<256;++i){marker.owner=4000+i;scene.event(marker);}
        update();update();
        for(int n=0;n<27;++n)demand(mix()==0,"Far step became audible");
        update();demand(!scene.residentPatches(),"Old time triggers accumulated");
        scene.move(marker.owner,V3{});update();demand(!scene.activeVoices(),"Late duplicate");
        marker.position=V3{};scene.event(marker);update();update();
        demand(mix()>0,"New step muted");scene.remove(marker.owner);
        marker.performance="live-trigger";scene.event(marker);update();
        demand(scene.residentPatches()==1&&!scene.activeVoices(),"Discarded a control trigger");
        scene.modifier0(marker.owner,1);update();
        demand(mix()>0,"Live volume trigger never opened");scene.remove(marker.owner);
        for(unsigned n=0;n<500;++n){
            marker.owner=1100+n;marker.stop=false;marker.performance="mixed";
            marker.patches={4,6};scene.event(marker);
        }
        update();demand(scene.activeVoices()==1000,"Owner routing dropped an independent loop");
        for(unsigned n=0;n<500;n+=2)scene.remove(1100+n);
        update();demand(scene.activeVoices()==500,"Compaction lost surviving owners");
        for(unsigned n=1;n<500;n+=2){
            marker.owner=1100+n;marker.stop=true;scene.event(marker);
        }
        update();mix();update();
        demand(!scene.residentPatches(),"An old owner survived stop after compaction");
        std::cout<<"SOUNDSTATE rate="<<rate<<" random=1 phase="<<expected<<" restart=1 removed=1 isolated=1 delay=1 cancelled=1 separate=1 tails=1\n";
    }
    std::cout<<"SOUNDSTATE_OK rates=4"<<std::endl;
}

// Drive the audio producer with a single presentation event. No projectile
// or gameplay inputs are needed to exercise a script's playback lifecycle.
struct LoopAudit {
    unsigned scripts=0,heard=0,normal=0,removed=0;
    void test(const std::string& path,const GameplaySoundPerformance& definition){
        std::set<size_t> loops;
        for(size_t n=0;n<definition.patches.size();++n)
            for(auto& layer:definition.patches[n].layers)if(layer.sound.loop&&layer.sound.sample)loops.insert(n);
        if(loops.empty())return;
        ++scripts;
        bool played=false,stuck[2]{};
        size_t resident=0;
        for(float distance:{.25f,1.f,12.f,90.f})for(bool teardown:{false,true}){
            GameplaySoundBank bank;
            bank.performances.emplace(path,definition);
            GameplaySoundScene audio(std::move(bank),[]{return 0u;});
            VehicleWeaponSoundState control({path},[]{return 0u;});
            auto send=[&](const auto& events){for(auto& e:events)audio.event(e);};
            auto pose=matrix_identity_float4x4;
            pose.columns[3].z=distance;
            for(unsigned t=0;t<90;++t){
                if(t==0)send(control.update(1.1f,30,10,3,pose)); // include distant group
                if(t<6)send(control.observeInput(true,0,0,true,3,pose));
                if(teardown&&t==6)send(control.stop(3,pose));
                if(!teardown||t<6)send(control.update(1.f/30,30,10,3,pose));
                if(!teardown&&t==12&&loops.count(6)){
                    GameplaySoundEvent extra;extra.owner=3;extra.performance=path;extra.patches={6};
                    extra.position=pose.columns[3].xyz;extra.pose=pose;
                    extra.playback=GameplaySoundEvent::Playback::Once;
                    audio.event(extra);
                }
                // Move out of range and return after release. A muted loop
                // must not restart merely because the listener came back.
                auto listener=matrix_identity_float4x4;
                if(t>=30&&t<45)listener.columns[3].x=3000;
                audio.update(1.f/30,listener);
                if(!played)for(auto& v:audio.audibleSources())
                    if(definition.patches[v.patch].layers[v.layer].sound.loop)played=true;
                float pcm[3200]{};audio.mix(pcm,1600,48000);
            }
            for(auto& v:audio.audibleSources())if(v.loop){
                stuck[teardown]=true;std::cout<<"STUCK "<<path<<" patch="<<v.patch<<" removed="<<teardown
                    <<" distance="<<distance<<" sample="<<v.recording<<"\n";
            }
            resident=std::max(resident,audio.residentPatches());
        }
        if(played)++heard;
        if(stuck[0])++normal;
        if(stuck[1])++removed;
        std::cout<<"LOOPS "<<path<<" slots=";
        for(auto i:loops)std::cout<<i<<",";
        std::cout<<" heard="<<played<<" resident="<<resident<<"\n";
    }
};

// Scan authored declarations, including inactive variants. This is intentionally
// wider than a map load. A declaration is not evidence of an in-game trigger.
static void checkObjectSounds(const char* root,const std::string& mod){
    auto game=GameModCatalog::discover(root).activate(mod);
    Vfs assets;game.mountShared(assets);
    std::map<std::string,std::pair<std::string,std::string>> scripts;
    std::map<std::string,std::string> kinds;
    for(auto& file:assets.names()){
        if(file.rfind("objects/",0)!=0||std::filesystem::path(file).extension()!=".con")continue;
        std::istringstream lines(assets.text(file));
        std::string line,node,kind;bool comment=false;
        while(std::getline(lines,line)){
            std::istringstream args(line);std::string cmd,a;args>>cmd>>a;cmd=canonical(cmd);
            if(cmd=="beginrem")comment=true;
            if(cmd=="endrem")comment=false;
            if(comment||a.empty())continue;
            if(cmd=="objecttemplate.create"){
                node.clear();args>>node;node=canonical(node);kind=canonical(a);kinds.emplace(node,kind);
            }
            if(cmd=="objecttemplate.active"){
                node=canonical(a);kind=kinds.count(node)?kinds.at(node):"active";
            }
            if(cmd=="objecttemplate.loadsoundscript"){
                if(a.size()>1&&a.front()=='"'&&a.back()=='"')a=a.substr(1,a.size()-2);
                scripts.try_emplace(objectSoundScriptPath(assets,file,a),kind.empty()?"inherited":kind,node);
            }
        }
    }
    unsigned heard=0,unavailable=0,quiet=0,empty=0,diagnostics=0;
    LoopAudit loopAudit;
    for(auto& [file,origin]:scripts){
        GameplaySoundBank bank;
        auto [kind,node]=origin;
        std::string selected=file;
        if(kind=="engine")selected=VehicleEngineSounds::resolveScript(assets,bank,file,node);
        else {
            selected=sharedSoundScript(assets,localSoundScript(assets,file,node));
            if(kind=="firearms"||kind=="handfirearms")bank.loadWeapon(assets,selected);
            else bank.load(assets,selected,std::getenv("OB42_OBJECT_LANGUAGE")?std::getenv("OB42_OBJECT_LANGUAGE"):"");
        }
        for(auto& issue:bank.issues)if(!originalSoundCommandDiagnostic(issue)){
            std::cout<<"NOTE "<<file<<" "<<issue<<"\n";++diagnostics;
        }
        for(auto& issue:bank.missingIncludes){std::cout<<"INCLUDE "<<issue<<"\n";++diagnostics;}
        unsigned layers=0;
        for(auto& patch:bank.performances.at(selected).patches)for(auto& l:patch.layers)layers+=bool(l.sound.sample);
        if(!layers){
            if(!assets.contains(selected))++unavailable;else ++empty;
            std::cout<<(assets.contains(selected)?"EMPTY ":"UNRESOLVED ")<<kind<<" "<<file<<"\n";
            continue;
        }
        if(kind=="firearms"||kind=="handfirearms")loopAudit.test(selected,bank.performances.at(selected));
        AnimationRandomStream rnd{17};
        GameplaySoundScene scene(std::move(bank),[&]{return rnd.next();});
        float peak=0;
        for(float d:{.25f,3.f,1.f,2.f,65.f,190.f}){
            scene.reset();
            GameplaySoundEvent e;e.performance=selected;e.owner=1;e.position=V3{0,0,d};
            e.controls.engine=d<1?0:d==3?1:d==1?34:300;e.controls.external1=.9f;
            e.controls.speed=d<1?0:40;e.controls.acceleration=d<1?0:25;
            scene.event(e);
            for(int t=0;t<104;++t){
                if(t==90){e.stop=true;scene.event(e);}
                scene.update(1.f/15,matrix_identity_float4x4);
                float pcm[1024]{};scene.mix(pcm,512,48000);
                for(float v:pcm){demand(std::isfinite(v),"Non-finite sound output");peak=std::max(peak,std::abs(v));}
                if(peak>1.e-6f)break;
            }
            if(peak>1.e-6f)break;
        }
        if(peak>1.e-6f)++heard;else ++quiet;
        std::cout<<"OBJECT_SOUND "<<kind<<" "<<file<<" selected="<<selected<<" layers="<<layers<<" peak="<<peak<<"\n";
    }
    demand(heard>0&&heard+quiet+empty+unavailable==scripts.size(),"Incomplete sound scan");
    std::cout<<"RELEASE "<<mod<<" scripts="<<loopAudit.scripts<<" heard="<<loopAudit.heard
             <<" normal_stuck="<<loopAudit.normal<<" removal_stuck="<<loopAudit.removed<<std::endl;
    demand(!loopAudit.normal&&!loopAudit.removed,"A repeating voice survived release");
    std::cout<<"AUDIOALL "<<mod<<" total="<<scripts.size()<<" audible="<<heard<<" quiet="<<quiet
             <<" empty="<<empty<<" missing="<<unavailable<<" diagnostics="<<diagnostics<<std::endl;
}

// Exercise the actual mounted script, its includes and recordings. Use both
// consumers because an engine and a projectile may share an SSC performance.
static void checkReleaseRecording(const char* root,const std::string& mod,const std::string& path){
    Vfs assets;GameModCatalog::discover(root).activate(mod).mountShared(assets);
    GameplaySoundBank bank;bank.load(assets,path,"");
    const auto& definition=bank.performances.at(canonical(path));
    auto engine=VehicleSoundScript::fromPerformance(definition);
    unsigned tested=0;
    for(const auto& layer:engine.layers){
        if(!layer.loop||!layer.release||!layer.sample||layer.repeatsAfterStop())continue;
        ++tested;
        GameplaySoundScene scene(bank,[]{return 16384;});
        VehicleSoundScene motor({std::make_shared<const VehicleSoundScript>(engine)},[]{return 16384;});
        auto view=matrix_identity_float4x4;
        auto dive=view;dive.columns[2].xyz=V3{0,-1,0};dive.columns[1].xyz=V3{0,0,1};
        GameplaySoundEvent e;e.owner=1;e.performance=path;
        e.controls.engine=1;e.controls.external1=1;e.controls.speed=120;
        std::vector<EngineSoundInput> input(1);
        auto& in=input.front();in.running=true;in.rpm=1;in.velocity=V3{0,-120,0};in.pose=dive;
        const auto find=[&](const auto& voices){
            for(auto& v:voices)if(v.recording==layer.path){
                demand(!v.loop,"Unbounded repeat at release");return true;
            }
            return false;
        };
        const auto pump=[&](){
            scene.update(1.f/15,view);motor.update(1.f/15,input,view);
            auto pair=std::pair{find(scene.audibleSources()),find(motor.audibleSources())};
            float pcm[6400]{};scene.mix(pcm,3200,48000);motor.render(pcm,3200,48000);
            for(auto v:pcm)demand(std::isfinite(v),"Nonfinite release sample");
            return pair;
        };
        for(int i=0;i<2;++i){
            e.stop=false;in.running=true;scene.event(e);
            for(int t=0;t<16;++t)demand(pump()==std::pair{false,false},"Early release");
            e.stop=true;in.running=false;scene.event(e);
            auto start=pump();
            demand(start.first&&start.second,"Both consumers must play the original release sample");
            int last=0;
            for(int t=1;t<=15*20;++t)if(pump()!=std::pair{false,false})last=t;
            demand(last<15*20-1&&!scene.residentPatches()&&!motor.activeVoices(),"Residual release sound");
            std::cout<<"RELEASE_OK "<<layer.path<<" frames="<<layer.sample->mono.size()<<" rate="<<layer.sample->rate
                     <<" pass="<<i+1<<" blocks="<<last+1<<std::endl;
        }
    }
    demand(tested!=0,"Script did not exercise a looped release");
}
