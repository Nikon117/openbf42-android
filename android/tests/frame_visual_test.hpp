// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../match.hpp"
#include <cstdio>
#include <cstring>

namespace mobile {
// Exercise emission, integration and projection on two independent worlds.
// Include behind-camera particles, equal depths and camera reversals.
inline void checkParticleBatches(Match& level,const char* effect){
    using Stage=FrameWorkers::Stage;
    auto& pool=level.workers;
    ParticleScene serial(level.particleData,702),parallel(level.particleData,702);
    auto populate=[&](ParticleScene& scene){
        for(unsigned i=0;i<128;++i){
            auto pose=matrix_identity_float4x4;
            pose.columns[3].xyz={float(i%3)-1,8.f,i%5==1?-20.f:25.f};
            scene.start(i+1,effect,pose);
            scene.visualUpdate(i+1,1.f);
        }
    };
    populate(serial);populate(parallel);
    size_t peak=0,total=0;
    auto bits=[](float a,float b){return !std::memcmp(&a,&b,sizeof(a));};
    for(unsigned i=0;i<75;++i){
        auto camera=matrix_identity_float4x4;
        if(i%7==4){camera.columns[0].x=-1;camera.columns[2].z=-1;}
        auto step=[&](ParticleScene& scene){
            constexpr float dt=1.f/30;
            scene.update(dt,-14.729999542236328f,{1.f,0,-2.f});
            scene.integrateObjects(dt,-14.729999542236328f,{1.f,0,-2.f});
            return scene.sprites(camera);
        };
        auto reference=step(serial);
        auto current=[&]{
            FrameWorkers::Scope scope(pool);
            return step(parallel);
        }();
        demand(serial.activeParticles()==parallel.activeParticles()&&
            serial.activeEmitters()==parallel.activeEmitters(),"Particle lifetime mismatch");
        demand(current.size()==reference.size(),"Particle count mismatch");
        peak=std::max(peak,serial.activeParticles());total+=reference.size();
        for(size_t n=0;n<reference.size();++n){
            const auto& a=reference[n];const auto& b=current[n];
            demand(a.texture==b.texture&&a.streamOwner==b.streamOwner&&
                a.additive==b.additive&&a.inverseSourceAlpha==b.inverseSourceAlpha&&
                a.destinationAlpha==b.destinationAlpha&&bits(a.viewDepth,b.viewDepth)&&
                bits(a.distantRange,b.distantRange),"Particle order/material mismatch");
            for(unsigned j=0;j<3;++j)demand(bits(a.center[j],b.center[j]),"Particle position mismatch");
            for(unsigned j=0;j<4;++j){
                demand(bits(a.color[j],b.color[j]),"Particle color mismatch");
                for(unsigned k=0;k<2;++k)demand(bits(a.offsets[j][k],b.offsets[j][k])&&
                    bits(a.uv[j][k],b.uv[j][k]),"Particle geometry mismatch");
            }
        }
    }
    const auto& s=pool.stats[size_t(Stage::Particles)];
    std::printf("SPRITE_COMPARE effect=%s peak=%zu compared=%zu batches=%llu shared=%llu cores=%u\n",
        effect,peak,total,(unsigned long long)s.batches,(unsigned long long)s.sharedBatches,s.peakCores);
    demand(total>0&&peak>=1536&&(!pool.capacity()||s.batches),"Need a larger effect for this stress test");
}
}
