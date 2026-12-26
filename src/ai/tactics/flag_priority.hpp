// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "conquest.hpp"
#include <algorithm>
#include <cmath>

namespace bf::tactics {
// Count guards whose actual order ends here. A column passing through
// the point is physical support now, but cannot be a promised garrison.
struct FlagForces {
    int present=0,inbound=0,guards=0;
    unsigned dispatchAfter=0;
    void beginSample(){present=inbound=guards=0;}
};
inline bool capturePermitted(const ConquestControlPointDefinition& f,int side,bool areaAllowed){
    return areaAllowed&&!f.unableToChangeTeam&&(!f.onlyTakeableByTeam||f.onlyTakeableByTeam==unsigned(side));
}
inline unsigned garrison(const ConquestControlPointDefinition& f,int strength) {
    const auto reserve=unsigned(std::clamp(strength/40,2,6));
    return std::max(reserve,f.minimumPlayers)+(f.loseWhenNotClose?1u:0u);
}
inline bool canRelieve(const ConquestControlPointDefinition& f,const ConquestControlPointState& state,
                       int team,int defending,int strength=0) {
    return !f.unableToChangeTeam&&state.team==team&&state.enabled&&state.state==4&&
           state.gettingTeam!=3-team&&state.loseRemaining>=f.loseTime&&
           defending>0&&unsigned(defending)>garrison(f,strength);
}
// A bounded adjustment to the script's native utility. Never add an
// ineligible objective, manufacture a second order or use enemy locations.
inline float flagPriority(const ConquestControlPointDefinition& f,
                          const ConquestControlPointState& state,const FlagForces& own,
                          int side,int strength,int objectives,bool attack) {
    if(f.unableToChangeTeam||strength<4||attack==(state.team==side))return 1.f;
    if(!attack){
        if(state.state!=4||state.gettingTeam==3-side||state.loseRemaining<f.loseTime)
            return 1.20f;
        if(!state.enabled)return 1.f;
        const float need=float(garrison(f,strength));
        if(own.guards<need)return own.inbound+own.guards<need?1.12f:1.f;
        const float excess=std::max(0.f,own.guards+.5f*own.inbound-need);
        return 1.f-.20f*std::min(1.f,excess/need);
    }
    if(f.onlyTakeableByTeam&&f.onlyTakeableByTeam!=unsigned(side))return 1.f;
    const float need=float(std::max(1u,f.minimumPlayers));
    const bool shortHanded=own.present>0&&float(own.present)<need;
    if(shortHanded&&own.present+own.inbound<need)return 1.30f;
    const float share=std::max(need,float(strength)/float(std::max(1,objectives)));
    const float excess=std::clamp((own.present+own.inbound-share)/share,0.f,1.f);
    const float progress=state.gettingTeam==side&&own.present>0? .12f:0.f;
    return 1.f+progress-.20f*excess;
}
}
