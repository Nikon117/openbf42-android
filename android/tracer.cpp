// SPDX-License-Identifier: GPL-3.0-or-later
#include "tracer.hpp"
#include "standard_mesh_material.hpp"
#include <algorithm>
#include <cmath>
#include <set>
namespace mobile {
using namespace bf;
namespace {
std::optional<bool> trailBlend(const std::string& script,const MeshPart& part){
    // Match the actual subshader, including mods that use different textures
    // for guns on the same vehicle. The small TLight meshes also ship with
    // the legacy, invalid destination token "two" on three color variants.
    auto words=originalShaderScriptTokens(script);
    bool selected=false,matched=false;
    std::string src,dst;
    for(size_t n=0;n+1<words.size();++n){
        const auto key=canonical(words[n].text);
        if(key=="subshader"){
            selected=canonical(words[n+1].text)==canonical(part.material);
            matched|=selected;
        }
        else if(selected&&key=="blendsrc")src=canonical(words[n+1].text);
        else if(selected&&key=="blenddest")dst=canonical(words[n+1].text);
    }
    if(!matched)return {};
    if(src=="sourcealpha"&&(dst=="one"||dst=="two"))return true;
    // A beam can reuse the track-light texture with ordinary alpha.
    // Keep the material's default rather than forcing additive blending.
    if((src.empty()||src=="sourcealpha")&&(dst.empty()||dst=="invsourcealpha")&&
        part.texture.find("tracklight")!=std::string::npos)return false;
    return {};
}
bool valid(V3 p){return simd::all(simd::isfinite(p));}
V3 origin(const VehicleWeaponDefinition& weapon,const VehicleWeaponShot& shot,const M4& node){
    if(shot.barrel>=0&&!weapon.barrelEffect.empty()&&size_t(shot.barrel)<weapon.muzzles.size()){
        // Paired controllers share a flash source but can have different
        // launch offsets. Resolve this exact barrel on the visual source.
        return originalTransformPoint(node,weapon.muzzles[size_t(shot.barrel)].position);
    }
    // The camera is a possible source of the game trajectory. A flash,
    // however, is attached to the actual gun node, even in first person.
    V3 barrel=node.columns[3].xyz;
    if(shot.barrel>=0){
        if(weapon.handheld&&size_t(shot.barrel)<weapon.muzzles.size())
            barrel=originalTransformPoint(node,weapon.muzzles[size_t(shot.barrel)].position);
        else if(!weapon.handheld)barrel=shot.barrelWorld.columns[3].xyz;
    }
    V3 best=originalTransformPoint(node,weapon.projectilePosition)+(barrel-node.columns[3].xyz);
    float nearest=INFINITY;
    for(const auto& child:weapon.childEffects){
        if(child.effect.find("muzz")==std::string::npos)continue;
        auto world=originalMatrixMultiply(child.relative,node);
        auto point=world.columns[3].xyz;
        float distance=simd_distance(point,barrel);
        if(distance<nearest){best=point;nearest=distance;}
    }
    return best;
}
}
void MountedTracers::load(Vfs& files,const VehicleWeaponCatalog& catalog,const std::map<std::string,std::string>& links){
    anchors.clear();
    for(const auto& [name,key]:links)if(auto it=catalog.weapons.find(key);it!=catalog.weapons.end())
        anchors.emplace(name,&it->second);
    live.clear();stopped.clear();materials.clear();definitions.clear();strips.clear();
    std::map<std::string,Material> cache;
    std::set<std::string> referenced;
    for(const auto& [key,w]:catalog.weapons)if(!w.tracer.empty())referenced.insert(w.tracer);
    for(const auto& [id,bullet]:catalog.projectiles){
        if(bullet.invisible||bullet.model.nodes.empty())continue;
        const auto& node=bullet.model.nodes.front();
        auto mesh=catalog.meshes.find(node.mesh);
        if(mesh==catalog.meshes.end()||mesh->second.parts.size()!=1)continue;
        auto& part=mesh->second.parts.front();
        const bool traditional=part.texture.find("tracklight")!=std::string::npos;
        if(!part.transparent||part.vertices.empty()||(!traditional&&!referenced.count(id)))continue;
        auto [it,first]=cache.try_emplace(node.mesh);
        auto& data=it->second;
        if(first){
            const auto file=std::filesystem::path(node.mesh).replace_extension(".rs").generic_string();
            if(!files.contains(file))continue;
            const auto blend=trailBlend(files.text(file),part);if(!blend)continue;
            data.additive=*blend;
            data.back=data.front=part.vertices.front().position.z;
            for(auto& v:part.vertices){
                data.back=std::min(data.back,v.position.z);
                data.front=std::max(data.front,v.position.z);
                data.radius=std::max(data.radius,std::max(std::abs(float(v.position.x)),std::abs(float(v.position.y))));
            }
            if(!(data.front>data.back&&data.radius>0))continue;
            data.mesh=&mesh->second;data.texture=part.texture;
            // Project crossed planes and pointed tails onto one strip.
            // Each texel contributes once even when viewed along the trail.
            V2 uvMin[2]={{INFINITY,INFINITY},{INFINITY,INFINITY}};
            V2 uvMax[2]={{-INFINITY,-INFINITY},{-INFINITY,-INFINITY}};
            float tailRadius=0;
            for(const auto& v:part.vertices){
                const int end=v.position.z==data.front?1:0;
                if(!end&&v.position.z!=data.back)continue;
                if(!end)tailRadius=std::max(tailRadius,std::hypot(float(v.position.x),float(v.position.y)));
                uvMin[end]=simd::min(uvMin[end],v.uv);uvMax[end]=simd::max(uvMax[end],v.uv);
            }
            if(tailRadius<data.radius*.05f||part.indices.size()>6){
                auto tail=(uvMin[0]+uvMax[0])*.5f,head=(uvMin[1]+uvMax[1])*.5f;
                int along=std::abs(head.x-tail.x)>std::abs(head.y-tail.y)?0:1;
                int across=1-along;
                const float lo=std::min(float(uvMin[0][across]),float(uvMin[1][across]));
                const float hi=std::max(float(uvMax[0][across]),float(uvMax[1][across]));
                auto& strip=strips[node.mesh];
                strip.bounds=mesh->second.bounds;
                auto& face=strip.parts.emplace_back(part);
                face.vertices.clear();
                for(auto point:{V2{-1,0},V2{1,0},V2{1,1},V2{-1,1}}){
                    V3 v={point.x*data.radius,0,point.y?data.front:data.back};
                    V2 uv=point.y?head:tail;
                    uv[across]=lo+(hi-lo)*(point.x>0?.9995f:.0005f);
                    face.vertices.push_back({v,V3{0,1,0},uv});
                }
                face.indices={0,1,2,0,2,3};
                data.mesh=&strip;
            }
        }
        if(data.mesh){materials.emplace(id,data);definitions.emplace(id,&bullet);}
    }
}
// The emitter on a single tube can be slightly ahead of the front ring.
// Use the actual mesh end only when it forms a compact cap beside that
// emitter. A shared housing or a multibarrel mount keeps its own sockets.
void MountedTracers::alignFlashOrigins(const VehicleModels& models,VehicleWeaponCatalog& catalog)const{
    std::set<std::string> checked;
    for(const auto& group:models.vehicles)for(const auto& node:group.nodes){
        if(node.type!="firearms"||node.mesh.empty()||!checked.insert(node.name).second)continue;
        auto it=catalog.weapons.find(node.name);if(it==catalog.weapons.end())continue;
        auto& w=it->second;
        if(w.handheld||(!material(w.projectile)&&!material(w.tracer)))continue;
        if(!w.muzzles.empty()){
            // A parked barrel is outside the model and is never a visible
            // socket. A single remaining, zero-offset slot uses the tube cap.
            unsigned active=0;bool centered=true;
            for(const auto& slot:w.muzzles){
                const auto distance=simd_length(slot.position);
                if(distance>128.f)continue;
                ++active;centered&=distance<.0001f;
            }
            if(active!=1||!centered)continue;
        }
        ParticleEffectPlacement* flash=nullptr;
        for(auto& c:w.childEffects)if(c.effect.find("muzz")!=std::string::npos){
            if(flash){flash=nullptr;break;}
            flash=&c;
        }
        if(!flash)continue;
        auto src=models.meshes.find(node.mesh);if(src==models.meshes.end())continue;
        float end=-INFINITY;
        for(const auto& part:src->second.parts)for(auto& v:part.vertices)
            end=std::max(end,v.position.z*node.meshScale.z);
        if(!std::isfinite(end)||end<=0)continue;
        V3 lo={INFINITY,INFINITY,end},hi={-INFINITY,-INFINITY,end};
        unsigned vertices=0;
        for(const auto& part:src->second.parts)for(auto& v:part.vertices){
            auto p=v.position*node.meshScale;
            if(p.z<end-.0005f)continue;
            for(int i=0;i<2;++i){lo[i]=std::min(float(lo[i]),float(p[i]));hi[i]=std::max(float(hi[i]),float(p[i]));}
            ++vertices;
        }
        auto cap=(lo+hi)*.5f;
        float small=std::min(hi.x-lo.x,hi.y-lo.y),large=std::max(hi.x-lo.x,hi.y-lo.y);
        if(vertices>=6&&small>.002f&&large<.3f&&small>.65f*large&&
           simd_distance(cap,flash->relative.columns[3].xyz)<.35f)
            flash->relative.columns[3].xyz=cap;
    }
}
const MountedTracers::Material* MountedTracers::material(const std::string& id)const{
    auto it=materials.find(id);return it==materials.end()?nullptr:&it->second;
}
void MountedTracers::start(uint64_t id,const VehicleWeaponDefinition& weapon,const VehicleWeaponShot& shot,const M4& mount,const std::string& parent,int handPlayer){
    auto it=definitions.find(shot.projectile);if(it==definitions.end())return;
    auto& d=*it->second;
    Flight f;f.material=material(shot.projectile);
    f.launch=f.head=shot.world.columns[3].xyz;f.velocity=shot.velocity;
    const VehicleWeaponDefinition* anchor=&weapon;
    if(!anchors.empty()&&weapon.barrelEffect.empty()){
        if(auto a=anchors.find(parent+"/"+weapon.name);a!=anchors.end())anchor=a->second;
    }
    if(handPlayer>=0){
        f.handPlayer=handPlayer;f.heldItem=weapon.name;
        f.attachment=origin(weapon,shot,matrix_identity_float4x4);
        f.muzzle=originalTransformPoint(mount,f.attachment);
    }else f.muzzle=origin(*anchor,shot,mount);
    // Some multibarrel templates park inactive barrels far outside the
    // scene. Never connect a parked slot to a visible gun.
    if(!valid(f.muzzle)||!valid(f.head)||!valid(f.velocity)||
       simd_distance(f.muzzle,f.launch)>64.f||simd_distance(f.muzzle,mount.columns[3].xyz)>128.f)return;
    const auto scale=d.model.nodes.front().meshScale;
    f.widthScale=scale.x*(d.tracerScale>0?10.f:1.f);
    // Use the mesh's actual extent. The original timing projection can
    // briefly give a negative Z scale when a shot starts between displays.
    f.length=(f.material->front-f.material->back)*scale.z*
        (d.tracerScale>0?simd_length(shot.velocity)/d.tracerScale:1.f);
    if(!(f.length>0&&std::isfinite(f.length)))return;
    live.insert_or_assign(id,f);
}
void MountedTracers::event(const VehicleWeaponEvent& e,uint32_t tick){
    using K=VehicleWeaponEvent::Kind;
    if(live.empty()||(e.kind!=K::ProjectileMove&&e.kind!=K::ProjectileStop&&e.kind!=K::Impact))return;
    auto it=live.find(e.owner);if(it==live.end())return;
    auto& f=it->second;
    // A continuing projectile can report a contact without stopping.
    if(e.kind==K::ProjectileMove)f.impact=false;
    if(!f.impact&&valid(e.world.columns[3].xyz))f.head=e.world.columns[3].xyz;
    if(e.kind==K::ProjectileMove&&valid(e.velocity))f.velocity=e.velocity;
    if(e.kind==K::Impact)f.impact=true;
    if(e.kind==K::ProjectileStop){
        // A close hit can be created and retired in the same physics step.
        // Keep only the visible segment ending at its actual contact.
        if(f.impact){
            if(!stopped.empty()&&stopped.back().tick!=tick)stopped.clear();
            stopped.push_back({e.owner,f,tick});
        }
        live.erase(it);
    }
}
void MountedTracers::collect(std::vector<Draw>& out,M4 camera,float tanY,int height,uint32_t tick,const HandPoint& hand){
    out.clear();
    const auto eye=camera.columns[3].xyz;
    auto append=[&](uint64_t id,Flight& f){
        auto& mat=*f.material;
        if(simd_distance(f.head,f.launch)<.0001f&&!f.impact)return;
        if(!f.sampled){
            // Capture the rendered pose once. Subsequent frames of this trail
            // do not move with the hands or rebind to another selected item.
            if(f.handPlayer>=0&&hand)if(auto point=hand(f.handPlayer,f.heldItem,f.attachment))
                if(valid(*point)&&simd_distance(*point,f.launch)<64.f)f.muzzle=*point;
            f.firstHead=f.head;f.sampled=true;
        }
        const bool first=simd_distance(f.head,f.firstHead)<.0001f;
        const float travel=simd_distance(f.head,f.muzzle);
        if(!(travel>.0001f&&std::isfinite(travel)))return;
        V3 start=f.muzzle;
        if(!first&&travel>f.length){
            const auto speed=simd_length(f.velocity);
            const V3 forward=speed>.0001f?f.velocity/speed:(f.head-f.muzzle)/travel;
            start=f.head-forward*f.length;
        }
        const V3 segment=f.head-start;
        const float length=simd_length(segment);
        if(!(length>.0001f&&valid(segment)))return;
        // Present one camera-facing side of the original textured mesh. This
        // prevents both planes of a crossed quad blending over the same pixel.
        const auto z=segment/length;
        V3 x=simd_cross(z,eye-start);
        if(simd_length(x)<.0001f)x=simd_cross(z,camera.columns[1].xyz);
        if(simd_length(x)<.0001f)x=simd_cross(z,camera.columns[0].xyz);
        x=simd_normalize(x);
        const auto y=simd_cross(z,x);
        auto forward=camera.columns[2].xyz;
        float nearDepth=std::min(simd_dot(start-eye,forward),simd_dot(f.head-eye,forward));
        float unit=2*std::max(nearDepth,.1f)*tanY/float(std::max(height,1));
        float thickness=std::clamp(f.widthScale*mat.radius,.65f*unit,std::max(3.f,.004f*height)*unit)/mat.radius;
        M4 transform=matrix_identity_float4x4;
        transform.columns[0].xyz=x*thickness;
        transform.columns[1].xyz=y*thickness;
        transform.columns[2].xyz=segment/(mat.front-mat.back);
        transform.columns[3].xyz=start-transform.columns[2].xyz*mat.back;
        out.push_back({id,&mat,transform,start,f.head,f.muzzle,f.launch,first,f.impact,f.handPlayer});
    };
    for(auto& [id,f]:live)append(id,f);
    stopped.erase(std::remove_if(stopped.begin(),stopped.end(),[tick](const auto& last){return tick-last.tick>1;}),stopped.end());
    for(auto& last:stopped)append(last.id,last.shot);
}
}
