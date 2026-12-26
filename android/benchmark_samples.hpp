// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Optional self-profiling for the standalone benchmark on devices
// without perf events. This file is not linked into the app.
#if (defined(__aarch64__) || defined(__x86_64__)) && defined(__ANDROID__)
#include <dlfcn.h>
#include <sys/time.h>
#include <ucontext.h>
#include <signal.h>
#include <pthread.h>
namespace benchSamples {
constexpr int depth=20,capacity=20000;
static struct Call {uintptr_t addr[depth];} trace[capacity];
static uintptr_t low,high,base;
static volatile sig_atomic_t count;
static int owner;
static struct sigaction oldAction;
static void sample(int,siginfo_t*,void* data){
    if(gettid()!=owner||count>=capacity)return;
    auto& out=trace[count++];
    auto& ctx=static_cast<ucontext_t*>(data)->uc_mcontext;
#if defined(__x86_64__)
    out.addr[0]=uintptr_t(ctx.gregs[REG_RIP]);
    auto fp=uintptr_t(ctx.gregs[REG_RBP]);
    auto sp=std::max(low,uintptr_t(ctx.gregs[REG_RSP]));
#else
    out.addr[0]=ctx.pc;
    auto fp=uintptr_t(ctx.regs[29]);
    auto sp=std::max(low,uintptr_t(ctx.sp));
#endif
    for(int i=1;i<depth;++i){
        if(fp<sp||fp>high-16||(fp&15u)||fp<=low)break;
        auto frame=reinterpret_cast<const uintptr_t*>(fp);
        out.addr[i]=(frame[1]&0x0000ffffffffffffULL)-4;
        sp=fp+16;fp=frame[0];
    }
}
static void start(){
    if(owner||!getenv("OB42_SAMPLE"))return;
    Dl_info info{};
    if(!dladdr(reinterpret_cast<void*>(&sample),&info))return;
    base=uintptr_t(info.dli_fbase);
    pthread_attr_t attr;
    if(pthread_getattr_np(pthread_self(),&attr))return;
    void* begin=nullptr;size_t bytes=0;
    int rc=pthread_attr_getstack(&attr,&begin,&bytes);pthread_attr_destroy(&attr);
    if(rc||!bytes)return;
    low=uintptr_t(begin);high=low+bytes;
    struct sigaction action{};
    action.sa_sigaction=sample;action.sa_flags=SA_RESTART|SA_SIGINFO;sigemptyset(&action.sa_mask);
    if(sigaction(SIGPROF,&action,&oldAction))return;
    owner=gettid();
    const auto* us=getenv("OB42_SAMPLE_US");
    const int micros=us?std::clamp(atoi(us),1000,500000):1000;
    struct itimerval t{{0,micros},{0,micros}};
    setitimer(ITIMER_PROF,&t,nullptr);
}
static void finish(){
    if(!owner)return;
    struct itimerval t{};
    setitimer(ITIMER_PROF,&t,nullptr);
    sigaction(SIGPROF,&oldAction,nullptr);
    if(auto* file=fopen(getenv("OB42_SAMPLE"),"w")){
        for(int n=0;n<count;++n){
            for(auto p:trace[n].addr){
                if(!p)break;
                if(p>=base&&p-base<(1u<<27))fprintf(file,"%lx ",static_cast<unsigned long>(p-base));
            }
            fputc('\n',file);
        }
        fclose(file);
    }
    fprintf(stderr,"SELF_PROFILE samples=%d\n",int(count));
    owner=0;
}
}
#else
namespace benchSamples { static void start(){} static void finish(){} }
#endif
