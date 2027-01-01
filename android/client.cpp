// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio.hpp"
#include "front.hpp"
#include "game_ui.hpp"
#include <atomic>
#include <future>
#include <jni.h>
#include <android/native_window_jni.h>
namespace mobile {
using Clock=std::chrono::steady_clock;

struct Client {
    Front front;
    Feedback feedback;
    std::unique_ptr<Display> display;
    std::unique_ptr<Painter> paint;
    std::unique_ptr<Match> game;
    std::unique_ptr<GameUI> ui;
    std::shared_ptr<Audio> audio;
    std::unique_ptr<Renderer> scene;
    Controls controls;
    bool playing=false,audioAllowed=false;
    struct Round {
        FrontLevel level;
        FrontMatchSettings settings;
        bool creating;
    };
    std::optional<Round> currentRound;
    std::optional<int> replayGroup;
    struct ParkRequest {unsigned page;std::string code;int kit;};
    std::optional<ParkRequest> requestedPark;
    std::optional<size_t> boardOnSpawn;
    std::string mediaKey,levelMusic;
    std::filesystem::path introMovie;
    double introAge=0;
    void syncMusic(JNIEnv* env,jobject owner,bool loading=false){
        std::string name;
        if(!introMovie.empty()){
            if(paint&&paint->introHasAudio())name=introMovie.string();
        }
        else if(loading||(!playing&&front.page==Page::Loading)){
            name=front.mod.mod().music[1];
            if(front.selected<front.levels.size()){
                const auto& track=front.levels[front.selected].loadMusic;
                if(track)name=*track;
            }
        }
        else if(!playing)name=front.mod.mod().music[0];
        else if(game&&game->world->conquestState()&&!game->world->conquestState()->playing()){
            auto winner=game->world->conquestState()->winner();
            name=front.mod.mod().music[winner?((winner==game->team)?2:3):5];
        }else name=levelMusic;
        auto key=front.mod.mod().id+"\n"+name;
        if(mediaKey==key)return;
        auto path=introMovie.empty()?modMedia(front.mod,name,MediaUse::Music):std::filesystem::path(name);
        LOGI("Music %s %s -> %s",front.mod.mod().id.c_str(),name.c_str(),path.c_str());
        auto method=env->GetMethodID(env->GetObjectClass(owner),"onMusic","(Ljava/lang/String;Z)V");
        auto value=env->NewStringUTF(path.c_str());
        env->CallVoidMethod(owner,method,value,introMovie.empty()?JNI_TRUE:JNI_FALSE);
        env->DeleteLocalRef(value);
        mediaKey=std::move(key);
    }
    SoldierMouseSettings infantry{.25f,false};
    Clock::time_point sampleStart{};
    std::array<float,512> intervals{};
    unsigned frames=0,firstTick=0;
    std::array<bool,256> deployed{};
    unsigned distinct=0;
    float workNanos=0;
    static double threadMillis(){
        timespec t{};clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);
        return t.tv_sec*1000.+t.tv_nsec*.000001;
    }
    void stats(Clock::time_point now,float dt){
        auto& world=*game->world;
        if(!frames){sampleStart=now;firstTick=world.frames();}
        intervals[frames++]=dt*1000.f;
        if(game->bots&&distinct<game->bots->botCount()){
            for(size_t i=0;i<game->bots->botCount()&&i<deployed.size();i++){
                if(!deployed[i]&&game->bots->bot(i).player.alive){deployed[i]=true;++distinct;}
            }
        }
        double seconds=std::chrono::duration<double>(now-sampleStart).count();
        if(seconds<2&&frames<intervals.size())return;
        std::sort(intervals.begin(),intervals.begin()+frames);
        LOGI("Tick %u alive %d bots %u deployed %u fps %.2f simHz %.2f p50 %.2f p95 %.2f p99 %.2f max %.2f",
            world.frames(),int(world.playerState().alive),game->botLives(),distinct,(frames-1)/seconds,
            (world.frames()-firstTick)/seconds,intervals[frames/2],intervals[frames*95/100],
            intervals[frames*99/100],intervals[frames-1]);
        frames=0;
    }
    int quality=1;
    int targetFps=60;
    Clock::time_point last=Clock::now();
    static Front startup(const std::filesystem::path& root){
        std::ifstream in(root/"active-mod.txt");
        std::string id;
        if(std::getline(in,id)&&!id.empty()&&canonical(id)!="bf1942"){
            try{return Front(root,id);}
            catch(const std::exception& e){LOGI("Returning to BF1942: %s",e.what());}
        }
        return Front(root);
    }
    explicit Client(const std::string& path):front(startup(path)){}
    void switchMod(){
        auto id=std::move(front.activate);front.activate.clear();
        auto path=front.mod.dataDirectory();
        front.save();
        Front candidate(path,id);
        candidate.go(Page::Home);candidate.refresh();
        // A failed activation leaves the running world and menus intact.
        feedback.close();releaseRound();
        front=std::move(candidate);
        std::ofstream(path/"active-mod.txt")<<id<<"\n";
        LOGI("Active game %s",id.c_str());
    }
    void detach(){
        if(game)game->workers.setInteractive(false);
        if(audio)audio->setEnabled(false);
        scene.reset();paint.reset();display.reset();
    }
    void attach(JNIEnv* env,jobject surface){
        detach();
        if(!surface)return;
        auto window=ANativeWindow_fromSurface(env,surface);
        demand(window,"Surface unavailable");
        std::unique_ptr<ANativeWindow,decltype(&ANativeWindow_release)> handle(window,ANativeWindow_release);
        display=std::make_unique<Display>();display->open(window);
        paint=std::make_unique<Painter>(*display,front.files,front.lex,front.mod.dataDirectory()/"Media/background.yuv");
        if(game){
            scene=std::make_unique<Renderer>(*game,[](int){});
            scene->setQuality(quality,targetFps);
            if(audio)audio->setEnabled(playing&&audioAllowed);
        }
        last=Clock::now();
    }
    void swap(){
        demand(eglSwapBuffers(display->d,display->s),"Display surface lost");
    }
    void menuFrame(){
        if(front.dirty)front.refresh(ui?&ui->picture:nullptr);
        bool backdrop=front.page==Page::Loading&&front.ready&&scene&&game;
        if(backdrop){
            auto now=Clock::now();
            float dt=std::clamp(std::chrono::duration<float>(now-last).count(),.00001f,.2f);
            last=now;
            controls={};
            game->haptics.enabled=false;
            auto animation=game->startFrame(dt,controls);ui->update(dt);ui->feed.advance(dt);
            scene->render(display->w,display->h,dt,std::move(animation));
            game->finish(dt);
        }
        paint->begin(front.files,{},backdrop);
        paint->paint(front.layout,&front.layout,&front.mod);
        paint->end();
        swap();
    }
    void menu(){
        if(game)game->workers.setInteractive(false);
        playing=false;controls={};
        if(audio)audio->setEnabled(false);
        front.live=bool(game);
        front.go(Page::Home);
    }
    void releaseRound(){
        boardOnSpawn.reset();
        touchModel=nullptr;
        scene.reset();audio.reset();ui.reset();game.reset();
        playing=false;front.live=false;front.ready=false;front.drop=false;
        // A new context drops the previous map's texture and buffer objects.
        if(display){
            paint.reset();
            EGLint id;eglQueryContext(display->d,display->c,EGL_CONFIG_ID,&id);
            EGLint attributes[]={EGL_CONFIG_ID,id,EGL_NONE},count;
            EGLConfig cfg;
            demand(eglChooseConfig(display->d,attributes,&cfg,1,&count)&&count,"Lost EGL config");
            eglMakeCurrent(display->d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
            eglDestroyContext(display->d,display->c);
            display->createContext(cfg);
            demand(display->c&&eglMakeCurrent(display->d,display->s,display->s,display->c),"Cannot reset EGL context");
            paint=std::make_unique<Painter>(*display,front.files,front.lex,front.mod.dataDirectory()/"Media/background.yuv");
        }
    }
    void start(int requestedBots){
        front.load=false;
        if(game)releaseRound();
        auto& l=front.levels.at(front.selected);
        levelMusic=l.backgroundMusic;
        auto match=*front.settings;
        auto group=replayGroup;replayGroup.reset();
        auto park=std::exchange(requestedPark,std::nullopt);
        if(!group&&match.versusAI&&(requestedBots==128||requestedBots==256))match.players=unsigned(requestedBots)+1;
        demand(match.players>=1&&match.players<=(match.versusAI?257u:64u),"Invalid player count");
        unsigned count=match.versusAI?match.players-1:0;
        frames=0;distinct=0;deployed.fill(false);
        LOGI("Start %s, %u bots, %s",l.name.c_str(),count,match.levelScript().c_str());
        auto meter=[&](int stage){
            LOGI("Load stage %d",stage);
            front.percent=stage*10.f;front.dirty=true;
            menuFrame();
        };
        try{
            std::optional<GameModActivation> page;
            if(park){
                demand(l.vehiclePark&&!count,"Cannot request a vehicle outside the park");
                page=front.mod;
                page->trainingPage=park->page;
            }
            const auto dimensions=std::array<uint32_t,2>{uint32_t(display->w),uint32_t(display->h)};
            const auto archive=l.archive;
            const auto team=front.team;
            const auto kit=park?park->kit:1;
            const auto& mod=page?*page:front.mod;
            auto create=[&](const Progress& report){
                return std::make_unique<Match>(archive,team,kit,count,report,&match,&mod,dimensions);
            };
            if(front.dirty)front.refresh(nullptr);
            const bool animated=!front.layout.movies.empty()||
                std::any_of(front.layout.draws.begin(),front.layout.draws.end(),[](const auto& d){
                    return d.texture.size()>=4&&canonical(d.texture.substr(d.texture.size()-4))==".bik";
                });
            if(animated){
                // Only the CPU-side match is built off-thread. Its archives are
                // separate from the menu's. The EGL owner presents the video
                // and consumes progress until the complete match is published.
                menuFrame();
                std::atomic<int> stage{0};
                auto pending=std::async(std::launch::async,[&]{
                    return create([&](int value){stage.store(value,std::memory_order_relaxed);});
                });
                int shown=0;
                while(pending.wait_for(std::chrono::milliseconds(22))!=std::future_status::ready){
                    const int current=stage.load(std::memory_order_relaxed);
                    if(current!=shown){shown=current;meter(shown);}
                    else menuFrame();
                }
                game=pending.get();
                if(stage.load()!=shown)meter(stage.load());
            }else game=create(meter);
            if(park){
                const auto& bays=game->world->parkBays();
                auto at=std::find_if(bays.begin(),bays.end(),[&](const auto& b){return b.code==park->code;});
                demand(at!=bays.end(),"Missing selection in loaded park page");
                boardOnSpawn=size_t(at-bays.begin());
            }
            infantry=SoldierMouseSettings::load(game->assets.text("Settings/Default/Controls/Infantry.con"));
            ui=std::make_unique<GameUI>(*game,front.lex,front.nickname);
            meter(7);
            scene=std::make_unique<Renderer>(*game,[](int){});
            scene->setQuality(quality,targetFps);
            meter(8);
            try{
                audio=std::make_shared<Audio>(*game);
                audio->open(false);
            }catch(const std::exception& e){LOGI("Silent mode: %s",e.what());audio.reset();}
            meter(9);
            front.ready=true;front.dirty=true;last=Clock::now();
            currentRound=Round{l,match,front.creating};
            if(park){
                group=game->world->parkDeployment(front.team);
                demand(group.has_value(),"No active park deployment for the selected team");
            }
            if(group){
                if(*group>0&&game->world->chooseSpawnGroup(*group))
                    ui->spawn.chosenGroup=ui->spawn.submittedGroup=*group;
                if(park)ui->spawn.close();
                front.resume=true;
            }
            LOGI("Briefing ready");
        }catch(...){
            releaseRound();
            front.go(front.creating?Page::CreateGame:Page::InstantBattle);
            throw;
        }
    }
    void input(int type,float x,float y){
        if(!paint)return;
        if(!introMovie.empty()){
            if(type==1||type==3)introMovie.clear();
            return;
        }
        if(type==3){
            if(playing&&ui->responses.wheel.open)ui->responses.wheel.open=false;
            else if(playing)menu();else front.back();
            return;
        }
        auto p=paint->ui.unproject(V2{x*display->w,y*display->h});
        if(!playing){
            if(audioAllowed&&type==1)for(auto& event:front.layout.audioEvents){
                auto& b=event.rectangle;
                if(event.kind==RetailFrontFrame::AudioEvent::Kind::Press&&p.x>=b[0]&&p.x<b[0]+b[2]&&p.y>=b[1]&&p.y<b[1]+b[3]){
                    feedback.play(front.files,event.function);break;
                }
            }
            front.input(p,type);
        }
        else if(ui->responses.wheel.open)ui->responses.pointer(p,type==0);
        else if(ui->spawn.visible||ui->board){
            ui->mouse=p;
            if(type==1){
                if(audioAllowed)for(auto& b:ui->frame.buttons)if(b.contains(p.x,p.y)){feedback.play(front.files,b.action);break;}
                ui->click(p);
            }
        }
    }
    void run(float* io){
        if(!display)return;
        if(!front.activate.empty())switchMod();
        if(audioAllowed)feedback.service();
        quality=std::clamp(int(io[10]),0,2);
        targetFps=std::clamp(int(io[11]),30,240);
        if(scene)scene->setQuality(quality,targetFps);
        if(front.drop)releaseRound();
        if(front.resume&&game){
            front.resume=false;playing=true;front.live=true;
            frames=0;
            controls={};last=Clock::now();
            if(audio)audio->setEnabled(audioAllowed);
            const unsigned fast=game->workers.setInteractive(true);
            LOGI("Frame pool helpers=%u fastCores=%u",game->workers.capacity(),fast);
        }
        if(front.load)start(int(io[12]));
        if(!playing){
            // A direct PC folder contains Bink, while older bundled installs
            // can still use the converted MP4 through Android's VideoView.
            if(front.intro){
                auto path=modIntro(front.mod);
                if(!path.empty()){
                    introMovie=std::move(path);front.intro=false;introAge=0;
                    last=Clock::now();front.input({},0);
                }
            }
            if(!introMovie.empty()){
                auto now=Clock::now();
                introAge+=std::min(.2,std::chrono::duration<double>(now-last).count());
                last=now;
                if(paint->intro(front.files,introMovie,introAge)){
                    swap();return;
                }
                introMovie.clear();
            }
            try{menuFrame();}
            catch(...){if(front.page==Page::Loading)front.back();else front.go(Page::Home);throw;}
            return;
        }
        auto now=Clock::now();
        const float interval=std::chrono::duration<float>(now-last).count();
        const float dt=std::clamp(interval,.00001f,.2f);last=now;
        game->workers.setInteractive(true);
        if(boardOnSpawn&&game->world->playerState().alive){
            size_t bay=*boardOnSpawn;
            boardOnSpawn.reset();
            demand(game->world->visitParkBay(bay),"Could not board the requested park vehicle");
            controls={};touchModel=nullptr;
            LOGI("Park boarding page=%u bay=%s",game->currentPage,game->world->parkBays()[bay].code.c_str());
        }
        if(int(io[5])&1024)ui->enter();
        if(int(io[5])&2048)ui->state.toggleFullscreen();
        if(int(io[5])&4096)ui->board=!ui->board;
        if(int(io[5])&8192)ui->state.toggleZoom();
        if(int(io[5])&16384&&writableCamera())game->world->selectCamera(VehicleCameraCommand::Cycle);
        if((int(io[5])&2097152)&&!ui->spawn.visible&&!ui->board)ui->responses.begin(ui->field.lastAimed);
        if(ui->spawn.visible||ui->board||ui->responses.wheel.open)controls={};
        else{
            auto& world=*game->world;
            int pressed=int(io[5]);
            if(world.driving()&&(pressed&Controls::Gear))world.togglePilotLandingGear();
            const int requested=int(io[29]);
            if(requested>0&&int(io[30])==seatContext()&&world.canSelectSeatNumber(requested))
                controls.seatRequest=requested;
            if(!controls.seatRequest&&(pressed&(Controls::NextSeat|Controls::PreviousSeat)))
                controls.seatRequest=world.nextSeatNumber((pressed&Controls::NextSeat)?1:-1);
            for(size_t i=0;i<controls.sensitivity.size();++i){
                controls.sensitivity[i]=std::clamp(io[13+i],.1f,3.f);
                controls.gyroSensitivity[i]=std::clamp(io[18+i],.1f,3.f);
            }
            controls.infantry=infantry;
            controls.air={front.air.mouseSensitivity,front.air.invert};
            controls.land={front.air.landSeaSensitivity,front.air.landSeaInvert};
            controls.strafe=io[0];controls.forward=io[1];controls.dx+=io[2];controls.dy+=io[3];
            controls.held=int(io[4]);controls.pressed|=int(io[5]);
            controls.gyroX+=io[6];controls.gyroY+=io[7];
            controls.gyroMode=std::clamp(int(io[8]),0,2);
            controls.flightYaw=io[24];controls.flightPitch=io[25];controls.flightReady=io[26]>0;controls.flightRoll=io[27];
            controls.autoCenter=io[28]>0;
            controls.assist=std::clamp(io[9],0.f,1.f);
        }
        try{
            auto cpu=threadMillis();
            game->haptics.enabled=io[23]>0&&!ui->spawn.visible&&!ui->board&&!ui->responses.wheel.open&&game->world->playerState().alive;
            auto animation=game->startFrame(dt,controls);
            auto simulated=Clock::now();
            ui->update(dt);
            ui->feed.advance(dt);
            if(audio)try{audio->update(dt);}catch(std::exception& e){LOGI("Audio update: %s",e.what());}
            auto mixed=Clock::now();
            scene->render(display->w,display->h,dt,std::move(animation));
            // Spread first-view resource work across otherwise idle waiting
            // frames. Never hold a deployment or budget a live player's frame.
            if(!game->world->playerState().alive&&game->world->conquestState()->playing()&&
               Clock::now()-now<std::chrono::duration<double>(.5/targetFps))
                scene->warmDeployment(ui->deploymentGroups,ui->spawn.chosenGroup);
            ui->paint(*paint);
            game->finish(dt);
            auto rendered=Clock::now();
            workNanos=std::chrono::duration<float,std::nano>(rendered-now).count();
            swap();
            auto presented=Clock::now();
            if(presented-now>std::chrono::milliseconds(48)){
                auto ms=[](auto a,auto b){return std::chrono::duration<double,std::milli>(b-a).count();};
                LOGI("Frame %u CPU %.2f wall %.2f simulation %.2f ui_audio %.2f draw %.2f swap %.2f",
                    game->world->frames(),threadMillis()-cpu,ms(now,presented),ms(now,simulated),
                    ms(simulated,mixed),ms(mixed,rendered),ms(rendered,presented));
            }
            stats(now,interval);
            if(ui->result!=ConquestRoundAction::None){
                const bool replay=ui->result==ConquestRoundAction::Replay;
                if(replay){
                    // The player may have browsed a different playlist while
                    // paused. Restore the actual match, including bot count.
                    auto& round=currentRound.value();
                    front.levels={round.level};front.focus=front.selected=0;
                    front.settings=round.settings;front.creating=round.creating;
                    front.team=game->world->playerState().team;
                    replayGroup=ui->spawn.chosenGroup;
                }
                menu();releaseRound();
                if(replay){front.percent=0;front.load=true;front.go(Page::Loading);}
                else currentRound.reset();
            }
        }catch(...){menu();throw;}
    }
    const VehicleModel* touchModel=nullptr;
    size_t touchSeat=SIZE_MAX;
    int equipmentFlags=0;
    bool vehiclePark()const{
        return playing&&game&&currentRound&&currentRound->level.vehiclePark&&
            !game->world->parkBays().empty();
    }
    // Discard delayed touch choices if the vehicle or station has changed.
    int seatContext() const {
        if(!game||!game->world->driving())return 0;
        auto& w=*game->world;
        return int((*w.drivenModel()+1)*32)+std::clamp(w.seatNumber().value_or(0),0,31);
    }
    bool selectParkRow(size_t selection){
        if(!vehiclePark())return false;
        if(!game->directory.empty()){
            if(selection>=game->directory.size())return false;
            const auto& row=game->directory[selection];
            if(row.page!=game->currentPage){
                // Cross-page changes reuse the normal level loader. Dispose
                // the old GL context, physics and audio before the new graph
                // is mounted. Keep no pointers to the departing match.
                requestedPark=ParkRequest{row.page,row.code,game->kit};
                auto& round=*currentRound;
                front.levels={round.level};front.focus=front.selected=0;
                front.settings=round.settings;front.creating=round.creating;
                front.team=game->world->playerState().team;
                replayGroup.reset();
                menu();releaseRound();
                front.percent=0;front.load=true;front.go(Page::Loading);
                return true;
            }
            selection=row.local;
        }
        if(!game->world->visitParkBay(selection))return false;
        controls={};touchModel=nullptr;last=Clock::now();
        return true;
    }
    unsigned seatChoices() const {
        if(!game||!ui||!game->world->driving())return 0;
        unsigned state=0;
        auto& w=*game->world;
        for(const auto& seat:ui->field.seats){
            if(seat.id<0||seat.id>=9)continue;
            state|=1u<<seat.id;
            if(w.canSelectSeatNumber(seat.id+1))state|=1u<<(seat.id+9);
        }
        return state;
    }
    int touchFlags(){
        int park=vehiclePark()?128:0;
        if(!game||!game->world->driving()){
            touchModel=nullptr;
            // Only vehicles carry a bay number. On foot bit 8 reflects the
            // same fall state the simulation tests when consuming a tap.
            return park|(game&&game->soldier->canDeployParachute()?1<<8:0);
        }
        auto& w=*game->world;
        int flags=ui->field.seats.size()>1?1:0;
        const auto& model=w.modelDefinition(*w.drivenModel());
        auto control=*w.occupiedControlNode();
        if(auto notice=w.pilotGearNotice())flags|=(!std::strcmp(notice,"up")?8:!std::strcmp(notice,"down")?16:32);
        if(&model!=touchModel||control!=touchSeat){
            equipmentFlags=hasVerticalControls(w)?2:0;touchModel=&model;touchSeat=control;
            auto& graph=w.dynamics(*w.drivenModel()).graph;
            for(size_t i=0;i<model.nodes.size();++i){
                auto& node=model.nodes[i];
                if(node.type=="landinggear")equipmentFlags|=64;
                if(node.type=="firearms"&&model.componentBinding&&graph.modelIndex.controlOwner(i)==control&&
                   model.componentBinding(model.name.c_str(),node.name.c_str(),"previewcontrol"))equipmentFlags|=4;
            }
        }
        if(park&&(model.spawner.size()==8||model.spawner.size()==9)&&model.spawner.compare(0,4,"park")==0){
            const auto letter=model.spawner[4];
            auto digits=model.spawner.substr(5);
            if(letter>='a'&&letter<='z'&&digits.find_first_not_of("0123456789")==std::string::npos&&
               std::atoi(digits.c_str())<=2047)
                park|=((letter-'a'+1)<<19)|(std::atoi(digits.c_str())<<8);
        }
        return flags|equipmentFlags|park;
    }
    int status(){
        if(front.exit)return -1;
        if(front.intro){front.intro=false;return 4;}
        if(!playing)return front.page==Page::Loading?3:0;
        if(ui->spawn.visible||ui->board||ui->responses.wheel.open)return 1;
        // The original respawn countdown occupies the FPS counter's location.
        if(!game->world->playerState().alive)return 6;
        return game->world->driving()?5:2;
    }
    bool writableCamera() const {return game&&game->world->driving()&&!ui->spawn.visible;}
};
static std::string utf(JNIEnv* env,jstring value){
    const char* p=env->GetStringUTFChars(value,nullptr);
    std::string text=p;env->ReleaseStringUTFChars(value,p);return text;
}
static void fail(JNIEnv* env,const std::exception& e){
    LOGI("Error: %s",e.what());
    if(!env->ExceptionCheck())env->ThrowNew(env->FindClass("java/lang/RuntimeException"),e.what());
}
}
using namespace mobile;
#define JNI(NAME) JNICALL Java_org_openbf42_mobile_GameActivity_##NAME
extern "C" JNIEXPORT jlong JNI(create)(JNIEnv* env,jobject,jstring dir){
    try{return jlong(new Client(utf(env,dir)));}
    catch(const std::exception& e){fail(env,e);return 0;}
}
extern "C" JNIEXPORT void JNI(attach)(JNIEnv* env,jobject,jlong ptr,jobject surface){
    try{reinterpret_cast<Client*>(ptr)->attach(env,surface);}
    catch(const std::exception& e){fail(env,e);}
}
extern "C" JNIEXPORT void JNI(input)(JNIEnv* env,jobject,jlong ptr,jint type,jfloat x,jfloat y){
    try{reinterpret_cast<Client*>(ptr)->input(type,x,y);}
    catch(const std::exception& e){fail(env,e);}
}
extern "C" JNIEXPORT void JNI(submit)(JNIEnv* env,jobject,jlong ptr,jstring value){
    try{reinterpret_cast<Client*>(ptr)->front.submit(utf(env,value));}
    catch(const std::exception& e){fail(env,e);}
}
extern "C" JNIEXPORT void JNI(refreshMods)(JNIEnv* env,jobject,jlong ptr){
    try{
        auto& f=reinterpret_cast<Client*>(ptr)->front;
        if(f.page==Page::CustomGame)f.discover();
    }catch(const std::exception& e){fail(env,e);}
}
// The Java view talks to the world exclusively on the render thread through
// the existing activity event queue. No Activity or JNI references are retained.
extern "C" JNIEXPORT jstring JNI(parkRows)(JNIEnv* env,jobject,jlong ptr){
    try{
        auto& c=*reinterpret_cast<Client*>(ptr);
        if(!c.vehiclePark())return nullptr;
        auto& w=*c.game->world;
        if(w.parkBays().empty()||!w.playerState().alive)return nullptr;
        std::ostringstream rows;
        rows<<c.front.mod.mod().id<<"\t"<<c.currentRound->level.name<<"\n";
        auto status=[&](size_t i){
            if(i==SIZE_MAX)return 4;
            auto live=w.parkVehicle(i);
            return w.parkBays().at(i).initial==SIZE_MAX?0:!live?1:live==w.drivenModel()?3:2;
        };
        auto add=[&](const auto& bay,size_t i){
            rows<<bay.code<<"\t"<<bay.label<<"\t"<<bay.source<<"\t"<<status(i)<<"\t"<<int(bay.airStart)<<"\n";
        };
        if(!c.game->directory.empty()){
            for(const auto& row:c.game->directory)add(row,row.local);
        }else for(size_t i=0;i<w.parkBays().size();++i)add(w.parkBays()[i],i);
        auto data=rows.str();
        // Legacy CON identifiers are byte strings. Only display printable
        // identifiers over JNI; never interpret arbitrary bytes as UTF-8.
        for(char& value:data)if((unsigned char)value>=127||(value<32&&value!='\t'&&value!='\n'))value='?';
        return env->NewStringUTF(data.c_str());
    }catch(const std::exception& e){fail(env,e);return nullptr;}
}
extern "C" JNIEXPORT jboolean JNI(visitBay)(JNIEnv* env,jobject,jlong ptr,jint selection){
    try{
        auto& c=*reinterpret_cast<Client*>(ptr);
        return selection>=0&&c.selectParkRow(size_t(selection))?JNI_TRUE:JNI_FALSE;
    }catch(const std::exception& e){fail(env,e);return JNI_FALSE;}
}
extern "C" JNIEXPORT jint JNI(tick)(JNIEnv* env,jobject owner,jlong ptr,jfloatArray data){
    try{
        float io[31]{};env->GetFloatArrayRegion(data,0,31,io);
        auto& client=*reinterpret_cast<Client*>(ptr);
        if(client.front.load){
            auto method=env->GetMethodID(env->GetObjectClass(owner),"onLoad","()V");
            env->CallVoidMethod(owner,method);
            client.syncMusic(env,owner,true);
        }
        client.run(io);
        if(client.playing){
            const auto& feedback=client.game->haptics.frame;
            float display[]={client.workNanos,float(touchProfile(*client.game->world)),float(client.touchFlags()),
                             feedback.mounted?2.f:feedback.fire?1.f:0.f};
            env->SetFloatArrayRegion(data,0,4,display);
            // The live occupancy scan is needed only during a seat gesture.
            float choices[]={io[29]<0?float(client.seatChoices()):0.f,float(client.seatContext())};
            env->SetFloatArrayRegion(data,29,2,choices);
        }
        client.syncMusic(env,owner);
        auto& front=client.front;
        if(!front.edit.empty()&&!client.playing){
            auto method=env->GetMethodID(env->GetObjectClass(owner),"onEdit","(Ljava/lang/String;IZ)V");
            bool numeric=front.edit!="Profile/ProfileName"&&front.edit!="Options/General/PlayerName"&&front.edit!="Host/Create/ServerName";
            auto text=env->NewStringUTF(front.editText.c_str());
            env->CallVoidMethod(owner,method,text,front.maxChars,numeric);
            env->DeleteLocalRef(text);
        }
        return client.status();
    }catch(const std::exception& e){fail(env,e);return 0;}
}
extern "C" JNIEXPORT jintArray JNI(frameThreads)(JNIEnv* env,jobject,jlong ptr){
    const auto& match=reinterpret_cast<Client*>(ptr)->game;
    if(!match)return nullptr;
    const auto tids=match->workers.threadIds();
    jsize count=0;
    while(count<jsize(tids.size())&&tids[count]>0)++count;
    auto ids=env->NewIntArray(count);
    if(ids)env->SetIntArrayRegion(ids,0,count,tids.data());
    return ids;
}
extern "C" JNIEXPORT void JNI(sound)(JNIEnv*,jobject,jlong ptr,jboolean value){
    auto c=reinterpret_cast<Client*>(ptr);
    c->audioAllowed=value;
    if(!value){
        if(c->game)c->game->workers.setInteractive(false);
        c->feedback.close();c->controls={};
    }
    c->last=Clock::now();
    c->frames=0;
    if(c->audio)c->audio->setEnabled(value&&c->playing);
}
extern "C" JNIEXPORT void JNI(destroy)(JNIEnv*,jobject,jlong ptr){delete reinterpret_cast<Client*>(ptr);}
