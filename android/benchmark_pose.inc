// SPDX-License-Identifier: GPL-3.0-or-later
// The game has already drawn the measured frame. Replay that exact work
// on private copies, with a barrier before checking every result.
if(getenv("OB42_POSE_AB")&&g->bots->lastPoseBatch().jobs.size()>=120){
    const auto& input=g->bots->lastPoseBatch().jobs;
    SoldierPoseWorkers pool;
    demand(pool.begin(input.size()),"Insufficient poses or processors for comparison");
    std::vector<SoldierBodyPose> copies[2];
    for(int i=0;i<2;i++){
        copies[i].reserve(input.size());
        for(auto& job:input)copies[i].push_back(*job.body);
    }
    auto a=input;pool.jobs=input;
    for(size_t j=0;j<input.size();++j){
        a[j].body=&copies[0][j];pool.jobs[j].body=&copies[1][j];
    }
    double cpuMs[2]{},elapsed[2]{},processMs[2]{};
    auto process=[](){
        timespec t{};clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&t);
        return t.tv_sec*1000.+t.tv_nsec*.000001;
    };
    size_t matrices=0;
    for(int pass=0;pass<88;++pass){
        // Alternate order to avoid always timing the same path first.
        for(int trial=0;trial<2;++trial){
            int path=(pass&1)^trial;
            auto start=Timer::now();double t=cpuTime(),p=process();
            if(path)pool.evaluate();else for(auto& job:a)job.run();
            if(pass>=8){
                cpuMs[path]+=cpuTime()-t;processMs[path]+=process()-p;
                elapsed[path]+=ms(start,Timer::now());
            }
        }
        for(size_t j=0;j<input.size();++j){
            auto& x=copies[0][j].skeleton().world;
            auto& y=copies[1][j].skeleton().world;
            demand(x.size()==y.size()&&std::memcmp(x.data(),y.data(),x.size()*sizeof(M4))==0,"Pose mismatch");
            matrices+=x.size();
        }
    }
    printf("POSE_AB items=%zu helpers=%u matrices=%zu thread=%.4f/%.4f elapsed=%.4f/%.4f process=%.4f/%.4f\n",
           input.size(),pool.lastWorkers,matrices,cpuMs[0]/80,cpuMs[1]/80,elapsed[0]/80,elapsed[1]/80,processMs[0]/80,processMs[1]/80);
}
if(getenv("OB42_GPU_AB")){
    auto ext=reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    auto result64=reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
    auto extBegin=reinterpret_cast<PFNGLBEGINQUERYEXTPROC>(eglGetProcAddress("glBeginQueryEXT"));
    auto extEnd=reinterpret_cast<PFNGLENDQUERYEXTPROC>(eglGetProcAddress("glEndQueryEXT"));
    auto genQueries=reinterpret_cast<PFNGLGENQUERIESEXTPROC>(eglGetProcAddress("glGenQueriesEXT"));
    auto deleteQueries=reinterpret_cast<PFNGLDELETEQUERIESEXTPROC>(eglGetProcAddress("glDeleteQueriesEXT"));
    GLuint query=0;
    if(ext&&std::strstr(ext,"GL_EXT_disjoint_timer_query")&&result64&&extBegin&&extEnd&&genQueries&&deleteQueries)
        genQueries(1,&query);
    std::vector<unsigned char> pixels[2];
    double elapsed[2]{},gpu[2]{},thread[2]{};
    int valid[2]{};
    size_t hands=0,shared=0;
    for(int pass=0;pass<68;++pass)for(int trial=0;trial<2;++trial){
        int path=(pass&1)^trial;
        scene.enableExtraGpu(path==1);
        if(query)extBegin(GL_TIME_ELAPSED_EXT,query);
        auto begin=Timer::now();
        double t=cpuTime();
        scene.render(d.w,d.h,0);
        auto submit=cpuTime()-t;
        if(path){hands=scene.handVertices;shared=scene.savedMatrices;}
        if(query)extEnd(GL_TIME_ELAPSED_EXT);
        glFinish();
        if(pass>=8){
            elapsed[path]+=ms(begin,Timer::now());thread[path]+=submit;
            if(query){
                GLint disjoint=0;GLuint64 ns=0;
                glGetIntegerv(GL_GPU_DISJOINT_EXT,&disjoint);
                result64(query,GL_QUERY_RESULT,&ns);
                if(!disjoint&&ns&&ns<1000000000){gpu[path]+=ns*.000001;++valid[path];}
            }
        }
        if(pass==7){
            pixels[path].resize(size_t(d.w)*d.h*4);
            glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels[path].data());
        }
    }
    if(query)deleteQueries(1,&query);
    unsigned changed=0;
    for(size_t i=0;i<pixels[0].size();i+=4){
        int high=0;
        for(int j=0;j<3;j++)high=std::max(high,std::abs(int(pixels[0][i+j])-int(pixels[1][i+j])));
        changed+=high>20;
    }
    printf("DRAW_AB hands=%zu reusedMatrices=%zu pixelsOver20=%u thread=%.4f/%.4f elapsed=%.4f/%.4f gpuTimer=%d valid=%d/%d gpu=%.4f/%.4f\n",
        hands,shared,changed,thread[0]/60,thread[1]/60,elapsed[0]/60,elapsed[1]/60,int(query!=0),
        valid[0],valid[1],gpu[0]/std::max(1,valid[0]),gpu[1]/std::max(1,valid[1]));
    demand(changed<size_t(d.w*d.h)/1000&&glGetError()==GL_NO_ERROR,"Render comparison failed");
    scene.enableExtraGpu(true);
}
