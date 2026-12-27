// SPDX-License-Identifier: GPL-3.0-or-later
// Run both depth-limited animation paths on installed clips, including
// helper tracks and the cached and uncached representations.
if(const auto* clips=std::getenv("OB42_VIEW_CLIPS")){
    const auto* rig=std::getenv("OB42_VIEW_SKELETON");
    const auto base=decodeSkeleton(g->assets.read(rig?rig:"animations/ussoldier.ske"));
    std::istringstream names(clips);
    for(std::string path;names>>path;){
        auto clip=decodeBoneAnimation(g->assets.read(path));
        auto cached=clip;
        size_t quota=16*1024*1024;
        cached.prepare(base,quota);
        size_t end=0,bound=0,checks=0;
        for(size_t i=0;i<clip.channels.size();++i)if(base.find(clip.channels[i].bone)>=0){
            ++bound;end=i;
        }
        demand(bound>0,"No matching clip channels");
        auto equal=[&](const M4& a,const M4& b){
            for(int k=0;k<4;++k)demand(simd::all(a.columns[k]==b.columns[k]),"Channel depth mask mismatch");
        };
        for(int depth:{4,10}){
            auto plain=base,fast=base,reference=base;
            clip.apply(plain,0,1,true,depth|0x10000);
            cached.apply(fast,0,1,true,depth|0x10000);
            // Build an independent frame-zero reference via channel names.
            for(size_t i=0;i<clip.channels.size();++i){
                auto dst=base.find(clip.channels[i].bone);if(dst<0)continue;
                auto at=clip.channels.size()>base.bones.size()?size_t(dst):i;
                if(base.bones.at(at).depth>unsigned(depth))continue;
                auto& local=reference.bones.at(dst).local;
                simd::float4 q;
                for(unsigned c=0;c<4;++c)q[c]=clip.value(i,0,c);
                local=skeletonQuaternionMatrix(q);
                for(unsigned c=0;c<3;++c)local.columns[3][c]=clip.value(i,0,c+4);
            }
            for(size_t bone=0;bone<base.bones.size();++bone){
                equal(reference.bones[bone].local,plain.bones[bone].local);
                equal(reference.bones[bone].local,fast.bones[bone].local);checks+=2;
            }
        }
        auto other=base;
        other.boneIndex.reset();
        std::reverse(other.bones.begin(),other.bones.end());
        auto expected=other;
        // Warm the local frame cache on the original rig first.
        auto warm=base;
        cached.apply(warm,0,1,true);
        cached.apply(warm,0,1,true);
        cached.apply(other,0,1,true);clip.apply(expected,0,1,true);
        for(size_t i=0;i<other.bones.size();++i){
            equal(other.bones[i].local,expected.bones[i].local);++checks;
        }
        std::cout<<"CLIP "<<path<<" bones="<<base.bones.size()<<" channels="<<clip.channels.size()
                 <<" mapped="<<bound<<" final="<<end<<" verified="<<checks<<std::endl;
    }
}