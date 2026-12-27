// SPDX-License-Identifier: GPL-3.0-or-later
// Runs only in the offscreen mod test, using live model instances.
if(std::getenv("OB42_VISUAL_CHECK")){
    const bool jet=touchProfile(w)==Flight;
    auto& body=w.dynamics(id);
    auto& model=w.modelDefinition(id);
    w.selectCamera(VehicleCameraCommand::Chase);
    auto view=[&](V3 eye,V3 focus,const std::string& tag){
        const auto root=w.modelWorld(id,0);
        g->camera=originalRigidInverse(viewMatrix(originalTransformPoint(root,eye),originalTransformPoint(root,focus)));
        photo(tag);
    };
    auto tracks=[&](int frame){
        for(auto& [idx,belt]:g->rigs.at(id).tracks){
            const auto& def=model.nodes.at(idx);
            auto& source=g->vehicles.meshes.at(def.mesh);
            const auto& mesh=belt->mesh;
            float worst=0,maxY=0,maxStretch=0;
            V3 lo={1e6,1e6,1e6},hi=-lo;
            for(size_t p=0;p<mesh.parts.size();++p){
                auto& part=mesh.parts[p];const auto& base=source.parts[p];
                for(size_t n=0;n<part.vertices.size();++n){
                    auto v=part.vertices[n].position,q=base.vertices[n].position;
                    demand(simd::all(simd::isfinite(v)),"Nonfinite belt vertex");
                    lo=simd::min(lo,v);hi=simd::max(hi,v);
                    maxY=std::max(maxY,std::abs(v.y-q.y));
                    worst=std::max(worst,std::hypot(float(v.z-q.z),float(v.x-q.x)));
                }
                for(size_t n=0;n+2<part.indices.size();n+=3)for(size_t j=0;j<3;++j){
                    auto a=part.indices[n+j],b=part.indices[n+(j+1)%3];
                    float l=simd_distance(part.vertices[a].position,part.vertices[b].position);
                    float orig=simd_distance(base.vertices[a].position,base.vertices[b].position);
                    maxStretch=std::max(maxStretch,std::abs(l-orig));
                }
            }
            std::cout<<"BELT "<<def.name<<" step="<<frame<<" matched="<<belt->matchedVertices<<" unmatched="<<belt->unmatchedVertices
                 <<" markers="<<belt->boneNodes().size()<<" horizontal="<<worst<<" travel="<<maxY<<" distortion="<<maxStretch
                 <<" uv="<<belt->textureOffset.x<<" bounds="<<lo.x<<"/"<<lo.y<<"/"<<lo.z<<","<<hi.x<<"/"<<hi.y<<"/"<<hi.z<<std::endl;
            if(frame==0){
                auto sk=decodeTrackSkin(g->assets.read(def.animatedSkin));
                auto bones=decodeTrackSkeleton(g->assets.read(canonical(def.properties.at("createskeleton"))));
                for(size_t b=0;b<bones.size();++b){
                    auto& bone=bones[b];V3 rest={};unsigned count=0;
                    for(auto& vertex:sk.vertices)for(auto& link:vertex.influences)if(sk.boneNames.at(link.bone)==bone.name){
                        rest+=vertex.position-link.local;++count;
                    }
                    if(count)rest/=float(count);
                    auto child=b<def.animationBoneNodes.size()?model.nodes[def.animationBoneNodes[b]].relative.columns[3].xyz:V3{};
                    auto now=b<def.animationBoneNodes.size()?graph.nodes[def.animationBoneNodes[b]]->object.relativeTransform().columns[3].xyz:V3{};
                    std::cout<<"BINDING "<<bone.name<<" skin="<<rest.x<<"/"<<rest.y<<"/"<<rest.z
                     <<" initial="<<child.x<<"/"<<child.y<<"/"<<child.z<<" current="<<now.x<<"/"<<now.y<<"/"<<now.z<<std::endl;
                }
            }
        }
    };
    auto engine=[&](int frame){
        unsigned selected=0,attached=0;
        for(size_t i=0;i<model.engineRender.size();++i){
            auto& a=model.engineRender[i];auto& state=body.engineVisuals.engines.at(i);
            for(size_t l=0;l<a.levels.size();++l)for(auto& node:a.levels[l])if(node.type=="effectbundle"){
                if(!frame)std::cout<<"ENGINE_FX "<<node.name<<" level="<<l<<" auto="<<g->particleData.startsAtCreation(node.name)<<std::endl;
                ++attached;selected+=l==state.selected;
            }
        }
        size_t sprites=0;
        if(g->particles)for(const auto& s:g->particles->sprites(g->camera))
            if(s.texture.find("e_fire4")!=std::string::npos&&simd_distance(s.center,w.modelWorld(id,0).columns[3].xyz)<30)++sprites;
        std::cout<<"ENGINE_FRAME step="<<frame<<" attached="<<attached<<" selected="<<selected<<" sprites="<<sprites<<std::endl;
        // Explicit transition in the test process only. Check owner state,
        // not surviving particles, which must fade on their own timelines.
        if(frame==150&&selected){
            std::vector<uint64_t> owners;
            for(auto& e:g->engineEffects)if(e.model==id&&e.running&&e.level!=0)owners.push_back(e.owner);
            demand(!owners.empty()&&g->particles,"Selected effect did not start");
            auto saved=body.engineVisuals.engines;
            for(auto& state:body.engineVisuals.engines)state.selected=0;
            g->updateEngineEffects();
            for(auto owner:owners)demand(!g->particles->hasSource(owner),"Effect stayed on after engine level changed");
            body.engineVisuals.engines=saved;
            g->updateEngineEffects();
            for(auto owner:owners)demand(g->particles->hasSource(owner),"Effect failed to restart");
            std::cout<<"ENGINE_SWITCH stopped="<<owners.size()<<" restarted="<<owners.size()<<std::endl;
        }
    };
    for(int i=0;i<=(jet?380:210)&&w.driving();++i){
        if(i){keys={};keys.forward=i<166?1:0;g->frame(1./30,keys);ui.update(1.f/30);}
        if(i==0||i==60||i==150||i==210||i==380){
            if(jet){
                view(V3{3,2,-20},V3{0,.2f,-3},"jet"+std::to_string(i));engine(i);
            }else{
                tracks(i);
                view(V3{10,.25f,.25f},V3{0,-.3f,0},"right"+std::to_string(i));
                view(V3{-10,.25f,.25f},V3{0,-.3f,0},"left"+std::to_string(i));
                if(i==0||i==150)view(V3{5,.8f,8},V3{0,-.5f,0},"oblique"+std::to_string(i));
            }
        }else if(jet&&i%3==0)draw();
        if(i)g->finish(1.f/30);
    }
    std::cout<<"VISUAL_OK "<<target<<" jet="<<jet<<std::endl;return 0;
}
