// SPDX-License-Identifier: GPL-3.0-or-later
// Android-only, offscreen A/B test. Optional repeatable movement, fixed game step,
// unchanged list of maps/players. Include GPU work in elapsed time.
#include "front.hpp"
#include "game_ui.hpp"
#define OPENBF42_AV_TEST
#include "audio.hpp"
#include "tests/seat_entry.hpp"
#include "tests/frame_visual_test.hpp"
#include <algorithm>
#include <cstdio>
#include <numeric>
#include <ctime>
#include <cstring>
#include <unistd.h>
#include "benchmark_samples.hpp"
#include "ai_main_clock.hpp"
#include "soldier_pose_workers.hpp"
#include <GLES2/gl2ext.h>

using namespace mobile;
using Timer=std::chrono::steady_clock;
static unsigned calls,triangles;
extern "C" void __real_glDrawElements(GLenum,GLsizei,GLenum,const void*);
extern "C" void __real_glDrawElementsInstanced(GLenum,GLsizei,GLenum,const void*,GLsizei);
extern "C" void __wrap_glDrawElementsInstanced(GLenum mode,GLsizei count,GLenum type,const void* p,GLsizei instances){
    calls++;triangles+=instances*(count/3);__real_glDrawElementsInstanced(mode,count,type,p,instances);
}
extern "C" void __real_glDrawArrays(GLenum,GLint,GLsizei);
extern "C" void __wrap_glDrawElements(GLenum mode,GLsizei count,GLenum type,const void* p){
    calls++;triangles+=count/3;__real_glDrawElements(mode,count,type,p);
}
extern "C" void __wrap_glDrawArrays(GLenum mode,GLint first,GLsizei count){
    calls++;triangles+=count/3;__real_glDrawArrays(mode,first,count);
}
static double ms(Timer::time_point a, Timer::time_point b){return std::chrono::duration<double,std::milli>(b-a).count();}
static double cpuTime(){
    timespec t{};clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);return t.tv_sec*1000.+t.tv_nsec*.000001;
}
// Hash numerical state only. A pointer or an address-dependent order must
// never cause otherwise identical runs to disagree.
struct Snapshot{
    uint64_t hash=14695981039346656037ULL;
    void word(uint32_t n){hash=(hash^n)*1099511628211ULL;}
    void matrix(const M4& m){for(const auto& c:m.columns){uint32_t n[4];std::memcpy(n,&c,sizeof(n));for(auto x:n)word(x);}}
    void record(const Match& g){
        auto& w=*g.world;
        word(w.frames());word(w.playerState().alive);word(g.random.seed);
        matrix(g.camera);
        for(int team=1;team<=2;team++)word(w.conquestState()->tickets()[team]);
        if(g.bots)for(size_t i=0;i<g.bots->botCount();i++){
            auto& b=g.bots->bot(i);word(b.player.id);word(b.player.alive);word(b.player.team);
            if(auto* o=b.controlledObject())matrix(o->worldTransform());
        }
        for(size_t i=0;i<w.modelCount();i++){
            word(w.modelRemoved(i));
            if(!w.modelRemoved(i))matrix(w.modelWorld(i,0));
        }
    }
};
int main(int argc,char** argv){
    if(argc<3)return 2;
    try{
        printf("AI_CLOCK %s\n",getenv("OB42_REPLAY_CLOCK")?"replay":"native");
        Front f(argv[1],argc>6?argv[6]:"bf1942");
        Display d;d.open(nullptr);
        Painter paint(d,f.files,f.lex,"");
        f.go(Page::InstantBattle);
        auto l=std::find_if(f.levels.begin(),f.levels.end(),[&](const auto& x){
            return canonical(x.archive.stem().string())==canonical(argv[2]);
        });
        demand(l!=f.levels.end(),"Unknown level");
        f.focus=f.selected=l-f.levels.begin();
        f.action("Skirmish/StartSkirmish");
        if(argc>10){
            int count=std::stoi(argv[10]);
            demand(count>=0&&count<=256&&bool(count)==f.settings->versusAI,"Invalid bot count for level type");
            f.settings->players=unsigned(count)+1;
        }
        printf("REQUEST bots=%u\n",f.settings->players-1);fflush(stdout);
        auto g=std::make_unique<Match>(l->archive,f.team,1,f.settings->players-1,[](int){},&*f.settings,&f.mod);
        const size_t botCount=g->bots?g->bots->botCount():0;
        demand(botCount==f.settings->players-1,"Truncated roster");
        auto vehicleRoster=[&](const char* phase){
            size_t roots=0,nodes=0;
            for(size_t n=0;n<g->world->modelCount();++n)if(!g->world->modelRemoved(n)){
                const auto& v=g->world->modelDefinition(n);
                nodes+=v.nodes.size();roots+=!v.nodes.empty()&&v.nodes.front().type=="playercontrolobject";
            }
            printf("MODELS %s total=%zu controls=%zu nodes=%zu\n",phase,size_t(g->world->modelCount()),roots,nodes);
        };
        vehicleRoster("start");
        std::set<int> identities{g->world->playerState().id};
        for(size_t i=0;i<botCount;++i)demand(identities.insert(g->bots->bot(i).player.id).second,"Duplicate player id");
        printf("ROSTER bots=%zu ids=%zu\n",botCount,identities.size());fflush(stdout);
        g->workers.enabled=!getenv("OB42_SERIAL_FRAME");
        g->workers.measure=true;
        if(auto text=getenv("OB42_WORKERS"))g->workers.limit=unsigned(std::clamp(atoi(text),0,int(FrameWorkers::maxHelpers)));
        GameUI ui(*g,f.lex,f.nickname);
        std::shared_ptr<Audio> audio;
        std::vector<float> pcm;
        if(getenv("OB42_BENCH_AUDIO")){
            audio=std::make_shared<Audio>(*g);audio->open(false);
            pcm.resize(2*4800);
        }
        std::ofstream soundTrace,recorded;
        if(auto path=getenv("OB42_SOUND_TRACE"))soundTrace.open(path);
        if(auto path=getenv("OB42_SOUND_PCM"))recorded.open(path,std::ios::binary);
        unsigned nextSoundTick=0;
        auto mix=[&](float seconds){
            if(!audio)return;
            audio->update(seconds);
            const int count=int(std::lround(seconds*48000.f));
            audio->checkBlock(pcm.data(),count,48000);
            if(soundTrace.is_open()&&g->world->frames()>=nextSoundTick){
                const auto tick=g->world->frames();
                audio->inspectPlayback(soundTrace,tick);
                nextSoundTick=tick+15;
            }
            if(recorded.is_open()){
                int16_t mono[4800];
                for(int i=0;i<count;++i)
                    mono[i]=int16_t(std::clamp((pcm[2*i]+pcm[2*i+1])*16383.f,-32767.f,32767.f));
                recorded.write(reinterpret_cast<const char*>(mono),count*sizeof(mono[0]));
            }
        };
        Renderer scene(*g,[](int){});
        if(g->bots&&getenv("OB42_SERIAL_POSE"))g->bots->parallelPoses(false);
        if(getenv("OB42_CPU_SKIN"))scene.enableActorGpu(false);
        if(getenv("OB42_SCENE_SINGLE"))scene.enableSceneGpu(false);
        if(getenv("OB42_VEHICLE_SINGLE"))scene.enableVehicleGpu(false);
        printf("RENDER gpu=%d\n",scene.hasActorGpu()&&!getenv("OB42_CPU_SKIN"));
        const int hz=argc>9?atoi(argv[9]):60;
        demand(hz>=30&&hz<=240,"Invalid test cadence");
        if(argc>5)scene.setQuality(atoi(argv[5]),hz);
        Controls keys;
        printf("SCHED fast=%u helpers=%u\n",g->workers.setInteractive(!getenv("OB42_SHARED_CPUS")),g->workers.capacity());
        if(auto name=getenv("OB42_COMPARE_EFFECT")){
            checkParticleBatches(*g,name);
            return 0;
        }
        const auto* initialView=getenv("OB42_DEPLOY_CHECK");
        if(!initialView)ui.spawn.confirm(false);
        std::vector<V3> first(botCount);
        std::set<size_t> spawned,moving;
        unsigned high=0;
        auto observe=[&]{
            unsigned alive=0;
            for(size_t i=0;i<botCount;i++){
                auto& b=g->bots->bot(i);
                if(!b.player.alive||!b.controlledObject())continue;
                ++alive;
                auto pos=b.controlledObject()->worldPosition();
                if(spawned.insert(i).second)first[i]=pos;
                else if(simd_length_squared(first[i]-pos)>.75f*.75f)moving.insert(i);
            }
            high=std::max(high,alive);
        };
        auto deploy=[&]{
            if(g->world->playerState().alive||g->world->playerState().requestedGroup)return;
            for(auto& p:g->world->spawnMenuGroups())if(p.team==g->team&&p.active&&g->world->chooseSpawnGroup(p.id)){
                ui.spawn.close();break;
            }
        };
        if(initialView){
            const bool prepare=std::string(initialView)=="warm";
            demand(prepare||std::string(initialView)=="cold","Use cold or warm for deployment check");
            for(int n=0;n<(argc>8?std::atoi(argv[8]):1000);++n){
                g->frame(1./30,keys);ui.update(1.f/30);mix(1.f/30);g->finish(1.f/30);
            }
            int appeared=-1;
            double maxPrep=0,totalPrep=0;
            for(int n=0;n<1350;n++){
                if(appeared<0&&n>=10&&n%10==0)deploy();
                g->frame(1./30,keys);ui.update(1.f/30);
                if(appeared<0&&g->world->playerState().alive)appeared=n;
                if(n<15||appeared>=0||n%2==0){
                    const int stage=appeared<0?n-100:n-appeared;
                    calls=triangles=0;
                    double first=cpuTime();scene.render(d.w,d.h,1.f/30);
                    double drawn=cpuTime();
                    if(prepare&&appeared<0&&g->world->conquestState()->playing()){
                        scene.warmDeployment(ui.deploymentGroups,ui.spawn.chosenGroup);
                        const double spent=cpuTime()-drawn;
                        totalPrep+=spent;maxPrep=std::max(maxPrep,spent);
                    }
                    const double begin=cpuTime();ui.paint(paint);const double shown=cpuTime();
                    glFinish();
                    if(appeared>=0||n==8){
                        std::vector<uint32_t> rgba(size_t(d.w)*d.h);
                        glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
                        demand(glGetError()==GL_NO_ERROR,"Deployment readback failed");
                        Snapshot image;for(auto pixel:rgba)image.word(pixel);
                        printf("DEPLOY stage=%d tick=%u draw=%.4f ui=%.4f calls=%u tris=%u rgba=%016llx\n",
                            stage,g->world->frames(),drawn-first,shown-begin,calls,triangles,(unsigned long long)image.hash);
                    }
                }
                g->finish(1.f/30);
                if(appeared>=0&&n>=appeared+4)break;
            }
            demand(appeared>=0,"Player was not deployed");
            printf("PREPARED mode=%s peak_ms=%.4f total_ms=%.4f\n",initialView,maxPrep,totalPrep);
            return 0;
        }
        deploy();
        const int profileFrom=getenv("OB42_FROM")?atoi(getenv("OB42_FROM")):710;
        double warmStart=cpuTime(),peakStep=0,waveTime=0;
        for(int n=0;n<(argc>8?std::atoi(argv[8]):852);n++){
            if(n==profileFrom)benchSamples::start();
            double begin=cpuTime();
            g->frame(1./30,keys);ui.update(1.f/30);mix(1.f/30);g->finish(1.f/30);
            double elapsed=cpuTime()-begin;
            if(n>=750&&n<915)waveTime+=elapsed;
            peakStep=std::max(peakStep,elapsed);
            if(n%10==9){observe();deploy();}
            if(n%150==149){printf("WARM tick=%d alive=%u distinct=%zu moving=%zu\n",n+1,g->botLives(),spawned.size(),moving.size());fflush(stdout);}
        }
        printf("WARMCPU total=%.2f wave=%.2f peakStep=%.2f\n",cpuTime()-warmStart,waveTime,peakStep);
        for(int wait=0;!g->world->playerState().alive&&wait<900;wait++){
            if(wait%10==0){observe();deploy();}
            g->frame(1./30,keys);ui.update(1.f/30);mix(1.f/30);g->finish(1.f/30);
        }
        demand(g->world->playerState().alive,"Not deployed");
        const int frames=argc>3?std::max(1,atoi(argv[3])):90;
        const bool freeze=argc>4&&atoi(argv[4]);
        const bool simOnly=argc>7&&std::string(argv[7])=="sim";
        const bool travel=getenv("OB42_BENCH_MOVE");
        if(const char* bay=getenv("OB42_BENCH_BAY")){
            const auto& pads=g->world->parkBays();
            auto at=std::find_if(pads.begin(),pads.end(),[&](const auto& b){return b.code==bay;});
            demand(at!=pads.end()&&g->world->visitParkBay(at-pads.begin()),"Cannot enter benchmark vehicle");
        }
        const auto* requestedVehicle=getenv("OB42_BENCH_VEHICLE");
        if(requestedVehicle){
            auto& w=*g->world;
            demand(travel&&!w.driving()&&w.parkBays().empty(),"Use a live infantry start for vehicle travel");
            auto tick=[&](int command=0,int seat=0){
                Controls action;action.pressed=command;action.seatRequest=seat;
                g->frame(1./30,action);ui.update(1.f/30);g->finish(1.f/30);
            };
            const std::string requested=canonical(requestedVehicle);
            for(size_t id=0;id<w.modelCount()&&!w.driving();++id){
                if(w.modelRemoved(id)||w.modelDestroyed(id)||w.mapVehicleOccupant(id))continue;
                const auto& v=w.modelDefinition(id);
                if(v.name!=requested)continue;
                auto& graph=w.dynamics(id).graph;
                auto door=testEntryDoor(graph);if(!door)continue;
                auto pose=g->soldier->state().object.worldTransform();
                pose.columns[3].xyz=graph.nodes.at(*door)->object.worldPosition();
                g->soldier->relocateLiving(pose);
                tick(Controls::Use);
                demand(!w.driving()||w.drivenModel()==id,"Entered a different vehicle");
                if(!w.driving())for(int n=0;n<33;++n)tick();
            }
            demand(w.driving(),"No unoccupied matching vehicle at measurement start");
            for(int n=0;n<6;++n)tick();
            if(w.canSelectSeatNumber(1)){tick(0,1);for(int n=0;n<6;++n)tick();}
            demand(w.seatNumber()==1,"Missing driver seat");
            printf("DRIVER template=%s seat=1 tick=%u\n",requested.c_str(),w.frames());
        }
        demand(!travel||!freeze,"Movement requires active simulation");
        const float dt=1.f/hz;
        auto location=[&](){return g->world->controlledObjectWorld(*g->soldier).columns[3].xyz;};
        float distance=0,walking=0;
        int liveFrames=0,changing=0,mountedFrames=0;
        const auto tick0=g->world->frames();
        double processStart=0;
        auto processTime=[](){
            timespec ts{};clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&ts);
            return ts.tv_sec*1000.+ts.tv_nsec*.000001;
        };
        Snapshot snapshot;
        const int auditEvery=getenv("OB42_FRAME_CHECK")?std::max(1,atoi(getenv("OB42_FRAME_CHECK"))):0;
        std::vector<uint8_t> pixels;
        double cpuSim=0,cpuScene=0,cpuHud=0;
        std::vector<double> cpu;
        double sim=0,world=0,hud=0,wait=0,draws=0,tris=0;
        std::vector<double> samples;
        // Interleave equal groups of simulation and presentation frames.
        // A keeps the existing body worker path and B uses the full pool.
        struct Timing {
            std::vector<double> main,wall;
            double sim=0,draw=0,process=0;
            unsigned ticks=0;
        } lanes[2];
        const bool compareWorkers=getenv("OB42_WORKER_AB");
        const unsigned baselineStages=1u<<unsigned(FrameWorkers::Stage::Body);
        const unsigned allStages=g->workers.stages;
        const int block=std::max(1,hz/30);
        const int modeMask=getenv("OB42_WORKER_MASK")?std::atoi(getenv("OB42_WORKER_MASK")):int(allStages);
        if(compareWorkers)demand(travel&&!freeze&&hz%30==0,"Worker comparison needs moving integral simulation steps");
        auto eye=g->camera.columns[3];
        const int window=getenv("OB42_WINDOW")?std::max(1,atoi(getenv("OB42_WINDOW"))):0;
        double priorSim=0,priorWorld=0,priorUi=0,priorProcess=0,priorTotal=0;
        float previousTravel=0;
        const int interval=getenv("OB42_DRAW_PERIOD")?std::max(1,atoi(getenv("OB42_DRAW_PERIOD"))):1;
        int firstFrame=0;
        unsigned pictures=0;double drawTime=0,submitTime=0,renderCalls=0,primitives=0,soundTime=0;
        for(int i=-15;i<frames;i++){
            if(i==0&&profileFrom<0)benchSamples::start();
            if(i==0&&getenv("OB42_PROFILE")){
                printf("READY %d\n",getpid());fflush(stdout);usleep(600000);
            }
            const bool alive=travel&&g->world->playerState().alive;
            V3 from{};
            if(travel){
                if(alive)from=location();else deploy();
                // Use ordinary input, including the vehicle controls and the
                // real collisions, never an animated or teleported camera.
                int phase=((i+15)*6/hz)%48;
                keys.forward=phase<39?1.f:-1.f;
                keys.strafe=(phase>=8&&phase<15)?1.f:(phase>=23&&phase<32)?-1.f:0.f;
                keys.dx+=(phase<12||phase>=36?1.f:-1.f)*95.f/hz;
                keys.dy+=(phase%24<12?1.f:-1.f)*9.f/hz;
            }
            if(i==0){g->workers.stats={};processStart=processTime();}
            const int phase=i<0?0:i/block;
            const int lane=(phase^(phase>>1))&1;
            g->workers.stages=compareWorkers&&i>=0&&!lane?baselineStages:unsigned(modeMask);
            const auto firstTick=g->world->frames();
            const double taskStart=compareWorkers?processTime():0.;
            calls=triangles=0;
            auto start=Timer::now();
            double t=cpuTime();
            auto animation=freeze?FrameWorkers::Batch{}:g->startFrame(1./hz,keys);
            if(!freeze)ui.update(dt);
            double u=cpuTime();
            if(!freeze)mix(dt);
            const double afterAudio=audio?cpuTime():u;
            const bool drawFrame=!simOnly&&(i%interval==0||i==frames-1);
            auto a=Timer::now();
            if(drawFrame)scene.render(d.w,d.h,dt,std::move(animation));
            else animation.join();
            double v=cpuTime();
            auto b=Timer::now();
            if(drawFrame)ui.paint(paint);
            if(!freeze)g->finish(dt);
            double x=cpuTime();
            auto c=Timer::now();if(drawFrame)glFinish();auto end=Timer::now();
            if(i<0)continue;
            if(compareWorkers){
                auto& row=lanes[lane];
                row.process+=processTime()-taskStart;
                row.sim+=u-t;row.draw+=v-u;
                row.main.push_back(x-t);row.wall.push_back(ms(start,c));
                row.ticks+=g->world->frames()-firstTick;
            }
            if(drawFrame){++pictures;drawTime+=ms(a,end);submitTime+=v-afterAudio;renderCalls+=calls;primitives+=triangles;}
            soundTime+=afterAudio-u;
            cpuSim+=u-t;cpuScene+=v-afterAudio;cpuHud+=x-v;cpu.push_back(x-t);
            snapshot.record(*g);
            if(auditEvery&&drawFrame&&(i%auditEvery==0||i+1==frames)){
                pixels.resize(size_t(d.w)*d.h*4);
                glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
                demand(glGetError()==GL_NO_ERROR,"Frame check GL error");
                Snapshot image;
                for(size_t j=0;j<pixels.size();j+=4){
                    uint32_t pixel;std::memcpy(&pixel,pixels.data()+j,4);image.word(pixel);
                }
                printf("PIXEL frame=%d rgba=%016llx state=%016llx calls=%u tris=%u\n",i,
                    (unsigned long long)image.hash,(unsigned long long)snapshot.hash,calls,triangles);
            }
            if(alive&&g->world->playerState().alive){
                auto to=location();
                const float delta=simd::length(to-from);
                ++liveFrames;
                if(delta>.001f)++changing;
                distance+=delta;
                if(!g->world->driving())walking+=delta;else ++mountedFrames;
            }
            sim+=ms(start,a);world+=ms(a,b);hud+=ms(b,c);wait+=ms(c,end);
            samples.push_back(ms(start,end));draws+=calls;tris+=triangles;
            if(window&&((i+1)%window==0||i+1==frames)){
                const double process=processTime()-processStart;
                const double total=sim+world+hud+wait;
                auto sorted=std::vector<double>(samples.begin()+firstFrame,samples.end());
                std::sort(sorted.begin(),sorted.end());
                const auto num=sorted.size();
                size_t live=0,rigs=0,spans=0;
                for(size_t k=0;k<g->world->modelCount();++k)if(!g->world->modelRemoved(k)){
                    ++live;
                    if(k<g->rigs.size()){
                        rigs+=g->rigs[k].tracks.size();spans+=g->rigs[k].supports.size();
                    }
                }
                printf("WINDOW frame=%d tick=%u alive=%u models=%zu live=%zu belts=%zu supports=%zu retained=%zu move=%.2f simCPU=%.3f sceneCPU=%.3f finishCPU=%.3f process=%.3f wall=%.3f p95=%.3f p99=%.3f\n",
                    i+1,g->world->frames(),g->botLives(),size_t(g->world->modelCount()),live,rigs,spans,
                    size_t(g->world->retainedSoldiers().size()),distance-previousTravel,(cpuSim-priorSim)/num,
                    (cpuScene-priorWorld)/num,(cpuHud-priorUi)/num,(process-priorProcess)/num,(total-priorTotal)/num,
                    sorted[num*95/100],sorted[num*99/100]);
                if(audio||interval>1){
                    const double count=std::max(1u,pictures);
                    printf("DETAIL tick=%u audio=%.4f draws=%u drawWall=%.3f drawCPU=%.3f calls=%.1f tris=%.1f\n",
                           g->world->frames(),soundTime/num,pictures,drawTime/count,submitTime/count,renderCalls/count,primitives/count);
                    pictures=0;drawTime=submitTime=renderCalls=primitives=soundTime=0;
                }
                fflush(stdout);
                previousTravel=distance;priorSim=cpuSim;priorWorld=cpuScene;priorUi=cpuHud;
                priorProcess=process;priorTotal=total;firstFrame=i+1;
            }
        }
        const double processMs=processTime()-processStart;
        benchSamples::finish();
        if(compareWorkers)for(int i=0;i<2;++i){
            auto& row=lanes[i];auto n=row.main.size();
            demand(n,"Both worker modes must be sampled");
            auto mean=[](const auto& list){return std::accumulate(list.begin(),list.end(),0.)/list.size();};
            std::sort(row.main.begin(),row.main.end());std::sort(row.wall.begin(),row.wall.end());
            printf("ALTERNATE mode=%d frames=%zu ticks=%u main=%.5f sim=%.5f draw=%.5f process=%.5f wall=%.5f p95=%.5f wall95=%.5f\n",
                i,n,row.ticks,mean(row.main),row.sim/n,row.draw/n,row.process/n,mean(row.wall),
                row.main[n*95/100],row.wall[n*95/100]);
        }
        g->workers.stages=allStages;
        vehicleRoster("end");
        constexpr const char* phases[]={"body","animation","vehicle","scenery","archive","texture","grid","particles","layers","plans"};
        static_assert(std::size(phases)==size_t(FrameWorkers::Stage::Count));
        for(size_t i=0;i<std::size(phases);i++){
            const auto& s=g->workers.stats[i];
            printf("PARALLEL stage=%s batches=%llu items=%llu helpers=%llu offloaded=%llu wait_ms=%.4f multi=%llu peak_cores=%u mask=%llx\n",
                phases[i],(unsigned long long)s.batches,(unsigned long long)s.items,(unsigned long long)s.helpers,
                (unsigned long long)s.offloaded,s.waitNs*1e-6/frames,
                (unsigned long long)s.sharedBatches,s.peakCores,(unsigned long long)s.coreMask);
        }
        printf("MOTION enabled=%d aliveFrames=%d changed=%d distance=%.4f foot=%.4f ticks=%u process=%.4f\n",
            int(travel),liveFrames,changing,distance,walking,g->world->frames()-tick0,processMs/frames);
        if(travel)demand(liveFrames>0&&changing>0&&distance>.05f,"Benchmark player did not move");
        if(requestedVehicle||getenv("OB42_BENCH_BAY")){
            printf("MOUNTED frames=%d distance=%.4f\n",mountedFrames,distance-walking);
            demand(mountedFrames>0&&distance-walking>.05f,"No vehicle travel during measurement");
        }
        std::sort(samples.begin(),samples.end());
        printf("POSE workers=%u\n",g->bots?g->bots->poseWorkers():0u);
        printf("INSTANCES parts=%zu batches=%zu sceneryParts=%zu sceneryCalls=%zu\n",
               scene.actorInstances,scene.actorCalls,scene.sceneInstances,scene.sceneCalls);
        observe();
        printf("LIVE bots=%zu alive=%u peak=%u spawned=%zu moving=%zu\n",botCount,g->botLives(),high,spawned.size(),moving.size());
        std::sort(cpu.begin(),cpu.end());
        printf("BENCH %s %s hz=%d visual=%d bots=%zu frames=%d ticks=%u hash=%016llx cpuSim=%.4f cpuScene=%.4f cpuHud=%.4f cpuMean=%.4f cpuP95=%.4f cpuP99=%.4f\n",
            f.mod.mod().id.c_str(),argv[2],hz,int(!simOnly),botCount,frames,g->world->frames(),
            (unsigned long long)snapshot.hash,cpuSim/frames,cpuScene/frames,cpuHud/frames,
            (cpuSim+cpuScene+cpuHud)/frames,cpu[int(.95*frames)],cpu[int(.99*frames)]);
        auto mean=std::accumulate(samples.begin(),samples.end(),0.)/frames;
        printf("%s %dx%d bots=%zu at=%.1f/%.1f frames=%d fixed=%d sim=%.2f submit=%.2f hud=%.2f drain=%.2f ms=%.2f p50=%.2f p95=%.2f fps=%.1f draws=%.0f tris=%.0f\n",
            argv[2],d.w,d.h,botCount,eye.x,eye.z,frames,int(freeze),sim/frames,world/frames,hud/frames,wait/frames,mean,samples[frames/2],samples[int(.95*frames)],1000/mean,draws/frames,tris/frames);
        if(g->bots){
            #include "benchmark_pose.inc"
        }
        if(getenv("OB42_COMPARE")||getenv("OB42_VEHICLE_COMPARE")){
            const bool vehiclesOnly=getenv("OB42_VEHICLE_COMPARE");
            std::vector<unsigned char> ref(size_t(d.w)*d.h*4),test(ref.size());
            auto camera=g->camera;
            std::vector<unsigned char> previous(ref.size());
            for(unsigned view=0;view<4;view++){
                auto x=g->camera.columns[0];g->camera.columns[0]=g->camera.columns[2];g->camera.columns[2]=-x;
                unsigned counts[2]{},primitives[2]{};
                double time[2]{};
                for(int step=vehiclesOnly?-2:0;step<22;step++){
                    int path=step<0?0:(step^(step>>1))&1;
                    if(vehiclesOnly)scene.enableVehicleGpu(path==1);
                    else scene.enableSceneGpu(path==1);
                    calls=triangles=0;
                    double before=cpuTime();
                    scene.render(d.w,d.h,0);
                    double elapsed=cpuTime()-before;
                    glFinish();
                    if(step<0){
                        // The first draw after rotating the observer can
                        // warm textures or select a different visible set.
                        glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,step==-2?previous.data():ref.data());
                        if(step==-1){
                            unsigned n=0;for(size_t i=0;i<ref.size();++i)n+=ref[i]!=previous[i];
                            printf("SCALAR_REPEAT view=%u different=%u\n",view,n);
                            previous=ref;
                        }
                    }else if(step<2){
                        counts[path]=calls;primitives[path]=triangles;
                        glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,(path?test:ref).data());
                        if(vehiclesOnly&&!path)demand(ref==previous,"Scalar redraw was not stable before vehicle comparison");
                    }else time[path]+=elapsed;
                }
                unsigned changed=0;uint64_t sum=0;
                for(size_t i=0;i<ref.size();i+=4){
                    int peak=0;
                    for(int c=0;c<3;c++){
                        int delta=std::abs(ref[i+c]-test[i+c]);peak=std::max(peak,delta);sum+=delta;
                    }
                    if(peak>20)++changed;
                }
                printf("COMPARE view=%u draws=%u/%u triangles=%u/%u cpu=%.3f/%.3f changed=%u mean=%.6f\n",
                    view,counts[0],counts[1],primitives[0],primitives[1],time[0]/10,time[1]/10,changed,
                    double(sum)/(3*d.w*d.h));
                if(vehiclesOnly){
                    unsigned peak=0,channels=0;
                    for(size_t j=0;j<ref.size();++j){
                        const auto delta=unsigned(std::abs(ref[j]-test[j]));
                        peak=std::max(peak,delta);channels+=delta!=0;
                    }
                    printf("VEHICLE_INSTANCING parts=%zu batches=%zu different=%u peak=%u\n",
                           scene.vehicleInstances,scene.vehicleCalls,channels,peak);
                    demand(channels==0&&primitives[0]==primitives[1],"Vehicle RGBA comparison failed");
                }else demand(primitives[0]==primitives[1]&&changed<size_t(d.w*d.h)/100,"Scenery comparison failed");
            }
            g->camera=camera;
        }
    }catch(std::exception& e){fprintf(stderr,"ERROR %s\n",e.what());return 1;}
}
