// SPDX-License-Identifier: GPL-3.0-or-later
#include "skeletal_animation.hpp"
#include "binary.hpp"
#include "collision_transform.hpp"
#include <set>
#include <cstring>
#include <atomic>
#pragma STDC FP_CONTRACT OFF
namespace bf {
namespace {
std::string boneName(Reader& r) {
    auto n=r.u16();demand(n>0&&n<=256,"Invalid skeleton bone name length");r.need(n);
    std::string s(r.bytes.begin()+r.p,r.bytes.begin()+r.p+n);r.p+=n;
    demand(s.back()==0,"Unterminated skeleton bone name");s.pop_back();
    demand(s.find('\0')==std::string::npos,"Embedded skeleton name terminator");
    while(!s.empty()&&s.back()==' ')s.pop_back();return canonical(s);
}
float dotQuaternion(simd::float4 a,simd::float4 b) {
    return std::fma(a.w,b.w,std::fma(a.z,b.z,std::fma(a.x,b.x,a.y*b.y)));
}
float originalSin(float x){return float(std::sin(double(std::clamp(x,-1000.f,1000.f))));}
V3 interpolate(V3 a,V3 b,float t) {
    // 0x883c98..0x883cd8: subtract, multiply, add (no fused operation).
    for(unsigned i=0;i<3;++i){float delta=b[i]-a[i];float scaled=delta*t;a[i]=a[i]+scaled;}return a;
}
}
int SkeletalPose::find(const std::string& name) const {
    if(boneIndex&&boneIndex->size()==bones.size()){
        auto it=boneIndex->find(name);
        if(it==boneIndex->end())it=boneIndex->find(canonical(name));
        return it==boneIndex->end()?-1:it->second;
    }
    auto key=canonical(name);for(size_t i=0;i<bones.size();++i)if(bones[i].name==key)return int(i);return -1;
}
M4 skeletonQuaternionMatrix(simd::float4 q) {
    // BaseQuaternion::toMat 0x80a390. Its signs are the original engine's
    // convention, not simd_quaternion's convention.
    float norm=dotQuaternion(q,q);demand(norm>0&&std::isfinite(norm),"Invalid zero skeleton quaternion");
    float s=2.f/norm,x=s*q.x,y=s*q.y,z=s*q.z;
    float zz=z*q.z,yy=y*q.y,wz=q.w*z,xy=y*q.x,wy=q.w*y,xz=z*q.x,xx=x*q.x,wx=q.w*x,yz=z*q.y;
    M4 m=matrix_identity_float4x4;
    m.columns[0].xyz={1.f-(yy+zz),xy-wz,xz+wy};
    m.columns[1].xyz={xy+wz,1.f-(xx+zz),yz-wx};
    m.columns[2].xyz={xz-wy,yz+wx,1.f-(xx+yy)};return m;
}
simd::float4 skeletonMatrixQuaternion(const M4& m) {
    // BaseQuaternion::fromMat 0x884130: choose the largest diagonal if the
    // trace is nonpositive; preserve tie handling and the engine's signs.
    simd::float4 q;float trace=m.columns[2].z+(m.columns[0].x+m.columns[1].y);
    if(trace>0) {
        float root=float(std::sqrt(double(1.f+trace))),scale=.5f/root;
        q.w=.5f*root;q.x=scale*(m.columns[2].y-m.columns[1].z);
        q.y=scale*(m.columns[0].z-m.columns[2].x);q.z=scale*(m.columns[1].x-m.columns[0].y);
    }else {
        unsigned i=m.columns[1].y>m.columns[0].x?1:0;
        if(m.columns[2].z>m.columns[i][i])i=2;
        unsigned j=(i+1)%3,k=(j+1)%3;
        float root=float(std::sqrt(double(1.f+(m.columns[i][i]-(m.columns[j][j]+m.columns[k][k])))));
        demand(root>0&&std::isfinite(root),"Invalid matrix to skeleton quaternion");
        float scale=.5f/root;q[i]=.5f*root;q.w=scale*(m.columns[k][j]-m.columns[j][k]);
        q[j]=scale*(m.columns[j][i]+m.columns[i][j]);q[k]=scale*(m.columns[k][i]+m.columns[i][k]);
    }
    return q;
}
static BoneAnimation::Arc rotationArc(simd::float4 a,simd::float4 b) {
    float d=dotQuaternion(a,b);bool negative=d<0;
    if(double(negative?1.f+d:1.f-d)>1e-6) {
        float angle=float(std::acos(double(std::clamp(negative?-d:d,-1.f,1.f))));
        return {angle,originalSin(angle),negative};
    }
    return {0,1,negative};
}
static simd::float4 sampleArc(simd::float4 a,simd::float4 b,float t,BoneAnimation::Arc arc) {
    // BaseQuaternion::slerp 0x883cec. Keep the actual phase and the
    // original division and rounding order even for repeated clips.
    float left=1.f-t,right=t;
    const auto [angle,denominator,negative]=arc;
    if(angle!=0){
        left=originalSin(left*angle)/denominator;right=originalSin(t*angle)/denominator;
    }
    simd::float4 out;
    for(unsigned i=0;i<3;++i){float l=a[i]*left,r=b[i]*(negative?-right:right);out[i]=l+r;}
    out.w=negative?std::fma(left,a.w,-(right*b.w)):std::fma(left,a.w,right*b.w);return out;
}
simd::float4 skeletonSlerp(simd::float4 a,simd::float4 b,float t) {
    return sampleArc(a,b,t,rotationArc(a,b));
}
void SkeletalPose::transform(std::optional<M4> root,int maxDepth) {
    // Skeleton::transform0x3b9624, including persistent IK handles.
    world.resize(bones.size());
    for(size_t i=0;i<bones.size();++i) {
        const auto& b=bones[i];demand(b.parent<0||size_t(b.parent)<i,"Skeleton parent must precede child");
        if(b.disabledRoot>=0) {
            demand(size_t(b.disabledRoot)<i,"Disabled skeleton subtree root must precede child");
            world[i]=world[size_t(b.disabledRoot)];continue;
        }
        if(maxDepth>=0&&b.depth>unsigned(maxDepth)) {
            // 0x3b96e0..9718 changes only translation, retaining old axes.
            if(b.parent>=0)world[i].columns[3].xyz=world[size_t(b.parent)].columns[3].xyz;
            continue;
        }
        const auto ik=ikTargets.find(i);
        if(ik!=ikTargets.end())applyIkTwoBoneSolver(i,ik->second.position);
        if(b.parent>=0)world[i]=originalMatrixMultiply(b.local,world[size_t(b.parent)]);
        else world[i]=root?originalMatrixMultiply(b.local,*root):b.local;
        if(b.postAbsolute) {
            auto modified=originalMatrixMultiply(world[i],*b.postAbsolute);
            // Root path0x3b9df8 transforms the whole matrix. Child path
            // 0x3bb184..b608 writes nine axes, then restores composed xyz.
            if(b.parent>=0)modified.columns[3]=world[i].columns[3];
            world[i]=modified;
        }
        // 0x3bb60c..b674 replaces only xyz axes, after post-absolute
        // composition. Translation comes from the solved parent chain.
        if(ik!=ikTargets.end())for(unsigned axis=0;axis<3;++axis)
            world[i].columns[axis].xyz=ik->second.orientation.columns[axis].xyz;
    }
}
void SkeletalPose::removePostAbsoluteTransforms() {
    for(auto& bone:bones)bone.postAbsolute.reset(); // 0x3b8520.
}
void SkeletalPose::disableBoneTree(const std::string& name) {
    if(disabledTree>=0)return; // Only one tree may be disabled until reset.
    const int selected=find(name);demand(selected>=0,"Unknown disabled skeleton bone");
    disabledTree=selected;bones[size_t(selected)].disabledRoot=selected;
    for(size_t i=0;i<bones.size();++i) {
        auto& b=bones[i];demand(b.parent<0||size_t(b.parent)<i,"Skeleton parent must precede child");
        if(b.parent>=0&&bones[size_t(b.parent)].disabledRoot>=0)b.disabledRoot=bones[size_t(b.parent)].disabledRoot;
    }
    bones[size_t(selected)].disabledRoot=-1; // The root itself still animates.
}
void SkeletalPose::resetDisabledBoneTree() {
    if(disabledTree<0)return;
    disabledTree=-1;for(auto& bone:bones)bone.disabledRoot=-1;
}
SkeletalPose decodeSkeleton(const Bytes& bytes) {
    Reader r{bytes};auto version=r.u32();demand(version==1||version==2,"Unsupported skeleton version");
    auto count=r.count(32767);demand(count>0,"Empty skeleton");SkeletalPose result;
    auto index=std::make_shared<SkeletalPose::BoneIndex>();index->reserve(count);result.bones.reserve(count);
    for(unsigned i=0;i<count;++i) {
        SkeletonBone b;b.name=boneName(r);demand(index->emplace(b.name,int(i)).second,"Duplicate skeleton bone");
        auto parent=r.u16();b.parent=parent==0xffff?-1:int(parent);
        demand(b.parent<0||unsigned(b.parent)<i,"Unresolved or cyclic skeleton parent");
        b.depth=b.parent<0?0:result.bones[size_t(b.parent)].depth+1;
        if(version==1)for(unsigned row=0;row<3;++row)for(unsigned col=0;col<4;++col)b.local.columns[col][row]=r.f32();
        else {
            simd::float4 q;for(unsigned a=0;a<4;++a)q[a]=r.f32();b.local=skeletonQuaternionMatrix(q);
            for(unsigned a=0;a<3;++a)b.local.columns[3][a]=r.f32();
        }
        result.bones.push_back(std::move(b));
    }
    result.boneIndex=std::move(index);
    demand(r.p==bytes.size(),"Trailing skeleton data");result.transform();return result;
}
BoneAnimation decodeBoneAnimation(const Bytes& bytes) {
    Reader r{bytes};demand(r.u32()==3,"Unsupported bone animation version");
    unsigned count=r.u16();demand(count>0&&count<=255,"Invalid bone animation channel count");
    BoneAnimation out;out.channels.resize(count);
    for(auto& c:out.channels)c.bone=boneName(r);
    out.frameCount=r.u32();out.precisionBits=r.u8();
    demand(out.frameCount>0&&out.frameCount<=65535&&out.precisionBits>0&&out.precisionBits<=30,"Invalid bone animation header");
    for(auto& c:out.channels) {
        unsigned expected=r.u16(),total=0;
        for(auto& channel:c.values) {
            unsigned n=r.u16();demand(n>=2&&total+n<=expected,"Invalid compressed animation size");
            channel.reserve(n);for(unsigned i=0;i<n;++i)channel.push_back(r.u16());total+=n;
            // Check each compressed span once; GetValue then retains the
            // original per-frame arithmetic without trusting malformed runs.
            size_t offset=0;unsigned frames=0;
            while(offset<channel.size()) {
                unsigned header=channel[offset],span=header&127,skip=header>>8;
                demand(span>0&&skip==((header&128)?2:span+1)&&offset+skip<=channel.size(),"Invalid compressed animation run");
                frames+=span;offset+=skip;
            }
            demand(frames==out.frameCount,"Compressed animation frame count mismatch");
        }
        demand(total==expected,"Bone animation channel sum mismatch");
    }
    demand(r.p==bytes.size(),"Trailing bone animation data");return out;
}
float BoneAnimation::value(size_t bone,unsigned frame,unsigned component) const {
    demand(frame<frameCount&&component<7,"Bone animation sample out of range");
    const auto& values=channels.at(bone).values[component];size_t offset=0;
    while(frame>unsigned((values.at(offset)&127)-1)){frame-=values[offset]&127;offset+=values[offset]>>8;}
    unsigned index=(values[offset]&128)?1:frame+1;
    auto word=values.at(offset+index);int signedValue=word<0x8000?int(word):int(word)-65536;
    float scale=1.f/float((uint32_t(1)<<precisionBits)-1);return scale*float(signedValue);
}
void BoneAnimation::prepare(const SkeletalPose& pose,size_t& availableBytes){
    static std::atomic<uint64_t> nextId{1};
    preparedId=nextId.fetch_add(1,std::memory_order_relaxed);
    preparedRig=pose.boneIndex;
    binding.clear();binding.reserve(channels.size());
    for(const auto& c:channels)binding.push_back(pose.find(c.bone));
    const size_t count=size_t(frameCount)*channels.size();
    if(!samples.empty()||count>availableBytes/sizeof(Sample))return;
    const float precision=1.f/float((uint32_t(1)<<precisionBits)-1);
    samples.resize(count);
    // Runs were validated by decodeBoneAnimation. Expand each one once,
    // retaining the signed conversion and precision of value().
    for(size_t bone=0;bone<channels.size();++bone)for(int c=0;c<7;++c){
        const auto& data=channels[bone].values[c];
        size_t frame=0;
        for(size_t offset=0;offset<data.size();){
            const unsigned header=data[offset],span=header&127;
            demand(span&&frame+span<=frameCount&&(header>>8)>0,"Invalid cached animation span");
            for(unsigned f=0;f<span;++f,++frame){
                const int n=data.at(offset+((header&128)?1:f+1));
                const float x=precision*float(n<32768?n:n-65536);
                auto& sample=samples[frame*channels.size()+bone];
                if(c<4)sample.rotation[c]=x;else sample.position[c-4]=x;
            }
            offset+=header>>8;
        }
        demand(frame==frameCount,"Cached animation frame count mismatch");
    }
    for(size_t i=0;i<count;++i){
        auto& current=samples[i];
        current.next=rotationArc(current.rotation,samples[(i+channels.size())%count].rotation);
    }
    availableBytes-=count*sizeof(Sample);
}
void BoneAnimation::apply(SkeletalPose& pose,float phase,float weight,bool loop,int maxDepth) const {
    demand(std::isfinite(phase)&&std::isfinite(weight),"Nonfinite bone animation phase or weight");
    unsigned first=0,second=0;float fraction=0;
    if(!loop&&phase>1) {
        demand(frameCount>=2,"Single-frame nonloop animation outside recovered interval");
        first=frameCount-2;second=frameCount-1;fraction=1;
    }else if(!loop&&phase<0) {
        demand(frameCount>=2,"Single-frame nonloop animation outside recovered interval");second=1;
    }else {
        double integral;float wrapped=float(std::modf(double(phase),&integral));if(wrapped<0)wrapped+=1;
        float frame=wrapped*float(loop?frameCount:frameCount-1);
        unsigned whole=unsigned(frame);first=whole%frameCount;second=(first+1)%frameCount;fraction=frame-float(whole);
    }
    bool stepped=maxDepth>0&&(maxDepth&0x10000);if(stepped)maxDepth&=~0x10000;
    // Only unblended local matrices are independent of the previous pose.
    // Retain exact sample indices and fraction bits, never quantize time.
    // The generation survives copies and prevents address reuse across maps.
    struct LocalFrame {
        uint64_t id=0;
        unsigned first=0,second=0,bits=0;
        std::vector<M4> matrices;
    };
    LocalFrame* store=nullptr;
    unsigned bits=0;
    // Frame samples are clip-local, but the name-to-bone indices and the
    // set of matrices written into a cached frame are specific to one rig.
    const bool bound=preparedRig&&preparedRig==pose.boneIndex&&preparedRig->size()==pose.bones.size()&&binding.size()==channels.size();
    if(bound&&preparedId&&weight>=1.f&&maxDepth<0&&channels.size()<=64){
        static thread_local std::array<LocalFrame,128> recent;
        std::memcpy(&bits,&fraction,sizeof(bits));
        unsigned hash=(unsigned(preparedId)*16777619u+first)*16777619u+bits;
        auto& frame=recent[(hash*2654435761u)>>25];
        if(frame.id==preparedId&&frame.first==first&&frame.second==second&&frame.bits==bits){
            for(size_t i=0;i<binding.size();++i)
                if(binding[i]>=0)pose.bones[size_t(binding[i])].local=frame.matrices[i];
            return;
        }
        frame.id=0;
        frame.matrices.resize(channels.size());
        store=&frame;
    }
    // Adjacent samples usually share a compressed span. Walk it once for
    // both keyframes, including the loop boundary and constant runs.
    const float precision=1.f/float((uint32_t(1)<<precisionBits)-1);
    auto pair=[&](const std::vector<uint16_t>& data){
        unsigned frame=first;size_t offset=0;
        while(frame>=(data.at(offset)&127u)){
            frame-=data[offset]&127u;offset+=data[offset]>>8;
        }
        auto sample=[&](size_t pos,unsigned f){
            unsigned n=data.at(pos+((data[pos]&128)?1:f+1));
            return precision*float(n<32768?int(n):int(n)-65536);
        };
        const float a=sample(offset,frame);
        if(second==0)return std::pair<float,float>{a,sample(0,0)};
        if(++frame==(data[offset]&127u)){offset+=data[offset]>>8;frame=0;}
        return std::pair<float,float>{a,sample(offset,frame)};
    };
    for(size_t i=0;i<channels.size();++i) {
        int mapped=bound?binding[i]:pose.find(channels[i].bone);
        if(mapped<0)continue;
        // The retail channel-indexed depth test (0x3aa6e8) is well-defined
        // for ordinary clips. Exporters can include additional helper tracks.
        // For a longer clip, use the matched bone for the entire depth mask:
        // a helper at the beginning shifts every subsequent channel.
        if(maxDepth>=0){
            const auto depthIndex=channels.size()>pose.bones.size()?size_t(mapped):i;
            if(pose.bones[depthIndex].depth>unsigned(maxDepth))continue;
        }
        simd::float4 a,b;V3 start,end;
        if(!samples.empty()){
            const auto& x=samples[first*channels.size()+i];const auto& y=samples[second*channels.size()+i];
            a=x.rotation;b=y.rotation;start=x.position;end=y.position;
        }else{
            for(unsigned c=0;c<4;++c){auto v=pair(channels[i].values[c]);a[c]=v.first;b[c]=v.second;}
            for(unsigned c=0;c<3;++c){auto v=pair(channels[i].values[c+4]);start[c]=v.first;end[c]=v.second;}
        }
        auto rotation=stepped?a:samples.empty()?skeletonSlerp(a,b,fraction):
            sampleArc(a,b,fraction,samples[first*channels.size()+i].next);
        auto translation=stepped?start:interpolate(start,end,fraction);
        auto& target=pose.bones[size_t(mapped)].local;
        if(!stepped&&weight<1){rotation=skeletonSlerp(skeletonMatrixQuaternion(target),rotation,weight);translation=interpolate(target.columns[3].xyz,translation,weight);}
        target=skeletonQuaternionMatrix(rotation);target.columns[3].xyz=translation;
        if(store)store->matrices[i]=target;
    }
    if(store){store->first=first;store->second=second;store->bits=bits;store->id=preparedId;}
}
SkinnedMesh::SkinnedMesh(const Mesh& source,TrackSkin definition,const SkeletalPose& pose):mesh(source) {
    auto prepared=std::make_shared<Binding>();prepared->skin=std::move(definition);
    auto& skin=prepared->skin;
    auto& matches=prepared->matches;matches=matchTrackSkin(mesh,skin);
    for(auto& v:skin.vertices)for(auto& influence:v.influences) {
        int mapped=pose.find(skin.boneNames.at(influence.bone));if(mapped<0)throw std::runtime_error("Skin bone missing from skeleton: "+skin.boneNames.at(influence.bone));influence.bone=uint16_t(mapped);
    }
    for(const auto& part:matches)for(int m:part){if(m<0)++unmatchedVertices;else ++matchedVertices;}
    binding_=std::move(prepared);
    demand(matchedVertices>0,"No skeleton skin vertices matched geometry");update(pose);
}
void SkinnedMesh::update(const SkeletalPose& pose,bool firstInfluenceOnly) {
    if(mesh.parts.empty())return;
    const auto& matches=binding_->matches;
    const auto& skin=binding_->skin;
    demand(pose.world.size()==pose.bones.size(),"Skeleton world transforms not computed");
    if(revision_&&lastFirstInfluenceOnly_==firstInfluenceOnly&&lastWorld_.size()==pose.world.size()&&
       std::memcmp(lastWorld_.data(),pose.world.data(),pose.world.size()*sizeof(M4))==0)return;
    auto transform=[&](const TrackInfluence& influence){
        const auto& world=pose.world.at(influence.bone);
        const auto local=influence.local;
#if defined(__ANDROID__) && __has_builtin(__builtin_elementwise_fma)
        // Same y, x, z and translation order as originalTransformPoint.
        // Vectorize across XYZ only, never across bones or animation frames.
        const V3 y=world.columns[1].xyz*local.y;
        const V3 xy=__builtin_elementwise_fma(V3(world.columns[0].xyz),V3(local.x),y);
        return V3(__builtin_elementwise_fma(V3(world.columns[2].xyz),V3(local.z),xy)+world.columns[3].xyz);
#else
        return originalTransformPoint(world,local);
#endif
    };
    for(size_t p=0;p<mesh.parts.size();++p)for(size_t v=0;v<mesh.parts[p].vertices.size();++v) {
        int match=matches[p][v];if(match<0)continue;
        const auto& influences=skin.vertices[size_t(match)].influences;V3 position={0,0,0};
        if(firstInfluenceOnly||influences.size()==1)position=transform(influences[0]);
        else for(auto i=influences.rbegin();i!=influences.rend();++i) {
            auto transformed=transform(*i);
#if defined(__ANDROID__) && __has_builtin(__builtin_elementwise_fma)
            position=__builtin_elementwise_fma(transformed,V3(i->weight),position);
#else
            for(unsigned a=0;a<3;++a)position[a]=std::fma(transformed[a],i->weight,position[a]);
#endif
        }
        mesh.parts[p].vertices[v].position=position;
    }
    lastWorld_=pose.world;lastFirstInfluenceOnly_=firstInfluenceOnly;++revision_;
}
}
