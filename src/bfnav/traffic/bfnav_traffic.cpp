// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/traffic/bfnav_traffic.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>
namespace bf::bfnav {namespace {
float dot(V3 a,V3 b){return a.x*b.x+a.z*b.z;}
float length(V3 a){return std::hypot(a.x,a.z);}
bool samePortal(const PortalRequest& a,const PortalRequest& b){
    // Hostile convoys do not negotiate the same right of way.
    if(a.team&&b.team&&a.team!=b.team)return false;
    if(std::fabs(a.position.y-b.position.y)>2.5f||std::fabs(dot(a.forward,b.forward))<.72f)return false;
    // Each driver samples a different part of a narrow span. Measuring
    // the midpoint of the entire longer segment against the shorter one
    // is asymmetric. Interpolate both centrelines at their common span.
    const auto da=a.end-a.begin,db=b.end-b.begin;
    const float la=length(da),lb=length(db);
    if(la<.5f||lb<.5f)return false;
    const auto ua=da/la,ub=db/lb;
    const auto combined=dot(ua,ub)<0?ua-ub:ua+ub;
    const auto axis=combined/length(combined);
    const V3 normal{axis.z,0,-axis.x};
    const auto origin=(a.begin+b.begin)*.5f;
    const auto a0=dot(a.begin-origin,axis),a1=dot(a.end-origin,axis);
    const auto b0=dot(b.begin-origin,axis),b1=dot(b.end-origin,axis);
    const auto start=std::max(std::min(a0,a1),std::min(b0,b1));
    const auto end=std::min(std::max(a0,a1),std::max(b0,b1));
    if(start>end+2.f||std::fabs(a1-a0)<.01f||std::fabs(b1-b0)<.01f)return false;
    const float at=(start+end)*.5f;
    const auto x=a.begin+da*std::clamp((at-a0)/(a1-a0),0.f,1.f);
    const auto y=b.begin+db*std::clamp((at-b0)/(b1-b0),0.f,1.f);
    return std::fabs(dot(x-y,normal))<3.5f;
}
}
PassageDecision TrafficCoordinator::decision(uint32_t key)const{
    const auto pos=decisions_.find(key);
    return pos==decisions_.end()?PassageDecision{}:pos->second;
}
void TrafficCoordinator::reservePassages(unsigned tick,const std::vector<PortalRequest>& portals){
    std::unordered_map<uint32_t,unsigned> requested;
    std::vector<size_t> groups(portals.size());std::iota(groups.begin(),groups.end(),0);
    auto root=[&](size_t i){while(groups[i]!=i)i=groups[i];return i;};
    for(size_t i=0;i<portals.size();++i){
        const auto& entry=portals[i];
        auto old=requested_.find(entry.key);
        requested[entry.key]=old==requested_.end()?tick:old->second;
        if(!entry.human&&!entry.inside&&entry.exitBlocker!=UINT32_MAX)
            decisions_[entry.key]={PassageAction::Wait,entry.exitBlocker};
        for(size_t j=0;j<i;++j){
            const auto& peer=portals[j];
            // Stable orientation keeps floating-point boundary tests
            // invariant under the rotating actor traversal.
            if(entry.key<peer.key?samePortal(entry,peer):samePortal(peer,entry))
                groups[root(i)]=root(j);
        }
    }
    std::unordered_map<size_t,std::vector<size_t>> members;
    for(size_t i=0;i<portals.size();++i)members[root(i)].push_back(i);
    for(const auto& group:members){
        const auto& ids=group.second;
        auto priority=[&](size_t i){
            const auto& p=portals[i];
            const int clearance=p.inside?0:(p.exitBlocker==UINT32_MAX?1:2);
            return std::make_tuple(clearance,!p.human,requested.at(p.key),p.key);
        };
        const auto best=std::min_element(ids.begin(),ids.end(),[&](size_t a,size_t b){
            return priority(a)<priority(b);
        });
        const auto& owner=portals[*best];
        auto opposite=[&](const PortalRequest& p){return dot(owner.forward,p.forward)<-.3f;};
        const bool oppositeWaiting=std::any_of(ids.begin(),ids.end(),[&](size_t i){
            return opposite(portals[i]);
        });
        for(auto i:ids){
            const auto& p=portals[i];
            if(p.human||p.key==owner.key||decisions_.count(p.key))continue;
            if(opposite(p)){
                const auto action=p.inside&&p.canReverse?PassageAction::Retreat:PassageAction::Wait;
                decisions_[p.key]={action,owner.key};
            }else if(oppositeWaiting&&!p.inside&&owner.inside){
                decisions_[p.key]={PassageAction::Wait,owner.key};
            }
        }
    }
    requested_=std::move(requested);
}

void TrafficCoordinator::update(unsigned tick,const std::vector<PortalRequest>& portals,
                                const std::vector<WaitEdge>& edges){
    decisions_.clear();
    reservePassages(tick,portals);
    releaseQueues(tick,edges);
}

void TrafficCoordinator::releaseQueues(unsigned tick,const std::vector<WaitEdge>& edges){
    // A stopped convoy may end in a wall, a human, or a loop. Combine
    // branches sharing the same front vehicle, even if it has no wait edge.
    if(edges.empty()){waiting_.clear();return;}
    std::unordered_map<uint32_t,Pending> pending;
    std::vector<WaitEdge> queue;
    queue.reserve(edges.size());
    for(auto e:edges){
        if(!e.key||e.key==e.blocker||e.blocker==UINT32_MAX||!e.stalled)continue;
        const auto portal=decision(e.key);
        if(portal.action==PassageAction::Retreat)continue;
        if(portal.action==PassageAction::Wait){
            e.blocker=portal.blocker;
            e.proposal=Escape::None;
            e.canReverse=false; // do not undo a reserved passage
        }
        auto& p=pending[e.key];
        auto previous=waiting_.find(e.key);
        if(previous!=waiting_.end()&&tick>=previous->second.since){
            p=previous->second;
            if(p.blocker!=e.blocker)p.moving=false;
        }else p.since=tick;
        p.blocker=e.blocker;
        // A rolling column still follows the normal local controller.
        // Do not miss the one clear frame after a different hull moved
        // away. A physical stall was already observed for over three
        // seconds, independently of the identity of the front vehicle.
        if(e.prolonged||tick-p.since>=24)queue.push_back(e);
    }
    waiting_.swap(pending);
    if(queue.empty())return;
    std::unordered_map<uint32_t,size_t> index;
    std::vector<size_t> parent;
    std::vector<unsigned> incoming;
    auto member=[&](uint32_t key){
        auto entry=index.emplace(key,parent.size());
        if(entry.second){parent.push_back(parent.size());incoming.push_back(0);}
        return entry.first->second;
    };
    auto root=[&](size_t i){
        while(parent[i]!=i){parent[i]=parent[parent[i]];i=parent[i];}
        return i;
    };
    for(const auto& edge:queue){
        const size_t from=member(edge.key),to=member(edge.blocker);
        parent[root(from)]=root(to);
        ++incoming[to];
    }
    struct Group {
        size_t vertices=0,links=0;
        std::vector<const WaitEdge*> grants;
    };
    std::vector<Group> groups(parent.size());
    for(size_t i=0;i<parent.size();++i)++groups[root(i)].vertices;
    auto group=[&](uint32_t key)->Group&{return groups[root(index.at(key))];};
    for(const auto& edge:queue)++group(edge.key).links;
    // Peel off the branches to distinguish actual cycle members from
    // followers. Moving a follower alone cannot open a closed ring.
    auto degree=incoming;
    std::vector<size_t> next(parent.size(),parent.size()),leaves;
    for(const auto& edge:queue)next[index.at(edge.key)]=index.at(edge.blocker);
    for(size_t i=0;i<degree.size();++i)if(degree[i]==0)leaves.push_back(i);
    while(!leaves.empty()){
        const auto i=leaves.back();leaves.pop_back();
        if(next[i]<degree.size()&&--degree[next[i]]==0)leaves.push_back(next[i]);
    }
    struct Candidate {const WaitEdge* edge;int score;unsigned lastServed;};
    std::vector<Candidate> choices;
    choices.reserve(queue.size());
    for(const auto& edge:queue){
        auto& g=group(edge.key);
        // One outgoing edge per driver. A component with at least as
        // many edges as vertices contains a cycle. Non-cyclic queues
        // require a checked proposal, never an unconditional reversal.
        const bool cycle=g.links>=g.vertices&&degree[index.at(edge.key)]>0;
        if(edge.proposal==Escape::None&&!(cycle&&edge.canReverse))continue;
        const auto& history=waiting_.at(edge.key);
        const bool forward=edge.proposal==Escape::Advance||edge.proposal==Escape::Slide;
        const bool push=edge.proposal==Escape::Push;
        // Prefer actual progress, then opening rear space, then physical
        // contact. Unblocking a merge matters more than moving the tail.
        int score=forward?260:push?35:125;
        // In a closed ring, first make space by backing into a
        // physically verified lane. Open convoys can keep advancing.
        if(cycle)score+=500+(edge.canReverse?280:0);
        if(!forward&&!push&&edge.needsRoom)score+=70;
        // Rank the motion that would actually be executed. In a closed
        // cycle an independently checked backup can replace the proposal.
        // Keep a route-aligned exit ahead of a tail advancing into a jam.
        const bool retreat=(cycle&&edge.canReverse)||edge.proposal==Escape::Reverse;
        const float gain=(retreat?-1.f:1.f)*edge.alongRoute;
        if(edge.clearanceRequest&&retreat)score+=235;
        else if(!push&&edge.proposal!=Escape::Slide)
            score+=int(std::clamp(gain,-1.f,1.f)*(edge.oscillating?175.f:92.f));
        score+=18*int(std::min(4u,incoming[index.at(edge.key)]));
        if(!waiting_.count(edge.blocker))score+=20;
        score+=int(std::min(90u,(tick-history.since)/3));
        // Keep a viable move long enough for the suspension to respond.
        // If it still cannot move, prefer a different exit. A freshly
        // blocked arc loses eligibility immediately, irrespective of age.
        if(history.moving&&tick-history.granted<54)score+=150;
        else if(history.lastServed&&tick-history.lastServed<54)score-=310;
        choices.push_back({&edge,score,history.lastServed});
    }
    std::sort(choices.begin(),choices.end(),[](const Candidate& a,const Candidate& b){
        if(a.score!=b.score)return a.score>b.score;
        if(a.lastServed!=b.lastServed)return a.lastServed<b.lastServed;
        return a.edge->key>b.edge->key;
    });
    for(const auto& candidate:choices){
        const auto& e=*candidate.edge;
        auto& g=group(e.key);
        // A long queue can have several independent ways out. Only the
        // first grant can break a cycle, touch another body or use a
        // portal. Every extra grant needs a distinct and disjoint arc.
        if(!g.grants.empty()){
            if(g.links<4||degree[index.at(e.key)]||e.reach<=0||
               e.proposal==Escape::Push||e.proposal==Escape::Slide||e.proposal==Escape::None)continue;
            const auto conflicts=[&](const WaitEdge* other){
                if(other->reach<=0||other->proposal==Escape::Push||other->proposal==Escape::Slide||
                   e.blocker==other->key||e.key==other->blocker||e.blocker==other->blocker)
                    return true;
                const auto delta=e.origin-other->origin;
                const float reach=e.reach+other->reach;
                return !(dot(delta,delta)>reach*reach);
            };
            if(std::any_of(g.grants.begin(),g.grants.end(),conflicts))continue;
        }
        g.grants.push_back(&e);
    }
    for(const auto& edge:queue){
        auto& p=waiting_.at(edge.key);
        const auto& grants=group(edge.key).grants;
        const bool grant=std::find(grants.begin(),grants.end(),&edge)!=grants.end();
        if(grant){
            if(!p.moving)p.granted=tick;
            p.lastServed=tick;
        }
        p.moving=grant;
        if(grants.empty())continue;
        const bool backup=edge.canReverse&&degree[index.at(edge.key)];
        const auto action=backup?PassageAction::Retreat:PassageAction::Maneuver;
        decisions_[edge.key]={grant?action:PassageAction::Wait,edge.blocker,grant&&grants.front()!=&edge};
    }
}
}
