// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle_tracks.hpp"
#include "binary.hpp"
#include <algorithm>
#include <array>
#include "console_reused_float.hpp"
#pragma STDC FP_CONTRACT OFF
namespace bf {
namespace {
V3 readVector(Reader& r){const float x=r.f32(),y=r.f32(),z=r.f32();return {x,y,z};}
std::string boneName(Reader& r) {
    const size_t n=r.u16();demand(n>0&&n<=256,"Invalid animation bone name length");r.need(n);
    std::string name(r.bytes.begin()+r.p,r.bytes.begin()+r.p+n);r.p+=n;
    demand(name.back()=='\0',"Animation bone name is not terminated");name.pop_back();
    demand(name.find('\0')==std::string::npos,"Embedded animation bone name terminator");
    while(!name.empty()&&name.back()==' ')name.pop_back();return canonical(name);
}
unsigned vertexHash(V3 p) {
    // VertexHashTable::hashValue 0x85d6b0: fmuls 10, fctiwz, sum, &4095.
    std::array<int32_t,3> q{};
    for(unsigned i=0;i<3;++i){float v=p[i]*10.f;demand(std::isfinite(v)&&double(v)>=INT32_MIN&&double(v)<2147483648.,"Track vertex hash out of range");q[i]=int32_t(v);}
    return unsigned(uint32_t(q[0])+uint32_t(q[1])+uint32_t(q[2]))&4095u;
}
V2 speed(const VehicleNode& node) {
    auto it=node.properties.find("setanimatedtexturespeed");if(it==node.properties.end())return {0,0};
    // The registered two-component command reads float, separator, float
    // (0x4eef11..0x4eef33). Any extra vector axis remains unread.
    const auto uv=originalConsoleReusedFloatComponents<2>(it->second,it->first);
    return {uv[0],uv[1]};
}
}
static std::vector<TrackBone> trackSkeleton(const Bytes& bytes,std::vector<M4>* bases) {
    Reader r{bytes};demand(r.u32()==1,"Track skeleton requires recovered matrix version 1");const auto count=r.count(32767);
    demand(count>0,"Empty track skeleton");std::vector<TrackBone> out;out.reserve(count);
    for(uint32_t i=0;i<count;++i) {
        TrackBone bone;bone.name=boneName(r);demand(r.u16()==0xffff,"Track skeleton contains an unrecovered parented bone");
        // Skeleton::Skeleton 0x3b7b4c loads twelve little-endian floats and
        // transposes the serialized 3x4 rows to its native matrix layout.
        auto basis=matrix_identity_float4x4;
        for(unsigned row=0;row<3;++row)for(unsigned col=0;col<4;++col) {
            float value=r.f32();
            demand(std::isfinite(value),"Nonfinite track bind matrix");
            if(col==3)bone.translation[row]=value;
            else basis.columns[col][row]=value;
        }
        if(bases)bases->push_back(basis);
        for(const auto& old:out)demand(old.name!=bone.name,"Duplicate track skeleton bone");out.push_back(std::move(bone));
    }
    demand(r.p==bytes.size(),"Trailing track skeleton data");return out;
}
std::vector<TrackBone> decodeTrackSkeleton(const Bytes& bytes) {
    return trackSkeleton(bytes,nullptr);
}
TrackSkin decodeTrackSkin(const Bytes& bytes) {
    Reader r{bytes};const auto version=r.u32();demand(version==1||version==2,"Unsupported skin version");const auto count=r.count(32767);
    TrackSkin out;out.vertices.reserve(count);
    for(uint32_t i=0;i<count;++i) {
        TrackSkinVertex vertex;vertex.position=readVector(r);const auto countInfluences=r.u8();demand(countInfluences>0,"Skin vertex has no bone");
        std::vector<TrackInfluence> discarded;
        bool full=false;
        for(unsigned j=0;j<countInfluences;++j) {
            TrackInfluence influence;influence.bone=r.u16();influence.weight=r.f32();influence.local=readVector(r);
            if(full)continue;
            // Skin constructor 0x3bbc74..0x3bbe84 retains >=.01 in descending
            // weight order, stops collecting after four, then keeps two.
            if(influence.weight>=.01f) {
                auto at=std::find_if(vertex.influences.begin(),vertex.influences.end(),[&](const auto& old){return old.weight<influence.weight;});
                vertex.influences.insert(at,influence);full=vertex.influences.size()>3;
            }else discarded.push_back(influence);
        }
        if(vertex.influences.empty()) {
            for(auto influence:discarded){influence.weight=1.f/float(countInfluences);vertex.influences.push_back(influence);if(vertex.influences.size()>3)break;}
        }
        if(vertex.influences.size()>2){vertex.influences.resize(2);vertex.influences[0].weight=1.f-vertex.influences[1].weight;}
        out.vertices.push_back(std::move(vertex));
    }
    const auto bones=r.u16();for(unsigned i=0;i<bones;++i)out.boneNames.push_back(boneName(r));
    demand(r.p==bytes.size(),"Trailing track skin data");
    for(const auto& vertex:out.vertices)for(const auto& influence:vertex.influences)demand(influence.bone<out.boneNames.size(),"Skin bone index out of range");
    return out;
}
std::vector<std::vector<int>> matchTrackSkin(const Mesh& mesh,const TrackSkin& skin) {
    std::array<std::vector<int>,4096> buckets;
    for(size_t i=0;i<skin.vertices.size();++i)buckets[vertexHash(skin.vertices[i].position)].push_back(int(i));
    std::vector<std::vector<int>> out;
    for(const auto& part:mesh.parts) {
        out.emplace_back();auto& matches=out.back();matches.reserve(part.vertices.size());
        for(const auto& vertex:part.vertices) {
            const auto h=vertexHash(vertex.position);int match=-1;
            for(const unsigned bucket:{h,(h+4095u)&4095u,(h+1u)&4095u}) {
                for(int candidate:buckets[bucket]) {
                    auto d=vertex.position-skin.vertices[size_t(candidate)].position;
                    // 0x81b250: y*y then fmadd(x,x,...) then fmadd(z,z,...).
                    float squared=std::fma(d.z,d.z,std::fma(d.x,d.x,d.y*d.y));
                    if(squared<0x1.5798ecp-27f){match=candidate;break;} // bits 0x322bcc76.
                }
                if(match>=0)break;
            }
            matches.push_back(match);
        }
    }
    return out;
}
VehicleTrackMesh::VehicleTrackMesh(Vfs& assets,const VehicleModel& model,size_t index,const Mesh& source):node(index),mesh(source) {
    const auto& n=model.nodes.at(node);demand(n.type=="animatedbundle"&&!n.animatedSkin.empty(),"Expected an authored AnimatedBundle track mesh");
    demand(n.properties.count("createskeleton")!=0,"Track has no authored skeleton");
    demand(!n.properties.count("setanimationstate")&&!n.properties.count("addskeletonik")&&!n.properties.count("useskeletonpartasmain"),"Unsupported state-machine or IK track path");
    std::vector<M4> bases;
    bones=trackSkeleton(assets.read(canonical(n.properties.at("createskeleton"))),&bases);
    skin=decodeTrackSkin(assets.read(n.animatedSkin));textureSpeed=speed(n);
    // 0xc6aa4..0xc6abc skips every child override on a count mismatch.
    // Skinning still transforms the authored skeleton and the texture scrolls.
    if(n.animationBoneNodes.size()==bones.size()) {
        for(size_t child:n.animationBoneNodes)demand(child<model.nodes.size()&&model.nodes[child].parent==int(node),"Track bone is not a direct child");
        children=n.animationBoneNodes;
    }
    for(auto& vertex:skin.vertices)for(auto& influence:vertex.influences) {
        const auto& name=skin.boneNames.at(influence.bone);auto found=std::find_if(bones.begin(),bones.end(),[&](const auto& b){return b.name==name;});
        demand(found!=bones.end(),"Track skin bone is missing from skeleton");influence.bone=uint16_t(found-bones.begin());
    }
    // Springs only animate translations. Some exporters retain a rotated
    // or scaled rest basis, others already bake it into each skin vector.
    // Test both representations against every vertex for each bone before
    // baking the basis once. A mirrored donor may use a different pivot.
    if(std::any_of(bases.begin(),bases.end(),[](const auto& b){return !simd_equal(b,matrix_identity_float4x4);})){
        struct Fit {
            V3 offset{};
            bool seen=false;
            float raw=0,baked=0;
        };
        std::vector<Fit> fits(bones.size());
        auto orient=[&](const TrackInfluence& f){
            const auto& b=bases[f.bone];
            return V3(b.columns[0].xyz*f.local.x+b.columns[1].xyz*f.local.y+b.columns[2].xyz*f.local.z);
        };
        for(const auto& v:skin.vertices)for(auto& f:v.influences){
            auto& fit=fits[f.bone];
            auto delta=v.position-f.local;
            if(!fit.seen){fit.offset=delta;fit.seen=true;}
            fit.raw=std::max(fit.raw,simd_distance_squared(delta,fit.offset));
            fit.baked=std::max(fit.baked,simd_distance_squared(v.position,bones[f.bone].translation+orient(f)));
        }
        for(auto& v:skin.vertices)for(auto& f:v.influences){
            auto& fit=fits[f.bone];
            if(fit.baked<=1e-6f)f.local=orient(f);
            else if(fit.raw<=1e-6f)bones[f.bone].translation=fit.offset;
        }
    }
    const bool forced=model.componentBinding&&model.componentBinding(model.name.c_str(),n.name.c_str(),"trackrest");
    const bool detect=model.componentBinding&&model.componentBinding(model.name.c_str(),n.name.c_str(),"tracklayout");
    if(forced||detect){
        // Imported skins may use the opposite longitudinal order. The rest
        // transform is encoded by position - local for a translation bone.
        // Apply only spring travel, never the donor's absolute wheel position.
        std::vector<std::optional<V3>> rest(bones.size());
        for(const auto& v:skin.vertices)for(const auto& f:v.influences)
            if(!rest[f.bone])rest[f.bone]=v.position-f.local;
        auto markers=n.animationBoneNodes;
        if(markers.empty()){
            float nearest=INFINITY;
            for(const auto& sibling:model.nodes){
                if(sibling.parent!=n.parent||sibling.type!="animatedbundle"||!sibling.mesh.empty()||
                   sibling.animationBoneNodes.empty())continue;
                const auto& first=model.nodes.at(sibling.animationBoneNodes.front());
                const auto x=sibling.model.columns[3].x+first.relative.columns[3].x;
                if(float d=std::abs(x-n.model.columns[3].x);d<nearest){
                    markers=sibling.animationBoneNodes;nearest=d;
                }
            }
        }
        // Compare each longitudinal bind position to the matching spring
        // before replacing a valid direct mapping. Ignore suspension height.
        bool mismatch=markers.size()!=bones.size()||n.animationBoneNodes.empty();
        if(!mismatch)for(size_t b=0;b<bones.size();++b)if(rest[b]){
            const auto& ref=model.nodes.at(markers[b]);
            if(ref.type=="spring"&&(
                std::abs(ref.relative.columns[3].z-rest[b]->z*n.meshScale.z)>.05f||
                std::abs(ref.relative.columns[3].x-rest[b]->x*n.meshScale.x)>.05f))
                mismatch=true;
        }
        const bool springs=!markers.empty()&&std::all_of(markers.begin(),markers.end(),[&](size_t i){
            return i<model.nodes.size()&&model.nodes[i].type=="spring";
        });
        // The skeleton can be exported in a different order from the
        // suspension. Pair the entire row once, so no two pivots steal the
        // same wheel. A direct spring reports its current centre in belt
        // space, not travel relative to the unloaded collision position.
        const bool direct=!forced&&springs&&n.animationBoneNodes.size()==bones.size()&&
            std::abs(n.meshScale.y)>.00001f&&std::all_of(rest.begin(),rest.end(),[](const auto& p){return p.has_value();});
        if(direct&&(mismatch||std::abs(n.meshScale.y-1.f)>.00001f)){
            std::vector<size_t> order;
            for(size_t i=0;i<bones.size();++i)order.push_back(i);
            std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){
                return rest[a]->z*n.meshScale.z<rest[b]->z*n.meshScale.z;
            });
            std::stable_sort(markers.begin(),markers.end(),[&](size_t a,size_t b){
                return model.nodes[a].relative.columns[3].z<model.nodes[b].relative.columns[3].z;
            });
            for(size_t i=0;i<order.size();++i){
                auto b=order[i];auto pivot=*rest[b];pivot.y=0;
                bones[b].translation=pivot;
                children[b]=markers[i];
                restBindings.push_back({b,markers[i],pivot,0,1.f/n.meshScale.y});
            }
        }else if(!forced&&children.empty()&&!springs&&std::abs(n.meshScale.y)>.00001f&&
                 std::any_of(markers.begin(),markers.end(),[&](size_t i){return model.nodes.at(i).type=="spring";})&&
                 std::all_of(markers.begin(),markers.end(),[&](size_t i){
                     const auto& type=model.nodes.at(i).type;
                     return type=="spring"||type=="simpleobject";
                 })){
            // A separate bogie bundle can mix suspension springs with fixed
            // return rollers. Resolve against the rest pose in the vehicle
            // frame. A roller directly above a spring shares its Z coordinate
            // but must never receive the motion of the lower wheel.
            for(size_t b=0;b<bones.size();++b)if(rest[b]){
                const auto point=n.model.columns[3].xyz+
                    n.model.columns[0].xyz*(rest[b]->x*n.meshScale.x)+
                    n.model.columns[1].xyz*(rest[b]->y*n.meshScale.y)+
                    n.model.columns[2].xyz*(rest[b]->z*n.meshScale.z);
                float best=INFINITY;
                size_t match=SIZE_MAX;
                for(auto i:markers){
                    const auto& child=model.nodes[i];
                    const float distance=simd_distance_squared(child.model.columns[3].xyz,point);
                    if(distance<best){best=distance;match=i;}
                }
                if(match==SIZE_MAX||model.nodes[match].type!="spring")continue;
                const auto& spring=model.nodes[match];
                restBindings.push_back({b,match,*rest[b],spring.relative.columns[3].y,1.f/n.meshScale.y});
                children.push_back(match);
            }
        }else if(!forced&&mismatch&&springs&&markers.size()>=2&&markers.size()<bones.size()&&
                 std::abs(n.meshScale.y)>.00001f){
            // A belt can have more bind pivots than physical contact points.
            // Interpolate only the *travel* between neighbouring springs in
            // belt space. A parked suspension therefore preserves the rest
            // geometry. Never duplicate a wheel position across several bones.
            std::vector<std::pair<float,size_t>> supports;
            for(auto i:markers){
                const auto delta=model.nodes[i].model.columns[3].xyz-n.model.columns[3].xyz;
                supports.emplace_back(simd_dot(delta,n.model.columns[2].xyz),i);
            }
            std::stable_sort(supports.begin(),supports.end());
            children.clear();
            for(size_t b=0;b<bones.size();++b)if(rest[b]){
                bones[b].translation=*rest[b];
                const float z=rest[b]->z*n.meshScale.z;
                auto right=std::lower_bound(supports.begin(),supports.end(),z,[](const auto& pair,float v){return pair.first<v;});
                auto left=right==supports.begin()?right:std::prev(right);
                if(right==supports.end())right=left;
                auto child=left->second;
                RestBinding binding{b,child,*rest[b],model.nodes[child].relative.columns[3].y,1.f/n.meshScale.y};
                if(right->first>left->first){
                    binding.next=right->second;
                    binding.nextHeight=model.nodes[binding.next].relative.columns[3].y;
                    binding.weight=(z-left->first)/(right->first-left->first);
                }
                restBindings.push_back(binding);
                children.push_back(binding.weight>.5f?binding.next:child);
            }
        }else if(forced||(mismatch&&springs)){
            children.clear();
            for(size_t b=0;b<bones.size();++b)if(rest[b]){
                bones[b].translation=*rest[b];
                float nearest=INFINITY;size_t target=SIZE_MAX;
                for(auto j:markers){
                    const auto& child=model.nodes.at(j);
                    if(child.type!="spring")continue;
                    float dz=std::abs(child.model.columns[3].z-n.model.columns[3].z-rest[b]->z*n.meshScale.z);
                    if(dz<nearest){target=j;nearest=dz;}
                }
                if(target==SIZE_MAX)continue;
                restBindings.push_back({b,target,*rest[b],model.nodes[target].relative.columns[3].y});
                children.push_back(target);
            }
        }
    }
    matches=matchTrackSkin(mesh,skin);
    if(detect&&!children.empty()){
        // A belt export may split the straight strip for UV seams but
        // supply weights only at the axles. Only bridge vertices lying on
        // the same authored rail between two different, singly bound
        // anchors of this mesh. Leave the end sprockets and all unmatched
        // curved sections rigid.
        std::vector<size_t> anchors;
        std::vector<bool> present(bones.size());
        for(const auto& part:matches)for(int id:part)
            if(id>=0)for(auto& w:skin.vertices[id].influences)present.at(w.bone)=true;
        // A mirrored ridge may have a sample only on the other edge in
        // the skin. Accept its transverse partner only after proving that
        // the bone actually belongs to the mesh being deformed.
        for(size_t i=0;i<skin.vertices.size();++i){
            const auto& v=skin.vertices[i];
            if(v.influences.size()==1&&present[v.influences.front().bone])anchors.push_back(i);
        }
        constexpr float tolerance=.0001f;
        // Some strips specify a single driven edge for an entire cleat.
        // Pair its other edge only at the exact height and longitudinal
        // coordinate, within that bone's proven width, with no conflicting
        // driver. Retain the original position relative to the axle.
        std::vector<std::pair<float,float>> width(bones.size(),{INFINITY,-INFINITY});
        for(auto i:anchors){
            const auto& v=skin.vertices[i];
            auto& span=width.at(v.influences.front().bone);
            span.first=std::min(span.first,float(v.position.x));
            span.second=std::max(span.second,float(v.position.x));
        }
        // An exported inner ridge can also lack weights. For a level
        // contact strip, retain the actual transverse section at the lowest
        // pair of each axle. These limits exclude rollers and the return run.
        struct Section {
            float low=INFINITY,high=-INFINITY,left=INFINITY,right=-INFINITY;
            size_t vertex=SIZE_MAX;
        };
        std::vector<Section> sections(bones.size());
        for(auto i:anchors){
            const auto& v=skin.vertices[i];
            auto& s=sections.at(v.influences[0].bone);
            if(v.position.y<s.low){s.low=v.position.y;s.vertex=i;}
        }
        for(auto i:anchors){
            const auto& v=skin.vertices[i];
            auto& s=sections.at(v.influences[0].bone);
            // Upper points can tilt slightly along Z around a sprocket.
            // Reject adjacent cleats whose horizontal separation exceeds
            // the vertical span of this section.
            if(std::abs(v.position.z-skin.vertices[s.vertex].position.z)>v.position.y-s.low+tolerance)continue;
            s.high=std::max(s.high,float(v.position.y));
            if(v.position.y<=s.low+tolerance){
                s.left=std::min(s.left,float(v.position.x));s.right=std::max(s.right,float(v.position.x));
            }
        }
        std::stable_sort(anchors.begin(),anchors.end(),[&](size_t a,size_t b){
            return skin.vertices[a].position.z<skin.vertices[b].position.z;
        });
        for(size_t p=0;p<mesh.parts.size();++p)for(size_t v=0;v<matches[p].size();++v){
            if(matches[p][v]>=0)continue;
            const V3 pos=mesh.parts[p].vertices[v].position;
            auto start=std::lower_bound(anchors.begin(),anchors.end(),pos.z-tolerance,
                [&](size_t i,float z){return skin.vertices[i].position.z<z;});
            const TrackSkinVertex* paired=nullptr;
            for(auto it=start;it!=anchors.end();++it){
                const auto& control=skin.vertices[*it];
                if(control.position.z>pos.z+tolerance)break;
                if(std::abs(control.position.y-pos.y)>tolerance)continue;
                auto b=control.influences.front().bone;
                const auto& span=width[b];
                if(pos.x<span.first-tolerance||pos.x>span.second+tolerance)continue;
                if(paired&&paired->influences.front().bone!=b){paired=nullptr;break;}
                paired=&control;
            }
            if(!paired)continue;
            auto bind=paired->influences.front();
            bind.local+=pos-paired->position;
            matches[p][v]=int(skin.vertices.size());
            skin.vertices.push_back({pos,{bind}});
        }
        std::stable_sort(anchors.begin(),anchors.end(),[&](size_t a,size_t b){
            return skin.vertices[a].position.x<skin.vertices[b].position.x;
        });
        for(size_t p=0;p<mesh.parts.size();++p)for(size_t v=0;v<matches[p].size();++v){
            if(matches[p][v]>=0)continue;
            const auto pos=mesh.parts[p].vertices[v].position;
            auto start=std::lower_bound(anchors.begin(),anchors.end(),pos.x-tolerance,
                [&](size_t i,float x){return skin.vertices[i].position.x<x;});
            const TrackSkinVertex *left=nullptr,*right=nullptr;
            for(auto it=start;it!=anchors.end();++it){
                const auto& a=skin.vertices[*it];
                if(a.position.x>pos.x+tolerance)break;
                if(std::abs(a.position.y-pos.y)>tolerance)continue;
                if(a.position.z<pos.z-tolerance&&(!left||left->position.z<a.position.z))left=&a;
                if(a.position.z>pos.z+tolerance&&(!right||right->position.z>a.position.z))right=&a;
            }
            if(!left||!right){
                // Only interpolate inside two proven parallel sections.
                // Keep each vertex's authored height and lateral offset.
                const Section *before=nullptr,*after=nullptr;
                for(const auto& s:sections){
                    if(s.vertex==SIZE_MAX||s.right<=s.left||s.high<=s.low||
                       pos.x<s.left-tolerance||pos.x>s.right+tolerance||
                       pos.y<s.low-tolerance||pos.y>s.high+tolerance)continue;
                    const auto z=skin.vertices[s.vertex].position.z;
                    if(z<=pos.z+tolerance&&(!before||skin.vertices[before->vertex].position.z<z))before=&s;
                    if(z>=pos.z-tolerance&&(!after||skin.vertices[after->vertex].position.z>z))after=&s;
                }
                if(!before||!after||std::abs(before->low-after->low)>tolerance)continue;
                left=&skin.vertices[before->vertex];right=&skin.vertices[after->vertex];
                if(before==after){
                    auto influence=left->influences.front();
                    influence.local+=pos-left->position;
                    matches[p][v]=int(skin.vertices.size());
                    skin.vertices.push_back({pos,{influence}});
                    continue;
                }
            }
            auto a=left->influences.front(),b=right->influences.front();
            if(a.bone==b.bone||right->position.z-left->position.z<=tolerance)continue;
            float w=(pos.z-left->position.z)/(right->position.z-left->position.z);
            a.local+=pos-left->position;b.local+=pos-right->position;
            a.weight=1.f-w;b.weight=w;
            matches[p][v]=int(skin.vertices.size());
            skin.vertices.push_back({pos,{a,b}});
        }
    }
    for(size_t p=0;p<mesh.parts.size();++p) {
        baseUv.emplace_back();for(size_t v=0;v<mesh.parts[p].vertices.size();++v) {
            if(matches[p][v]>=0)++matchedVertices;else ++unmatchedVertices;
            baseUv.back().push_back(mesh.parts[p].vertices[v].uv);
        }
    }
    demand(matchedVertices>0,"No track skin vertices matched original geometry");updatePose(model);
    // An AnimatedBundle can also be an engine-driven prop, with the
    // visual clock from its object script. Use measured
    // travel only for spring-driven belts and tank engine strips.
    auto spring=[&](size_t index){return index<model.nodes.size()&&model.nodes[index].type=="spring";};
    groundDriven=std::any_of(children.begin(),children.end(),spring)||
        std::any_of(restBindings.begin(),restBindings.end(),[&](const RestBinding& b){return spring(b.node)||spring(b.next);});
    if(!groundDriven&&n.parent>=0){
        const auto& parent=model.nodes[size_t(n.parent)];
        auto kind=parent.properties.find("setenginetype");
        groundDriven=parent.type=="engine"&&kind!=parent.properties.end()&&canonical(kind->second)=="c_ettank";
    }
    if(groundDriven)measureBands(n);
}
std::map<size_t,std::vector<V3>> VehicleTrackMesh::treadSupports(const VehicleModel& model)const{
    // Evaluate the selected binding once at rest. Only vertices influenced
    // by a spring belong to its tread, never the fixed return run or hull.
    const auto& band=model.nodes.at(node);
    std::vector<size_t> drivers(bones.size(),SIZE_MAX);
    if(restBindings.empty())for(size_t b=0;b<children.size();++b)drivers.at(b)=children[b];
    else for(const auto& binding:restBindings)
        drivers.at(binding.bone)=binding.weight>.5f?binding.next:binding.node;
    std::map<size_t,std::vector<V3>> supports;
    for(size_t p=0;p<mesh.parts.size();++p)for(size_t v=0;v<mesh.parts[p].vertices.size();++v){
        const int match=matches[p][v];
        if(match<0)continue;
        const auto local=mesh.parts[p].vertices[v].position*band.meshScale;
        const auto point=band.model.columns[3].xyz+band.model.columns[0].xyz*local.x+
                         band.model.columns[1].xyz*local.y+band.model.columns[2].xyz*local.z;
        for(const auto& weight:skin.vertices[size_t(match)].influences){
            const auto driver=drivers.at(weight.bone);
            if(driver==SIZE_MAX||weight.weight<=0)continue;
            const auto& spring=model.nodes.at(driver);
            if(spring.type!="spring"||spring.parent<0)continue;
            const auto& basis=model.nodes.at(size_t(spring.parent)).model;
            const V3 d=spring.model.columns[3].xyz-point;
            const V3 extent{simd_dot(d,basis.columns[0].xyz),simd_dot(d,basis.columns[1].xyz),
                            simd_dot(d,basis.columns[2].xyz)};
            if(!(extent.y>0)||!simd::all(simd::isfinite(extent)))continue;
            auto& samples=supports[driver];
            if(std::none_of(samples.begin(),samples.end(),[&](V3 v){
                return simd_distance_squared(v,extent)<1.e-10f;
            }))samples.push_back(extent);
        }
    }
    return supports;
}
void VehicleTrackMesh::updatePose(const VehicleModel& model) {
    updatePose([&](size_t child){return model.nodes.at(child).relative;});
}
void VehicleTrackMesh::updatePose(const LocalTransform& local) {
    if(samplePose(local))Update{this,true,false}.run();
}
bool VehicleTrackMesh::samplePose(const LocalTransform& local){
    // AnimatedBundle::updateAnimations 0xc6b4c..0xc6bf8 explicitly replaces
    // the wheel basis with identity. useAsBone/origin offsets affect authored
    // skeleton/skin construction, not this runtime child-translation copy.
    bool changed=poseRevision==0;
    if(!restBindings.empty()){
        for(auto& binding:restBindings){
            float moved=local(binding.node).columns[3].y-binding.originalHeight;
            if(binding.next!=SIZE_MAX){
                const float other=local(binding.next).columns[3].y-binding.nextHeight;
                moved=std::fma(binding.weight,other-moved,moved);
            }
            const float y=binding.pivot.y+moved*binding.heightScale;
            changed|=bones[binding.bone].translation.y!=y;
            bones[binding.bone].translation.y=y;
        }
    }else for(size_t i=0;i<children.size();++i){
        const V3 translation=local(children[i]).columns[3].xyz;
        changed|=simd::any(bones[i].translation!=translation);
        bones[i].translation=translation;
    }
    if(changed){++poseRevision;++vertexRevision;}
    return changed;
}
void VehicleTrackMesh::deform(size_t p,size_t begin,size_t end){
    for(size_t v=begin;v<end;++v) {
        const int match=matches[p][v];if(match<0)continue;
        const auto& influences=skin.vertices[size_t(match)].influences;V3 position={0,0,0};
        if(influences.size()==1)position=influences[0].local+bones[influences[0].bone].translation;
        else for(auto i=influences.rbegin();i!=influences.rend();++i) {
            const auto value=i->local+bones[i->bone].translation;
            for(unsigned axis=0;axis<3;++axis)position[axis]=std::fma(value[axis],i->weight,position[axis]);
        }
        mesh.parts[p].vertices[v].position=position;
    }
}
void VehicleTrackMesh::update(const VehicleModel& model,float differentialRpm,float ratio) {
    update([&](size_t child){return model.nodes.at(child).relative;},differentialRpm,ratio);
}
// Many exporters leave both bundle origins on the centreline. Determine
// lateral travel from the mesh in the chassis frame. A single bundle may
// even contain two disconnected bands (e.g. an armoured half-track).
void VehicleTrackMesh::measureBands(const VehicleNode& part){
    if(textureSpeed.x==0)return;
    const auto position=[&](const MeshVertex& v){
        const auto p=v.position*part.meshScale;
        return V3(part.model.columns[3].xyz+part.model.columns[0].xyz*p.x+
                  part.model.columns[1].xyz*p.y+part.model.columns[2].xyz*p.z);
    };
    struct Profile {
        float lowX=INFINITY,highX=-INFINITY,bottom=INFINITY;
        std::vector<std::pair<float,float>> slopes;
    };
    Profile profiles[2];
    bool left=false,right=false,crosses=false;
    for(const auto& section:mesh.parts){
        for(const auto& v:section.vertices){
            const auto x=position(v).x;
            left|=x<-.2f;right|=x>.2f;crosses|=std::fabs(x)<.05f;
        }
        for(size_t i=0;i+2<section.indices.size();i+=3){
            const bool side=position(section.vertices[section.indices[i]]).x>0;
            for(unsigned k=1;k<3;++k)
                crosses|=side!=(position(section.vertices[section.indices[i+k]]).x>0);
        }
    }
    const bool paired=left&&right&&!crosses;
    if(paired)bandForVertex.resize(mesh.parts.size());
    for(size_t p=0;p<mesh.parts.size();++p){
        for(const auto& v:mesh.parts[p].vertices){
            const auto q=position(v);
            const auto side=unsigned(paired&&q.x>0);
            if(paired)bandForVertex[p].push_back(uint8_t(side));
            auto& profile=profiles[side];
            profile.lowX=std::min(profile.lowX,float(q.x));
            profile.highX=std::max(profile.highX,float(q.x));
            profile.bottom=std::min(profile.bottom,float(q.y));
        }
    }
    // A stationary mark on the lower run has dU/dt = 0 at contact.
    // Obtain dU/dZ from longitudinal tread edges, weighting by physical
    // length to reject UV seams, bevels, and short links around the idler.
    for(const auto& section:mesh.parts){
        for(size_t k=0;k+2<section.indices.size();k+=3)for(int j=0;j<3;++j){
            const auto& a=section.vertices[section.indices[k+j]];
            const auto& b=section.vertices[section.indices[k+(j+1)%3]];
            const V3 first=position(a),second=position(b),edge=second-first;
            auto& profile=profiles[unsigned(paired&&first.x>0)];
            const float length=std::fabs(edge.z);
            if(length<.05f||std::fabs(edge.x)>.12f||std::fabs(edge.y)>.28f*length||
               std::max(first.y,second.y)>profile.bottom+.28f)continue;
            const float rate=(a.uv.x-b.uv.x)/edge.z;
            if(std::isfinite(rate)&&std::fabs(rate)>.001f&&std::fabs(rate)<64.f)
                profile.slopes.emplace_back(rate,length);
        }
    }
    for(unsigned i=0;i<(paired?2u:1u);++i){
        auto& profile=profiles[i];
        bands[i].lateral=std::isfinite(profile.bottom)?(profile.lowX+profile.highX)*.5f:part.model.columns[3].x;
        bands[i].periodsPerMetre=textureSpeed.x*30.f;
        auto& samples=profile.slopes;
        if(samples.empty())continue;
        std::sort(samples.begin(),samples.end());
        float remaining=0;
        for(const auto& s:samples)remaining+=s.second*.5f;
        for(const auto& s:samples){
            remaining-=s.second;
            if(remaining<=0){bands[i].periodsPerMetre=s.first;break;}
        }
    }
}
VehicleTrackMesh::Update VehicleTrackMesh::prepareTravel(const LocalTransform& local,const GroundTravel& travel){
    const bool positions=samplePose(local);
    bool uv=visualUpdates==0;
    for(unsigned i=0;i<(bandForVertex.empty()?1u:2u);++i){
        auto& band=bands[i];
        const double metres=travel.at(band.lateral);
        const double scroll=metres*band.periodsPerMetre;
        // Bound the interpolated coordinates on long rounds. Keep the
        // unwrapped public phase for diagnostics and pose-only refreshes.
        const auto next=float(std::remainder(scroll,1.0));
        uv|=band.offset!=next;band.offset=next;
        if(!i)textureOffset={float(scroll),float(metres*textureSpeed.y*30.)};
    }
    ++visualUpdates;
    if(uv)++vertexRevision;
    return {this,positions,uv};
}
void advanceAnimatedTextureOffset(V2& offset,V2 speed,float differentialRpm,float ratio) {
    demand(std::isfinite(differentialRpm)&&std::isfinite(ratio),"Nonfinite track engine state");
    // 0xc6a14 fmuls, then 0xc6a2c/4c fmadds. No dt, modulo, speed clamp.
    const float engineSpeed=differentialRpm*ratio;
    offset.x=std::fma(engineSpeed,speed.x,offset.x);
    offset.y=std::fma(engineSpeed,speed.y,offset.y);
}
void VehicleTrackMesh::update(const LocalTransform& local,float differentialRpm,float ratio) {
    prepare(local,differentialRpm,ratio).run();
}
VehicleTrackMesh::Update VehicleTrackMesh::prepare(const LocalTransform& local,float differentialRpm,float ratio){
    const auto previous=textureOffset.x;
    advanceAnimatedTextureOffset(textureOffset,textureSpeed,differentialRpm,ratio);
    bands[0].offset=bands[1].offset=textureOffset.x;
    const bool positions=samplePose(local);
    const bool uv=previous!=textureOffset.x||visualUpdates==0;
    ++visualUpdates;
    if(uv)++vertexRevision;
    return {this,positions,uv};
}
void VehicleTrackMesh::Update::run()const{
    if(!positions&&!uv)return;
    for(size_t part=0;part<track->mesh.parts.size();++part)
        run(part,0,track->mesh.parts[part].vertices.size());
}
void VehicleTrackMesh::Update::run(size_t part,size_t begin,size_t end)const{
    if(positions)track->deform(part,begin,end);
    if(uv)track->scroll(part,begin,end);
}
void VehicleTrackMesh::scroll(size_t p,size_t begin,size_t end){
    // AnimatedMesh::realDraw 0x2fb648/0x2fb7b0 reads only translation X,
    // subtracting it from U (the hardware path also negates that value).
    // The authored second speed is accumulated but does not move V here.
    for(size_t v=begin;v<end;++v){
        const auto side=bandForVertex.empty()?0:bandForVertex[p][v];
        mesh.parts[p].vertices[v].uv={baseUv[p][v].x-bands[side].offset,baseUv[p][v].y};
    }
}
}
