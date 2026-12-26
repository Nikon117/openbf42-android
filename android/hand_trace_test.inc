// SPDX-License-Identifier: GPL-3.0-or-later
// Test executable only. Compare camera-space endpoints with the same
// independently sampled hand attachment in the two render passes.
if(target=="handtrace"){
    const bool third=std::getenv("OB42_EXTERNAL");
    const bool remote=std::getenv("OB42_REMOTE_TRACE");
    const bool low=std::getenv("OB42_LOW_POSE");
    unsigned visible=0,checked=0,fromServer=0,created=0;
    std::set<std::string> linked;
    auto old=w.handShot;
    w.handShot=[&](uint64_t owner,const VehicleWeaponDefinition& d,const VehicleWeaponShot& shot,const M4& pose,int player){
        if(g->tracers.material(shot.projectile)){
            ++created;linked.insert(d.name);
        }
        if(old)old(owner,d,shot,pose,player);
    };
    float worst=0;
    bool saved=false;
    const int limit=remote?2800:360;
    for(int frame=0;frame<limit;++frame){
        keys={};
        if(!remote){
            if(low&&frame==3)keys.pressed=Controls::Prone;
            if(frame>=75&&frame<215&&frame%45<21){keys.held=Controls::Fire;if(frame%45==0)keys.pressed=Controls::Fire;}
        }
        if(third){
            auto& player=*g->soldier;
            player.setFirstPersonAnimation(false);
            w.update(1./30,player,[&](bool){return keys.sample(w);});
            auto root=player.state().object.worldTransform();
            auto center=originalTransformPoint(root,V3{0,low?-.5f:.1f,1.0f});
            auto eye=originalTransformPoint(root,V3{2.2f,.37f,.35f});
            g->camera=originalRigidInverse(viewMatrix(eye,center));
        }else g->frame(1./30,keys);
        if(remote&&g->tracers.activeCount()==0){g->finish(1.f/30);continue;}
        draw();
        auto view=originalRigidInverse(g->camera);
        auto inv=w.soldierInventory();auto* visual=g->selected();
        auto local=w.playerState().id;
        std::set<uint64_t> unique;
        for(auto& line:render.visibleTracers()){
            if(!line.first||line.handPlayer<0)continue;
            demand(line.material&&line.material->mesh&&line.material->mesh->parts.size()==1,"Unexpected trail topology");
            const auto& part=line.material->mesh->parts.front();
            demand(part.indices.size()==6&&part.transparent,"Overlapping or opaque trail");
            demand(unique.insert(line.id).second,"Duplicate first segment");
            if(line.handPlayer!=local){++fromServer;continue;}
            ++visible;
            if(!inv||!inv->selectedItem()||!visual)continue;
            auto& def=inv->selectedItem()->firearms().definition();
            const auto root=originalMatrixMultiply(visual->root(),g->soldier->state().object.worldTransform());
            const auto from=originalTransformPoint(view,line.from);
            float error=INFINITY;
            for(auto& child:def.childEffects)if(child.effect.find("muzz")!=std::string::npos){
                auto aim=originalTransformPoint(view,originalMatrixMultiply(child.relative,root).columns[3].xyz);
                if(aim.z<=.05f||from.z<=.05f)continue;
                auto worldFov=g->world->soldierZoomView()?g->world->soldierZoomView()->fieldOfView:g->fov;
                const float scale=.5f*display.h/std::tan(worldFov*.5f);
                const float handScale=third?scale:.5f*display.h/std::tan(g->hands->currentFieldOfView()*.5f);
                error=std::min(error,float(std::hypot(aim.x*handScale/aim.z-from.x*scale/from.z,
                    aim.y*handScale/aim.z-from.y*scale/from.z)));
            }
            if(std::isfinite(error)){++checked;worst=std::max(worst,error);}
            if(!saved){
                std::cout<<"TRAIL_FIRST "<<def.name<<" texture="<<line.material->texture<<" indices="<<part.indices.size()
                         <<" additive="<<line.material->additive<<" errorPixels="<<error<<" sourceDelta="<<simd_distance(line.launch,line.muzzle)<<std::endl;
                photo("trail");saved=true;
            }
        }
        if(remote&&fromServer>=10)break;
        g->finish(1.f/30);
    }
    w.handShot=old;
    for(const auto& name:linked)std::cout<<"TRAIL_ITEM "<<name<<std::endl;
    std::cout<<"HANDTRACE created="<<created<<" first="<<visible<<" compared="<<checked<<" maxPixels="<<worst
             <<" remote="<<fromServer<<" third="<<third<<" prone="<<low<<std::endl;
    demand(remote?fromServer>0:visible>0&&checked>0&&worst<1.f,"Missing or displaced trail");
    return 0;
}
