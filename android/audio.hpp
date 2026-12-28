// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "match.hpp"
#include "vehicle_engine_audio.hpp"
#include "ambient_audio.hpp"
#include "conquest_object.hpp"
#include "front_feedback.hpp"
#include <aaudio/AAudio.h>
#include <mutex>
#include <array>
#include <cstring>
#include <atomic>
#ifdef OPENBF42_AV_TEST
#include <thread>
#endif
#include <chrono>

namespace mobile {
// Two short blocks supply a fixed look-ahead for stereo peak control.
// The gain at each boundary satisfies both neighbouring blocks, so a
// linear ramp between boundaries is safe for every sample of the block.
class StereoPeakControl {
    static constexpr int maxFrames=256;
    std::array<std::array<float,2*maxFrames>,2> delay{};
    float ceiling[2]={1,1};
    unsigned rate=0;
    int length=0,pos=0,slot=0,hold=0;
    float peak=0,from=1,to=1;
public:
    void reset(){rate=0;}
    void process(float* pcm,int frames,unsigned hz){
        if(hz!=rate){
            rate=hz;length=std::clamp(int(rate/500),1,maxFrames);
            for(auto& block:delay)block.fill(0);
            pos=slot=hold=0;peak=0;from=to=ceiling[0]=ceiling[1]=1;
        }
        for(int i=0;i<frames;++i){
            auto* old=delay[slot].data()+pos*2;
            const float gain=from+(to-from)*(float(pos)/length);
            for(int channel=0;channel<2;++channel){
                float& value=pcm[2*i+channel];
                const float sample=std::isfinite(value)?value:0.f;
                value=old[channel]*gain;
                old[channel]=sample;
                peak=std::max(peak,std::abs(sample));
            }
            if(++pos!=length)continue;
            pos=0;
            ceiling[slot]=peak>.995f?.995f/peak:1.f;
            peak=0;slot^=1;
            float limit=std::min(ceiling[0],ceiling[1]);
            from=to;
            if(limit<from){
                to=limit;hold=int(rate/20);
            }else if(hold>0)hold-=length;
            else{
                // Release gradually, without turning up quiet passages.
                const float release=float(length)/(.25f*rate+length);
                to=std::min(limit,from>.99999f?1.f:from+(1.f-from)*release);
            }
        }
    }
};

// Only the engine thread opens and closes an AAudio stream. A callback
// can mark its own stream for replacement, never tear it down or block.
class AudioOutput {
    AAudioStream* stream=nullptr;
    std::atomic<bool> disconnected{false},started{false};
    using Clock=std::chrono::steady_clock;
    Clock::time_point retry{},check{};
    bool logged=false,loggedSignal=false;
    // Owned by the data callback until the stream has closed. Reserve a
    // short, bounded stretch of actual mixed PCM across simulation updates.
    static constexpr int capacity=1024;
    std::array<float,2*capacity> pending{};
    int ready=0;
    StereoPeakControl peaks;
    std::atomic<bool> audible{false},recoveredError{false};
    static void error(AAudioStream*,void* data,aaudio_result_t){
        static_cast<AudioOutput*>(data)->disconnected.store(true);
    }
public:
    unsigned rate=44100;
    std::atomic<bool> live{false};
    void protect(float* pcm,int frames){peaks.process(pcm,frames,rate);}
    void delivered(const float* samples,int count){
        if(!started.load(std::memory_order_relaxed))started.store(true,std::memory_order_relaxed);
        if(!audible.load(std::memory_order_relaxed)){
            for(int i=0;i<count;++i)if(std::abs(samples[i])>.000001f){
                audible.store(true,std::memory_order_relaxed);break;
            }
        }
    }
#ifdef OPENBF42_AV_TEST
    bool skippedBlock()const{return recoveredError.load();}
#endif
    void mixError(){recoveredError.store(true,std::memory_order_relaxed);}
    template<class Render>
    void fill(float* out,int frames,std::mutex& mutex,Render&& render){
        if(frames<=0)return;
        if(!live.load()){std::fill_n(out,2*frames,0.f);return;}
        const int take=std::min(ready,frames);
        if(take){
            std::copy_n(pending.data(),2*take,out);
            ready-=take;
            if(ready)std::memmove(pending.data(),pending.data()+2*take,2*ready*sizeof(float));
        }
        // Consume the reserve even if another thread is updating the
        // graph. Never wait, replay an old block or advance a cursor twice.
        std::unique_lock<std::mutex> lock(mutex,std::try_to_lock);
        if(lock){
            if(take<frames)render(out+2*take,frames-take);
            const int goal=std::min(capacity,std::max(int(rate/100),2*frames));
            if(ready<goal){
                render(pending.data()+2*ready,goal-ready);
                ready=goal;
            }
        }else if(take<frames){
            std::fill(out+2*take,out+2*frames,0.f);
        }
        delivered(out,frames*2);
    }
    void close(){
        live=false;
        if(stream){AAudioStream_requestStop(stream);AAudioStream_close(stream);stream=nullptr;}
        ready=0;peaks.reset();
        disconnected=false;started=false;logged=false;loggedSignal=false;audible=false;recoveredError=false;retry={};
    }
    void ensure(const char* label,AAudioStream_dataCallback callback,void* context){
        auto now=Clock::now();
        if(stream&&!disconnected.load()){
            if(!logged&&started.load()){LOGI("%s audio callback active %u Hz",label,rate);logged=true;}
            if(!loggedSignal&&audible.load()){LOGI("%s PCM signal active",label);loggedSignal=true;}
            if(now<check)return;
            if(recoveredError.exchange(false))LOGI("%s skipped invalid mix block",label);
            check=now+std::chrono::seconds(1);
            const auto state=AAudioStream_getState(stream);
            if(state==AAUDIO_STREAM_STATE_STARTED&&started.load())return;
            LOGI("%s output inactive, state %d",label,int(state));
        }
        if(now<retry)return;
        close();
        AAudioStreamBuilder* builder=nullptr;
        auto code=AAudio_createStreamBuilder(&builder);
        if(code==AAUDIO_OK){
            AAudioStreamBuilder_setFormat(builder,AAUDIO_FORMAT_PCM_FLOAT);
            AAudioStreamBuilder_setChannelCount(builder,2);
            AAudioStreamBuilder_setDataCallback(builder,callback,context);
            AAudioStreamBuilder_setErrorCallback(builder,error,this);
            code=AAudioStreamBuilder_openStream(builder,&stream);
            AAudioStreamBuilder_delete(builder);
        }
        if(code==AAUDIO_OK){
            int sampleRate=AAudioStream_getSampleRate(stream);
            if(sampleRate>0){rate=unsigned(sampleRate);live=true;code=AAudioStream_requestStart(stream);}
            else code=AAUDIO_ERROR_INVALID_RATE;
        }
        if(code!=AAUDIO_OK){
            close();retry=Clock::now()+std::chrono::milliseconds(750);
            LOGI("%s output retry: %s",label,AAudio_convertResultToText(code));
        }else{
            check=Clock::now()+std::chrono::seconds(2);
            LOGI("%s audio %u Hz stereo",label,rate);
        }
    }
    ~AudioOutput(){close();}
};

// The simulation updates the sound scenes. Only the audio callback
// advances PCM cursors. Its reserve is discarded when the stream closes.
class Audio : public std::enable_shared_from_this<Audio> {
    Match& m;
    SoldierSoundProfile steps;
    std::map<int,SoldierSoundProfile> teams;
    std::unique_ptr<ConquestFlagSounds> flags;
    AnimationRandomStream rng{1};
    std::unique_ptr<AmbientSoundState> ambient;
    VehicleEngineSounds motors;
    std::vector<EngineSoundInput> motorInputs;
    std::unique_ptr<VehicleSoundScene> engines;
    std::unique_ptr<GameplaySoundScene> game;
    AudioOutput output;
    std::mutex mutex;
    bool enabled=false;
    size_t lastLife=SIZE_MAX;
    static constexpr uint64_t actorTag=uint64_t(0xb1)<<56;
    struct ActorAudio {
        uint64_t owner=0;
        const ObjectNode* object=nullptr;
        std::optional<uint32_t> life;
        M4 pose{};
    };
    std::vector<ActorAudio> actors;
    struct MovingSource {uint64_t owner;unsigned updated;};
    std::map<std::pair<uint64_t,size_t>,MovingSource> moving;
    uint64_t nextMoving=uint64_t(0xb2)<<56;
    unsigned lastTick=~0u;
    uint32_t generation=0;

    static aaudio_data_callback_result_t mix(AAudioStream*,void* ctx,void* data,int32_t frames){
        auto& a=*static_cast<Audio*>(ctx);
        a.output.fill(static_cast<float*>(data),frames,a.mutex,[&](float* out,int n){
            try{a.engines->render(out,n,a.output.rate);}catch(...){std::fill_n(out,n*2,0.f);a.output.mixError();}
            try{a.game->mix(out,n,a.output.rate);}catch(...){a.output.mixError();}
            a.output.protect(out,n);
        });
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }
    void play(const GameplaySoundEvent& event){
        std::lock_guard<std::mutex> lock(mutex);
        if(!game->definition().performances.count(canonical(event.performance)))return;
        try{
            game->event(event);
            if(!event.stop&&event.performance=="bf1942/game/heartbeats.ssc"){
                game->modifier0(event.owner,event.controls.engine);game->modifier1(event.owner,event.controls.external1);
            }
        }catch(const std::exception& e){LOGI("Sound event: %s",e.what());}
    }
    void actorSound(size_t slot,uint64_t owner,int team,const SoldierSoundSelection& s,V3 position){
        if(slot>=actors.size()||actors[slot].owner!=owner)return;
        GameplaySoundEvent e;e.owner=owner;e.position=position;
        if(s.stopFalling){
            const auto profile=teams.find(team);
            if(profile!=teams.end()){e.stop=true;e.performance=profile->second.performances[16];play(e);}
        }
        e.stop=false;e.performance=s.performance;e.patches=s.patches;play(e);
    }
    void updateActors(){
        const size_t slots=m.bots?m.bots->botCount():0;
        if(slots<actors.size()){
            std::lock_guard<std::mutex> lock(mutex);
            for(size_t i=slots;i<actors.size();++i)if(actors[i].owner)game->remove(actors[i].owner);
        }
        if(actors.size()!=slots)actors.resize(slots);
        for(size_t i=0;i<actors.size();++i){
            auto& state=actors[i];
            auto& bot=m.bots->bot(i);
            auto* live=bot.soldier();
            auto* object=live&&!live->removed()?&live->state().object:nullptr;
            const auto life=object?live->worldGridObjectId():std::optional<uint32_t>{};
            if(state.object!=object||state.life!=life){
                if(state.owner){
                    std::lock_guard<std::mutex> lock(mutex);
                    game->remove(state.owner);
                }
                state={};state.object=object;state.life=life;
                if(!object)continue;
                int team=bot.player.team;
                auto profile=teams.find(team);if(profile==teams.end())continue;
                state.owner=actorTag|(uint64_t(++generation)<<16)|uint64_t(i);
                live->configureRemoteSounds(profile->second,generation,
                    [weak=weak_from_this(),i,id=state.owner,team](const SoldierSoundSelection& s,V3 at){
                        if(auto a=weak.lock())a->actorSound(i,id,team,s,at);
                    });
            }
            if(object)state.pose=object->worldTransform();
        }
    }
    void movingSources(const std::vector<VehicleProjectileEngineSound>& sounds,unsigned tick){
        for(const auto& source:sounds){
            if(!source.definition)continue;
            auto [it,inserted]=moving.try_emplace(std::make_pair(source.owner,source.node));
            auto& state=it->second;
            if(inserted)state.owner=++nextMoving;
            state.updated=tick;
            for(const auto& script:source.definition->soundScripts){
                if(!game->definition().performances.count(script))continue;
                try{game->sampleEngine(state.owner,script,source.input);}
                catch(const std::exception& e){LOGI("Moving audio %s: %s",script.c_str(),e.what());}
            }
        }
    }
public:
    explicit Audio(Match& match):m(match){}
#ifdef OPENBF42_AV_TEST
    std::vector<SoundVoiceSnapshot> checkVoices(){
        std::lock_guard<std::mutex> lock(mutex);
        auto out=game->audibleSources();auto running=engines->audibleSources();
        out.insert(out.end(),running.begin(),running.end());return out;
    }
    void inspectPlayback(std::ostream& log,unsigned tick){
        std::lock_guard<std::mutex> lock(mutex);
        const auto eye=m.camera.columns[3].xyz;
        log<<"LISTENER "<<tick<<" "<<eye.x<<" "<<eye.y<<" "<<eye.z<<" "<<moving.size()<<" "<<motorInputs.size()<<" "<<game->residentPatches()<<" "<<game->activeVoices()<<"\n";
        for(const auto& voice:engines->audibleSources()){
            const auto& input=motorInputs.at(voice.instance);
            const auto& entry=motors.bindings.at(voice.instance);
            log<<"ENGINE "<<tick<<" "<<entry.model<<" "<<entry.node<<" "<<voice.layer<<" "
               <<std::max(voice.left,voice.right)<<" "<<voice.pitch<<" "<<voice.cursor<<" "<<voice.loop
               <<" "<<input.running<<" "<<input.removed<<" "<<input.attachToListener<<" "
               <<simd_distance(eye,input.position)<<" "<<input.rpm<<" "<<entry.performance<<" "<<voice.recording<<"\n";
        }
        for(const auto& voice:game->audibleSources())
            log<<"SOURCE "<<tick<<" "<<voice.owner<<" "<<voice.patch<<" "<<voice.layer<<" "
               <<std::max(voice.left,voice.right)<<" "<<voice.pitch<<" "<<voice.cursor<<" "<<voice.loop
               <<" "<<voice.performance<<" "<<voice.recording<<"\n";
    }
    size_t recordingIssues()const{return game->definition().issues.size();}
    const GameplaySoundBank& inspectBank()const{return game->definition();}
    void auditSources(std::ostream& out)const{
        demand(!output.skippedBlock(),"Mixer skipped a block");
        out<<"SOURCE_LIVES seen="<<generation<<" slots="<<actors.size()<<" mixed_errors=0\n";
        if(ambient){
            for(auto& warning:ambient->definition().issues)out<<"AMBIENT_ISSUE "<<warning<<"\n";
            out<<"AMBIENT objects="<<ambient->definition().objects.size()
               <<" vehicle_scripts="<<ambient->definition().vehiclePerformances.size()<<"\n";
        }
        for(auto& note:motors.notes)if(note.find("using local engine script")!=std::string::npos)
            out<<"MOTOR_NOTE "<<note<<"\n";
        for(auto& warning:motors.issues)out<<"MOTOR_ISSUE "<<warning<<"\n";
        for(auto& warning:game->definition().issues)out<<"BANK_ISSUE "<<warning<<"\n";
    }
    void checkBlock(float* pcm,int frames,unsigned rate,bool contention=false){
        output.rate=rate;output.live=true;
        if(contention){
            std::lock_guard<std::mutex> hold(mutex);
            std::thread callback([&]{mix(nullptr,this,pcm,frames);});
            callback.join();
        }else mix(nullptr,this,pcm,frames);
    }
    void checkEngines(std::ostream& out,size_t model,int frame){
        for(size_t n=0;n<motors.bindings.size();++n){
            const auto& binding=motors.bindings[n];
            if(binding.model!=model)continue;
            auto& in=motorInputs[n];
            auto inverse=originalRigidInverse(m.camera);
            auto origin=originalTransformPoint(inverse,in.position);
            auto relative=originalTransformDirection(inverse,in.position-m.camera.columns[3].xyz);
            out<<"P "<<frame<<" "<<n<<" "<<origin.x<<" "<<origin.z<<" "<<relative.x<<" "<<relative.z<<"\n";
            out<<"M "<<frame<<" "<<n<<" "<<in.running<<" "<<in.rpm<<" "<<simd_length(in.velocity)
               <<" "<<(in.pose?engineSoundDiveAngle(*in.pose):0)<<" "<<simd_length(in.position-m.camera.columns[3].xyz)<<" "<<in.attachToListener<<" "<<binding.performance<<"\n";
        }
    }
#endif
    void open(bool playNow=true){
        auto bank=std::move(m.soundBank);
        motors.preload(m.assets,m.vehicles,bank);
        motors.bindLive(*m.world);
        steps=SoldierSoundProfile::load(m.assets);
        std::map<int,std::string> languages;
        for(auto& [team,name]:m.world->spawnCatalog().soldierTemplates){
            languages.emplace(team,SoldierVisualDefinition::load(m.assets,name).radioLanguage);
        }
        // Preload the unqualified slots using a language actually in play.
        // Each other team gets its own keys for the translated recordings.
        auto local=languages.find(m.world->playerState().team);
        if(local==languages.end())local=languages.begin();
        const std::string initial=local==languages.end()?"USEnglish":local->second;
        bank.loadSoldier(m.assets,steps,initial);
        for(const auto& [team,lang]:languages){
            auto suffix="@"+canonical(lang);
            auto& sounds=teams[team];sounds=steps;
            if(canonical(lang)!=canonical(initial))for(size_t i=0;i<sounds.performances.size();++i){
                if(i==SoldierSoundProfile::voiceSlot)continue;
                auto& script=sounds.performances[i];
                if(script.empty()||!m.assets.contains(script)||canonical(m.assets.text(script)).find("@language")==std::string::npos)continue;
                bank.load(m.assets,script,lang,script+suffix);script+=suffix;
            }
            const auto& radio=steps.performances[SoldierSoundProfile::voiceSlot];
            if(!radio.empty())bank.load(m.assets,radio,lang,"radio"+suffix);
            bank.load(m.assets,"bf1942/game/gameplay.ssc",lang,"bf1942/game/gameplay.ssc"+suffix);
        }
        bank.load(m.assets,"menu/menuradiosound.ssc","UsEnglish");
        bank.load(m.assets,"bf1942/game/heartbeats.ssc","");
        auto sonar=[&](const VehicleModel& model){
            for(auto& node:model.nodes)if(node.type=="sonarobject")
                for(auto& script:node.soundScripts)bank.load(m.assets,script,"");
        };
        for(auto& v:m.vehicles.vehicles)sonar(v);
        for(auto& entry:m.vehicles.spawnTemplates)sonar(entry.second);
        flags=std::make_unique<ConquestFlagSounds>(ConquestFlagSoundCatalog::load(m.assets,m.vehicles,m.conquest,bank));
        for(auto& [name,w]:m.weapons.weapons)for(auto& s:w.soundScripts)bank.loadWeapon(m.assets,s);
        for(auto& [name,p]:m.weapons.projectiles)for(auto& n:p.model.nodes)
            for(auto& s:n.soundScripts)bank.load(m.assets,s,"");
        try{
            auto catalog=AmbientSoundCatalog::load(m.assets,m.scene,bank,&m.vehicles,languages,m.world->playerState().team);
            ambient=std::make_unique<AmbientSoundState>(std::move(catalog),m.scene);
        }catch(const std::exception& e){LOGI("Environment audio: %s",e.what());}
        auto random=[this]{return rng.next();};
        engines=std::make_unique<VehicleSoundScene>(motors.definitions(),random);
        LOGI("Sound bank: %zu performances, %zu engines",bank.performances.size(),motors.bindings.size());
        game=std::make_unique<GameplaySoundScene>(std::move(bank),random);
        flags->initialize(*game);
        m.world->weaponSound=[weak=weak_from_this()](const GameplaySoundEvent& e){
            if(auto a=weak.lock())a->play(e);
        };
        m.moveSound=[weak=weak_from_this()](uint64_t owner,M4 pose,std::optional<bool> listener){
            if(auto a=weak.lock()){std::lock_guard<std::mutex> lock(a->mutex);a->game->move(owner,pose,listener);}
        };
        setEnabled(playNow);
    }
    void setEnabled(bool value){
        if(enabled==value)return;
        enabled=value;
        if(value)output.ensure("Gameplay",mix,this);
        else output.close();
    }
    void update(float dt){
        if(enabled)output.ensure("Gameplay",mix,this);
        if(lastLife!=m.world->respawns()){
            if(lastLife!=SIZE_MAX){
                std::lock_guard<std::mutex> lock(mutex);
                game->remove((uint64_t(1)<<62)+lastLife);
            }
            lastLife=m.world->respawns();
            if(auto it=teams.find(m.world->playerState().team);it!=teams.end())steps=it->second;
            m.soldier->configureSounds(steps,[weak=weak_from_this()](const SoldierSoundSelection& s){
                if(auto a=weak.lock()){
                    GameplaySoundEvent e;
                    e.owner=(uint64_t(1)<<62)+a->lastLife;
                    e.position=a->m.soldier->state().object.worldPosition();
                    if(s.stopFalling){e.stop=true;e.performance=a->steps.performances[16];a->play(e);}
                    e.stop=false;e.performance=s.performance;e.patches=s.patches;a->play(e);
                }
            });
        }
        const unsigned tick=m.world->frames();
        const bool advanced=tick!=lastTick;
        std::vector<VehicleProjectileEngineSound> local,server;
        if(advanced){
            lastTick=tick;
            updateActors();
            local=m.world->projectileEngineSounds();
            if(m.bots)server=m.bots->projectileEngineSounds();
        }
        size_t previous=motors.bindings.size();
        motors.bindLive(*m.world);
        motors.inputs(*m.world,motorInputs);
        std::lock_guard<std::mutex> lock(mutex);
        for(size_t i=previous;i<motors.bindings.size();++i)engines->append(motors.bindings[i].script);
        engines->update(dt,motorInputs,m.camera);
        if(advanced){
            movingSources(local,tick);movingSources(server,tick);
            for(auto it=moving.begin();it!=moving.end();){
                if(it->second.updated==tick){++it;continue;}
                game->remove(it->second.owner);it=moving.erase(it);
            }
        }
        if(flags)flags->frame(m.camera.columns[3].xyz,*game);
        if(ambient)try{
            ambient->frame(m.camera.columns[3].xyz,*game);
            if(advanced)ambient->frameVehicles(*m.world,*game);
            ambient->sampleRotations(*m.scenery,*game);
            ambient->audio(dt,m.world->environmentSoundEnabled(),*game);
        }catch(const std::exception& e){LOGI("Ambient update: %s",e.what());}
        if(lastLife!=SIZE_MAX&&m.soldier)game->move((uint64_t(1)<<62)+lastLife,m.soldier->state().object.worldPosition());
        game->update(dt,m.camera,[&](uint64_t owner)->std::optional<BoundSoundSource>{
            if((owner>>56)==(actorTag>>56)){
                auto i=size_t(owner&0xffff);
                if(i<actors.size()&&actors[i].owner==owner)return BoundSoundSource{actors[i].pose,{}};
                return {};
            }
            if(auto pose=m.world->sonarSoundPose(owner))return BoundSoundSource{*pose,{}};
            return {};
        });
    }
    ~Audio(){output.close();}
};

// The menu sound graph is independent of a map's lifetime.
struct Feedback {
    std::unique_ptr<GameplaySoundScene> menu;
    AudioOutput output;
    AnimationRandomStream rng{1};
    std::mutex lock;
    static aaudio_data_callback_result_t mix(AAudioStream*,void* ctx,void* data,int32_t n){
        auto& self=*static_cast<Feedback*>(ctx);
        self.output.fill(static_cast<float*>(data),n,self.lock,[&](float* pcm,int frames){
            std::fill_n(pcm,2*frames,0.f);
            try{
                self.menu->update(float(frames)/self.output.rate,matrix_identity_float4x4);
                self.menu->mix(pcm,frames,self.output.rate);
            }catch(...){std::fill_n(pcm,2*frames,0.f);self.output.mixError();}
        });
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }
    void play(Vfs& files,const std::string& action){
        auto patch=frontFeedbackPatch(action);
        if(!patch)return;
        try{
            if(!menu){
                GameplaySoundBank bank;bank.load(files,"menu/menusound.ssc","");
                menu=std::make_unique<GameplaySoundScene>(std::move(bank),[this]{return rng.next();});
            }
            output.ensure("Menu",mix,this);
            GameplaySoundEvent e;e.performance="menu/menusound.ssc";e.patches={*patch};e.attachToListener=true;
            std::lock_guard<std::mutex> guard(lock);menu->event(e);
        }catch(const std::exception& e){LOGI("Menu audio: %s",e.what());}
    }
    void service(){if(menu)output.ensure("Menu",mix,this);}
    void close(){output.close();menu.reset();}
    ~Feedback(){close();}
};
}
