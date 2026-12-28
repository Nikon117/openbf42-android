// SPDX-License-Identifier: GPL-3.0-or-later
#include "animated_bundle_model.hpp"
#include "soldier_kit_geometry.hpp"
#include "binary.hpp"
#include "vehicle_model.hpp"
#include "collision_transform.hpp"
#include <sstream>
#include <algorithm>
#include <set>
namespace bf {
M4 animatedBundleBoneBasis() {
    // 0xca448..0xca464 initializes98c910, distinct from the soldier SKE basis.
    M4 out=matrix_identity_float4x4;out.columns[0].x=-1;out.columns[2].z=-1;return out;
}
M4 animatedBundleMainRoot(const M4& bone0,const M4& bone1) {
    // 0xc6cb0..0xc7a18: root-local * main-local * fixed mesh-axis conversion.
    return originalMatrixMultiply(animatedBundleBoneBasis(),originalMatrixMultiply(bone1,bone0));
}
namespace {
struct Command {std::string key,args;size_t line;};
std::vector<Command> commands(const std::string& text) {
    std::istringstream in(text);std::string line;size_t n=0;bool block=false;std::vector<Command> out;
    while(std::getline(in,line)) {
        ++n;std::istringstream words(line);std::string key,args;words>>key;key=canonical(key);
        if(key=="beginrem"){block=true;continue;}if(key=="endrem"){block=false;continue;}if(block||key.empty()||key=="rem")continue;
        std::getline(words,args);auto first=args.find_first_not_of(" \t\r");args=first==std::string::npos?"":args.substr(first,args.find_last_not_of(" \t\r")-first+1);
        out.push_back({key,args,n});
    }
    demand(!block,"Unclosed AnimatedBundle comment");return out;
}
std::vector<std::string> words(const std::string& text){std::istringstream in(text);std::string word;std::vector<std::string> out;while(in>>word)out.push_back(word);return out;}
}
SoldierVisualPart resolveSoldierChildVisual(Vfs& assets,SoldierVisualPart out,const SoldierRigResources* rig) {
    const auto requested=canonical(out.name);
    // Resolve from the declarations actually executed for this mount. A local
    // definition takes precedence for a shared head name. When it is absent
    // (or commented out), ObjectTemplate uses the first registered provider.
    const auto sources=rig&&rig->sources?rig->sources:soldierObjectSources(assets);
    const auto it=sources->declarations.find(requested);
    demand(it!=sources->declarations.end()&&!it->second.empty(),
        ("Missing AnimatedBundle declaration: "+requested).c_str());
    const auto& paths=it->second;
    const auto local=std::find(paths.begin(),paths.end(),canonical(out.source));
    const std::string& source=local==paths.end()?paths.front():*local;
    std::string active,geometry;
    for(const auto& command:commands(assets.text(source))) {
        auto w=words(command.args);if(command.key=="objecttemplate.create"){demand(w.size()==2,"Invalid object declaration");active=canonical(w[1]);if(active==requested)out.type=canonical(w[0]);continue;}
        if(active!=requested)continue;
        if(command.key=="objecttemplate.geometry"||command.key=="objecttemplate.setgeometry")geometry=canonical(command.args);
        else if(command.key=="objecttemplate.createskeleton")out.skeleton=canonical(command.args);
        else demand(command.key=="objecttemplate.name"||command.key=="objecttemplate.hasdynamicshadow","Unsupported resolved AnimatedBundle command");
    }
    demand(!geometry.empty(),"Soldier child lacks geometry");
    demand(out.type=="simpleobject"||out.type=="bundle"||(out.type=="animatedbundle"&&!out.skeleton.empty()),"Unsupported soldier visual child class or skeleton");
    out.source=source;active.clear();bool found=false,rigid=false;
    auto accept=[&](const std::string& type){
        rigid=type=="standardmesh"&&(out.type=="simpleobject"||out.type=="bundle");
        demand(rigid||type=="animatedmesh",("Unsupported soldier child geometry: "+type).c_str());
    };
    auto path=canonical((std::filesystem::path(source).parent_path()/"geometries.con").generic_string());
    if(assets.contains(path))for(const auto& command:commands(assets.text(path))) {
        auto w=words(command.args);if(command.key=="geometrytemplate.create"){
            demand(w.size()==2,"Invalid geometry declaration");active=canonical(w[1]);if(active==geometry){demand(!found,"Duplicate soldier child geometry");accept(canonical(w[0]));found=true;}continue;}
        if(active!=geometry||command.key=="renderer.beginglobalcluster"||command.key=="renderer.endglobalcluster")continue;
        if(command.key=="geometrytemplate.file"&&!command.args.empty())out.mesh=canonical(command.args);
        else if(command.key=="geometrytemplate.setskin")out.skin=canonical(command.args);
        else demand(command.key=="geometrytemplate.setlodrange"||command.key=="geometrytemplate.setlodpercent"||
            command.key=="geometrytemplate.hasdynamicshadow"||command.key=="geometrytemplate.cullfactor",
            ("Unsupported AnimatedBundle geometry property: "+command.key).c_str());
    }
    if(!found){
        // The inventory already resolved the mounted geometry scripts. A
        // random appearance must not rescan all archives on its first spawn.
        const auto catalog=rig&&rig->geometryDeclarations?
            rig->geometryDeclarations:SoldierKitGeometryCatalog::load(assets);
        const auto shared=catalog->definitions.find(geometry);
        demand(shared!=catalog->definitions.end(),("Unresolved AnimatedBundle geometry: "+geometry).c_str());
        accept(shared->second.type);
        out.mesh=shared->second.file;out.skin=shared->second.skin;out.scale=shared->second.scale;
    }
    demand(!out.mesh.empty()&&(rigid||!out.skin.empty()),"AnimatedBundle lacks authored mesh/skin");
    if(out.mesh.rfind("standardmesh/",0)!=0)out.mesh="standardmesh/"+out.mesh;
    if(std::filesystem::path(out.mesh).extension()!=".sm")out.mesh+=".sm";
    return out;
}
AnimatedBundleModel::AnimatedBundleModel(Vfs& v,SoldierVisualPart part):assets(&v),
    bindPose(decodeSkeleton(v.read(part.skeleton))),pose(bindPose),definition(std::move(part)),
    geometry(definition.mesh.empty()?SkinnedMesh{}:
        SkinnedMesh(loadVehicleMesh(v,definition.mesh),decodeTrackSkin(v.read(definition.skin)),pose)) {
    demand(definition.type=="animatedbundle"&&definition.randomVariants==0,"Unresolved animated bundle variant");
}
const BoneAnimation& AnimatedBundleModel::animation(const AnimationClip& clip){
    if(auto it=clips->entries.find(clip.path);it!=clips->entries.end())return it->second;
    auto path=canonical(clip.path);if(std::filesystem::path(path).extension()!=".baf")path+=".baf";
    auto data=decodeBoneAnimation(assets->read(path));data.prepare(bindPose,clips->available);
    return clips->entries.emplace(clip.path,std::move(data)).first->second;
}
void AnimatedBundleModel::reset(){pose=bindPose;geometry.update(pose);}
void AnimatedBundleModel::replaceGeometry(const Mesh& mesh,TrackSkin skin){geometry=SkinnedMesh(mesh,std::move(skin),pose);geometry.update(pose);}
void AnimatedBundleModel::restoreLocalBindPose(){
    for(size_t n=0;n<pose.bones.size();++n)pose.bones[n].local=bindPose.bones[n].local;
}
void AnimatedBundleModel::setRelativeBoneTransform(size_t bone,const M4& value){pose.bones.at(bone).local=value;}
void AnimatedBundleModel::setPostAbsoluteBoneTransform(size_t bone,const M4& value){pose.bones.at(bone).postAbsolute=value;}
void bindAnimatedBundleSoldierBones(SkeletalPose& pose,const SkeletalPose& parent,size_t first,unsigned count) {
    demand(count&&count<=pose.bones.size()&&first+count<=parent.bones.size()&&parent.world.size()==parent.bones.size(),
        "Unresolved soldier child skeleton binding");
    for(unsigned n=0;n<count;++n) {
        pose.bones[n].local=n?parent.bones[first+n].local:parent.world[first];
        if(n&&parent.bones[first+n].postAbsolute)pose.bones[n].postAbsolute=parent.bones[first+n].postAbsolute;
    }
}
void AnimatedBundleModel::bindSoldierBones(const SkeletalPose& parent,size_t first,unsigned count) {
    bindAnimatedBundleSoldierBones(pose,parent,first,count);
}
void AnimatedBundleModel::update(const AnimationInstance& state) {update(&state);}
AnimatedBundleModel::PoseJob AnimatedBundleModel::preparePose(const AnimationInstance* state){
    PoseJob job{this};
    if(state&&state->canSample(0)){
        job.previousPhase=state->previousPhase;job.phase=state->phase;job.blend=state->blend;
        if(auto clip=state->previousAnimationClip()){
            job.previous=&animation(*clip);job.loopPrevious=clip->loop;
        }
        if(auto clip=state->activeClip()){
            job.current=&animation(*clip);job.loopCurrent=clip->loop;
        }
    }
    return job;
}
void AnimatedBundleModel::PoseJob::run()const{
    // AnimatedBundle::updateAnimations (0xc6a88) samples clip0/depth-1,
    // then transforms with a null root (0xc7a34).
    auto& pose=model->pose;
    if(previous)previous->apply(pose,previousPhase,1-blend,loopPrevious);
    if(current)current->apply(pose,phase,blend,loopCurrent);
    pose.transform();
    if(!model->deferSkinUntilDraw)model->geometry.update(pose);
}
void AnimatedBundleModel::update(const AnimationInstance* state){preparePose(state).run();}

ScriptedBundlePlayer::ScriptedBundlePlayer(Vfs& v,const AnimationStates& states,const Mesh& source,
        const std::string& skin,const Properties& p,uint32_t seed):
    animation(states),model(v,[&]{
        SoldierVisualPart part;
        part.type="animatedbundle";
        part.skeleton=resolveLevelFile(v,v.levelPrefix(),p.at("createskeleton"));
        return part;
    }()),random{seed},initialSeed(seed){
    const auto& name=p.at("setanimationstate");
    const int initial=states.find(name);
    demand(initial>=0,("Missing template animation state "+name).c_str());
    animation.reset(initial);
    model.replaceGeometry(source,decodeTrackSkin(v.read(resolveLevelFile(v,v.levelPrefix(),skin))));
}
ScriptedBundlePlayer::ScriptedBundlePlayer(const ScriptedBundlePlayer& prototype,uint32_t seed):
    animation(prototype.animation),model(prototype.model),random{seed},initialSeed(seed){
    demand(!prototype.initialized,"Expected an unsampled animation template");
}
void ScriptedBundlePlayer::restart(const ScriptedBundlePlayer& prototype){
    // Visibility loss used to destroy the player. Restore its original
    // clock (including synchronized phase) while keeping the buffers.
    demand(!prototype.initialized,"Expected an unsampled animation template");
    animation=prototype.animation;
    model.reset();random.seed=initialSeed;sampled=0;initialized=false;
}
size_t ScriptedBundlePlayer::estimatedInstanceBytes()const{
    // Bone names/poses and vertex arrays are per placement. The clip
    // data, bone lookup and skin binding are shared by all copies.
    const auto& mesh=model.geometry.mesh;
    if(!mesh.collision.empty()||!mesh.collisionLods.empty())return SIZE_MAX;
    const auto& pose=model.skeleton();
    size_t bytes=sizeof(*this)+256+model.definition.skeleton.size();
    bytes+=2*pose.bones.size()*sizeof(SkeletonBone)+3*pose.world.size()*sizeof(M4);
    for(const auto& bone:pose.bones)bytes+=2*bone.name.size();
    for(const auto& part:mesh.parts){
        bytes+=sizeof(MeshPart)+part.material.size()+part.texture.size()+128;
        bytes+=part.vertices.size()*sizeof(MeshVertex)+part.indices.size()*sizeof(uint32_t)+
            part.lightmapUV.size()*sizeof(V2);
    }
    return bytes;
}
const Mesh& ScriptedBundlePlayer::sample(uint32_t ageTicks){
    // A pooled object or a restarted round may present an earlier age.
    // Rewind the state machine and its random phase together.
    if(ageTicks<sampled){
        animation.reset(animation.defaultState);
        model.reset(); // A zero-weight first pose must blend from the bind pose.
        random.seed=initialSeed;
        sampled=0;
        initialized=false;
    }
    if(initialized&&sampled==ageTicks)return model.geometry.mesh;
    const AnimationRandom next=[this]{return random.next();};
    if(!initialized){
        animation.checkTransitions(next);
        animation.update(0,0,next,std::string{});
        initialized=true;
    }
    if(ageTicks!=sampled){
        animation.checkTransitions(next);
        animation.update(float(ageTicks-sampled)/30.f,0,next,std::string{});
    }
    model.update(animation);
    sampled=ageTicks;
    return model.geometry.mesh;
}
}
