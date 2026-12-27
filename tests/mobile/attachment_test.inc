// SPDX-License-Identifier: GPL-3.0-or-later
// Test-only presentation probes, separate from the packaged client.
if(target=="remoteitem"){
    demand(bool(g->bots),"Remote view requires a hosted match");
    const char* wanted=std::getenv("OB42_ITEM");
    std::set<std::string> seen;
    for(unsigned frame=0;frame<1700;++frame){
        tick();
        if(frame%8)continue;
        for(auto& life:g->bots->soldierLives()){
            auto* actor=life.actor;
            if(!actor||!life.body||!life.owner||!life.owner->hand.inventory||actor->removed()||actor->dead()||actor->seated())continue;
            auto* active=life.owner->hand.inventory->selectedItem();
            if(!active||!active->enabled())continue;
            const auto name=canonical(active->definition().name);
            if(active->firearms().dummyVisibility().empty()||seen.count(name))continue;
            if(wanted&&name!=wanted)continue;
            auto pose=actor->state().object.worldTransform();
            auto offset=V3{2.1f,.35f,.62f};
            g->camera=originalRigidInverse(viewMatrix(originalTransformPoint(pose,offset),originalTransformPoint(pose,V3{0,.08f,.25f})));
            g->soldier->setFirstPersonAnimation(false);
            draw();
            if(!render.attachmentDraws[2])continue;
            seen.insert(name);
            std::cout<<"REMOTE "<<name<<" instances="<<render.attachmentDraws[2]<<" tick="<<frame<<std::endl;
            photo("third-"+name);
            if(wanted||seen.size()>=2)break;
        }
        if((wanted&&!seen.empty())||seen.size()>=2)break;
    }
    demand(!seen.empty(),"No remote attachment on screen");
    std::cout<<"REMOTE_OK models="<<seen.size()<<std::endl;return 0;
}
if(target=="displaycycle"){
    auto* inv=w.soldierInventory();
    demand(inv&&inv->selectedItem(),"No active item");
    const auto name=canonical(inv->itemName());
    auto visible=[&](){
        auto* item=inv->selectedItem();
        if(!item||!item->enabled()||item->firearms().hideRemaining()>0)return false;
        auto& state=item->firearms();
        for(size_t i=0;i<state.dummyVisibility().size();++i)
            if(state.dummyVisibility()[i]&&!state.dummyDisabled()[i])return true;
        return false;
    };
    for(int i=0;i<65;++i)tick();
    draw();demand(visible()&&render.attachmentDraws[0],"No initial attachment");
    bool hidden=false,restored=false;
    for(unsigned n=0;n<380;++n){
        tick(n==0?Controls::Fire:n==30?Controls::Reload:0,n<2?Controls::Fire:0);
        if(!w.playerState().alive||!w.soldierInventory())break;
        if(n%3)continue;
        draw();
        if(!visible()){
            demand(!render.attachmentDraws[0],"Hidden display part still rendered");
            hidden=true;
        }else if(hidden&&render.attachmentDraws[0]){restored=true;break;}
    }
    std::cout<<"CYCLE item="<<name<<" hidden="<<hidden<<" restored="<<restored<<std::endl;
    demand(hidden&&restored,"Attachment transition not covered");
    return 0;
}
