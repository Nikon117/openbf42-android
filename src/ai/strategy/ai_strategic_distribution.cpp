// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/strategy/ai_strategic_turn.hpp"
#include "ai/strategy/ai_strategic_area_registry.hpp"
#include "ai/strategy/ai_strategic_routes.hpp"
#include "ai_bot_construction.hpp"
#include "ai_steering.hpp"
#include "binary.hpp"
#include <algorithm>
#include <deque>
#include <limits>
#pragma STDC FP_CONTRACT OFF

namespace bf {
namespace {
using Area=AiStrategicAreaRuntime;
using World=AiStrategicTurnWorld;
const AiStrategicAreaRegistry& manager(const World& world){
    const auto* value=world.areaManager ? world.areaManager() : nullptr;
    demand(value,"SAI distribution requires the published strategic object manager");
    return *value;
}
double gameTime(const World& world){
    const auto* clock=world.state.publishedTimer ? world.state.publishedTimer() : nullptr;
    demand(clock,"SAI position update requires the published AI timer");
    return clock->gameTime();
}
AiBotMainOwner& managedBot(const World& world,int slot){
    auto* owner=world.orders.bot ? world.orders.bot(slot) : nullptr;
    demand(owner,"SAI requires the actual BotManager member");
    return *owner;
}
const AiLiveInformation* information(const World& world,uint32_t handle){
    demand(bool(world.orders.liveInformation),"SAI requires the actual equipment Information handle resolver");
    return world.orders.liveInformation(handle);
}
const std::array<float,2>* strengths(const World& world,const AiLiveInformation* value){
    if(!value)return nullptr;
    demand(bool(world.orders.unitStrengths),"SAI needs the current IPCUnit plug-in and strategic strengths");
    return world.orders.unitStrengths(*value);
}
int truncate(float n){
    demand(std::isfinite(n) && n>=-2147483648.f && double(n)<2147483648.,
        "SAI distribution strength exceeded the original signed conversion");
    return int(n);
}
float average(const std::array<float,2>& values,const World& world){
    demand(bool(world.strategicStrengthCount),"SAI needs the current settings' strategic strength count");
    float sum=0;
    for(int n=0;n<world.strategicStrengthCount();++n){
        demand(size_t(n)<values.size(),"Invalid original strategic strength channel");
        sum+=values[size_t(n)];
    }
    return sum/float(world.strategicStrengthCount());
}
size_t teamIndex(const AiStrategicSide& side){
    demand(side.side()==1 || side.side()==2,"Invalid SAI distribution team");
    return size_t(side.side()-1);
}
AiStrategicBotInfo& record(AiStrategicSide& side,int slot){
    auto* value=side.roster().info(slot);
    demand(value && value->bot,"SAI requires the stable bot record");
    return *value;
}
int id(AiStrategicBotInfo& info){
    demand(bool(info.bot->id),"SAI requires its stable bot's actual ID");
    return info.bot->id();
}
int areaId(const Area& area){
    demand(area.objectId.has_value(),"Unpublished strategic area");
    return *area.objectId;
}
bool eligible(const AiStrategicAreaRegistry& registry,const Area& area,int group,int equipment){
    const auto& meta=registry.areaFor(area);
    return originalAiLandingZoneUser(meta.allowedGroups,group) &&
        !originalAiLandingZoneUser(meta.expelledUnits,equipment);
}
bool retain(AiStrategicSide& side,Area& area,int slot,const World& world,bool interim=false){
    const auto* value=information(world,managedBot(world,slot).currentEquipment);
    if(!value || (value->flags & 12u)!=12u)return false;
    originalAiOrderStrategicBot(side,area,slot,{},world,interim);
    return true;
}
}

void originalAiOrderStrategicBot(AiStrategicSide& side,Area& area,int slot,
        const std::vector<const Area*>& route,const World& world,bool interim){
    auto asOrder=[&](const Area& object){
        AiOrderStrategicObject result;
        result.id=areaId(object);
        result.type=0;
        result.landingZoneUser=[&world,&object](int equipment){
            const auto& area=manager(world).areaFor(object);
            // Older map variants can declare landing users but omit the
            // referenced zone. In that case retain the ordinary route and
            // its navigation validity checks instead of a null beach target.
            return !area.landingZones.empty()&&originalAiLandingZoneUser(area.landingZoneUsers,equipment);
        };
        result.position=[&object](int team){return object.spatial.sidePosition.at(size_t(team-1));};
        result.randomPosition=[&object,&world](int team,float scale){
            return originalAiStrategicAreaRandomPosition(object.spatial,team,scale,world.sharedUniform);
        };
        result.radius=[&object](int team){return object.spatial.extentRadius.at(size_t(team-1));};
        result.orderPosition=[&object,&world](int type,int team){
            demand(bool(world.orders.searchMapCount),"Missing original pathfinding map count");
            const auto count=world.orders.searchMapCount();
            if(type>=0 && size_t(type)<count)return manager(world).areaFor(object).orderPositions.at(size_t(type));
            return object.spatial.sidePosition.at(size_t(team-1));
        };
        return result;
    };
    const auto origin=asOrder(area);
    std::vector<AiOrderStrategicObject> members;
    members.reserve(route.size());
    for(const auto* member:route){
        demand(member,"Missing order route member");
        members.push_back(asOrder(*member));
    }
    std::vector<const AiOrderStrategicObject*> path;
    for(const auto& member:members)path.push_back(&member);
    auto ground=world.orders.ground;
    AiBotMainOwner* recipient=nullptr;
    const AiLiveInformation* equipment=nullptr;
    ground.currentEquipment=[&]{
        recipient=&managedBot(world,slot);
        equipment=information(world,recipient->currentEquipment);
        return equipment;
    };
    auto result=originalAiGroundStrategicOrder(origin,side.side(),path,ground);
    if(result.kind==AiStrategicOrderKind::RequiresNonMobileOrder){
        // orderFixedBot re-reads the managed bot and its current handle, without resolving that handle a second time.
        auto& fixed=managedBot(world,slot);
        (void)fixed.currentEquipment;
        fixed.waypoints.replace(originalAiFixedStrategicOrder(origin,side.side(),path,ground.terrainHeight));
        return;
    }
    if((result.kind==AiStrategicOrderKind::RequiresLandingZone||result.kind==AiStrategicOrderKind::MoveTo)&&
       world.orders.planLanding&&recipient&&equipment&&world.orders.planLanding(*recipient,*equipment,result))return;
    if(result.kind==AiStrategicOrderKind::RequiresLandingZone){
        const auto& registry=manager(world);
        const auto* target=registry.areaById(result.landingObject);
        demand(target&&recipient&&equipment,"Landing waypoint lost its strategic area, bot or equipment");
        const auto p=equipment->position();
        recipient->waypoints.replace(originalAiBeachLandingOrder(result,path.size()>1,registry.areaFor(*target).landingZones,
            V3{p[0],p[1],p[2]},recipient->landingZone,world.sharedUniform,ground.validPosition));
        return;
    }
    if(result.kind==AiStrategicOrderKind::RequiresAirOrder){
        auto& pilot=managedBot(world,slot);
        (void)pilot.currentEquipment;
        pilot.waypoints.replace(originalAiAirStrategicOrder(origin,side.side(),path,ground.terrainHeight));
        return;
    }
    demand(result.waypoints&&recipient,"Strategic movement lost its recipient or waypoints");
    // Keep consuming the original order generator and all its RNG draws.
    // Do not send an in-flight column back to its own square between the
    // resource and attack passes. A real order cancels this fallback.
    if(interim&&world.orders.refineGroundOrder&&equipment&&
       (equipment->types&0x20u)&&!(equipment->types&(0x10u|0x40u|0x400000u))&&
       !recipient->orders().hasDirectedOrder()&&!recipient->plan.locked&&
       recipient->waypoints.stageHome(result.waypoints,recipient->currentEquipment,side.side(),areaId(area))){
        side.localOrders().push_back(slot);
        return;
    }
    // Refining an order also publishes the tactical focus. Defer that
    // observation together with the interim waypoint.
    if(world.orders.refineGroundOrder&&equipment)
        world.orders.refineGroundOrder(*recipient,*equipment,*result.waypoints);
    recipient->waypoints.replace(std::move(result.waypoints));
}

void finishGroundAllocation(AiStrategicSide& side,const World& world){
    for(const int slot:side.localOrders()){
        auto* record=side.roster().info(slot);
        auto* bot=record?world.orders.bot(slot):nullptr;
        if(!bot)continue;
        const auto* live=bot->currentEquipment==UINT32_MAX?nullptr:information(world,bot->currentEquipment);
        const bool valid=live&&(live->flags&12u)==12u&&bot->side==side.side()&&
            !bot->orders().hasDirectedOrder()&&!bot->plan.locked&&record->bot&&
            record->bot->isDead&&!record->bot->isDead();
        auto* accepted=bot->waypoints.finishAllocation(bot->currentEquipment,side.side(),record->assignedObject,valid);
        if(accepted&&live&&world.orders.refineGroundOrder)
            world.orders.refineGroundOrder(*bot,*live,*accepted);
    }
    side.localOrders().clear();
}

void originalAiUpdateBotPositions(AiStrategicSide& side,const World& world){
    const auto& registry=manager(world);
    const auto si=teamIndex(side);
    for(auto* area:registry.areas()){
        demand(area,"Missing strategic object in bot position pass");
        auto& present=area->presentUnits[si];
        for(auto it=present.begin();it!=present.end();){
            const int slot=*it;
            auto* info=information(world,managedBot(world,slot).currentEquipment);
            if(!strengths(world,info)){++it;continue;}
            demand(world.orders.ground.unitEquipmentType && world.orders.vehicleGroup,"Unbound Unit vehicle group");
            const int equipment=world.orders.ground.unitEquipmentType(*info);
            const int group=world.orders.vehicleGroup(equipment);
            float best=originalAiStrategicAreaGravity(area->spatial,info->position(),side.side());
            Area* chosen=area;
            for(const auto* n:area->neighbouringObjects){
                demand(n,"Unbound neighbour in strategic position update");
                if(!eligible(registry,*n,group,equipment) || originalAiLandingZoneUser(registry.areaFor(*n).landingZoneUsers,equipment))continue;
                const float score=originalAiStrategicAreaGravity(n->spatial,info->position(),side.side());
                if(best>=score)continue; // PPC bge, unordered selects
                chosen=registry.areaById(areaId(*n));
                demand(chosen==n,"Strategic neighbour lost its manager identity");
                best=score;
            }
            if(chosen==area){++it;continue;}
            auto& bot=record(side,slot);
            const int actual=id(bot);
            chosen->presentUnits[si].insert(actual);
            if(area->availableAttackers[si].erase(actual))chosen->availableAttackers[si].insert(actual);
            else if(area->availableDefenders[si].erase(actual))chosen->availableDefenders[si].insert(actual);
            it=present.erase(it);
            bot.presentObject=areaId(*chosen);
        }
        const double now=gameTime(world);
        for(const auto* slots:{&area->assignedUnits[si],&area->availableAttackers[si],&area->availableDefenders[si]}){
            for(int slot:*slots){
                auto& bot=managedBot(world,slot);
                demand(bool(world.orders.soldierHandle),"Position pass requires the bound AIPlayer soldier");
                const auto soldier=world.orders.soldierHandle(bot,side.side());
                const float interval=bot.currentEquipment==soldier ? 20.f : 35.f;
                if(!bot.waypoints.require().completed() || bot.waypoints.require().id()!=1)continue;
                if(float(now-record(side,slot).field14)<=interval)continue;
                if(bot.vision.spottedEnemyCount()>=2 || !area->presentUnits[si].count(slot))continue;
                (void)retain(side,*area,slot,world);
                record(side,slot).field14=float(now);
            }
        }
    }
}

void originalAiUpdateResourceDistribution(AiStrategicSide& side,const World& world){
    const auto& registry=manager(world);
    auto& state=side.allocation();
    state.changed=false;
    state.attackStrength=state.defenceStrength=state.unallocatedStrength=0;
    float attackAverage=0,defenceAverage=0;
    const size_t si=teamIndex(side);
    auto add=[&](const std::array<float,2>& values,bool attack){
        auto& sum=attack ? state.attackStrength : state.defenceStrength;
        sum=truncate(float(sum)+values[attack ? 0 : 1]);
        (attack ? attackAverage : defenceAverage)+=average(values,world);
    };
    for(auto* area:registry.areas()){
        demand(area,"Missing strategic object in distribution");
        for(bool attack:{true,false}){
            auto& available=attack ? area->availableAttackers[si] : area->availableDefenders[si];
            if(attack ? state.releaseAttackers : state.releaseDefenders){
                while(!available.empty()){
                    const int slot=*available.begin();
                    auto& unit=record(side,slot);
                    const int actual=id(unit);
                    unit.assignedObject=-1;
                    auto* present=manager(world).areaById(unit.presentObject);
                    demand(present,"Assigned bot's present area is missing during free(true)");
                    if(!present->availableAttackers[si].erase(actual))present->availableDefenders[si].erase(actual);
                    demand(side.assignedOrAvailable().erase(actual)==1,"Missing strategic committed bot");
                    side.activeUnits().insert(id(unit));
                    demand(!available.count(slot),"Original available release did not advance");
                    state.changed=true;
                }
            }else for(int slot:available){
                const auto* values=strengths(world,information(world,managedBot(world,slot).currentEquipment));
                if(values)add(*values,attack);
            }
        }
        for(int slot:area->presentUnits[si]){
            const auto* values=strengths(world,information(world,managedBot(world,slot).currentEquipment));
            if(values)state.unallocatedStrength=truncate(float(state.unallocatedStrength)+average(*values,world));
        }
        for(int slot:area->assignedUnits[si]){
            const auto* values=strengths(world,information(world,managedBot(world,slot).currentEquipment));
            if(values)add(*values,area->firstAssignedStrength[si]);
        }
    }
    state.unallocatedStrength=truncate(float(state.unallocatedStrength)-(defenceAverage+attackAverage));
}

void originalAiDistributeStrategicResources(AiStrategicSide& side,const World& world){
    const auto& registry=manager(world);
    demand(bool(world.maximumBots),"Resource distribution needs the current settings maximum bots");
    const int maximum=world.maximumBots();
    demand(maximum>=0,"Invalid original distribution scratch allocation");
    const std::vector<uint8_t> scratch(size_t(maximum),0); // allocated, zeroed and freed therein
    const auto& states=side.map().friendlyStates();
    float desiredAttack,desiredDefence;
    if(states[23]==0){desiredAttack=1;desiredDefence=0;}
    else if(states[24]==0 && states[25]==0){desiredAttack=0;desiredDefence=1;}
    else{desiredAttack=side.strategies().current().aggression;desiredDefence=1.f-side.strategies().current().aggression;}
    auto& state=side.allocation();
    const auto si=teamIndex(side);
    auto& active=side.activeUnits();
    bool lastDefence=true;
    for(auto it=active.begin();it!=active.end();){
        const int slot=*it;
        auto* unit=side.roster().info(slot);
        if(!unit){++it;continue;}
        demand(unit->bot && unit->bot->equipmentHandle,"Resource allocation needs the retained roster bot's handle");
        const auto* info=information(world,unit->bot->equipmentHandle());
        if(!info){++it;continue;}
        auto* area=registry.areaById(unit->presentObject);
        if(!area){
            if(!(info->flags&8u)){++it;continue;}
            const auto position=info->position();
            const auto& ground=world.orders.ground;
            demand(ground.unitEquipmentType && world.orders.vehicleGroup,"Missing strategic equipment type or group");
            const int equipment=ground.unitEquipmentType(*info);
            int mobile=-1;
            if(info->flags&4u){
                demand(bool(ground.mobileSearchType),"Missing original mobile template type");
                mobile=ground.mobileSearchType(*info);
            }
            const int group=world.orders.vehicleGroup(equipment);
            float best=0;
            for(auto* next:registry.areas()){
                demand(next,"Missing candidate object in filtered gravity search");
                if(!eligible(registry,*next,group,equipment) ||
                        (mobile!=-1 && originalAiLandingZoneUser(registry.areaFor(*next).landingZoneUsers,mobile)))continue;
                const float value=originalAiStrategicAreaGravity(next->spatial,position,side.side());
                if(value<=best)continue;
                best=value;area=next;
            }
            if(!area){++it;continue;}
            unit->assignedObject=-1;
            unit->presentObject=areaId(*area);
            area->presentUnits[si].insert(id(*unit));
            (void)id(*unit); // Side +e4 find result unused.
            active.insert(id(*unit));
        }else area->presentUnits[si].insert(slot);
        if(areaId(*area)!=record(side,slot).lastOrderedSquare){
            (void)retain(side,*area,slot,world,true);
            auto& recipient=record(side,slot);
            recipient.field14=float(gameTime(world));
            recipient.lastOrderedSquare=areaId(*area);
        }
        const auto* values=strengths(world,info);
        demand(values,"Allocation requires IPIUnit strategic strengths");
        const int32_t assigned=int32_t(uint32_t(state.attackStrength)+uint32_t(state.defenceStrength));
        bool attack=desiredAttack>=.5f;
        if(assigned!=0)attack=desiredAttack>0 && (desiredDefence<=0 || float(state.attackStrength)/float(assigned)<=desiredAttack);
        auto& allocated=attack ? state.attackStrength : state.defenceStrength;
        allocated=truncate(float(allocated)+(*values)[attack ? 0 : 1]);
        state.unallocatedStrength=truncate(float(state.unallocatedStrength)-average(*values,world));
        lastDefence=!attack;
        auto& assigning=record(side,slot);
        auto* target=manager(world).areaById(assigning.presentObject);
        demand(target,"BotInfo::assign lost its present area");
        (attack ? target->availableAttackers[si] : target->availableDefenders[si]).insert(id(assigning));
        it=active.erase(it);
        side.assignedOrAvailable().insert(id(assigning));
    }
    const float total=float(int32_t(uint32_t(state.attackStrength)+uint32_t(state.defenceStrength)+uint32_t(state.unallocatedStrength)));
    if(total==0){state.releaseAttackers=state.releaseDefenders=false;return;}
    state.releaseAttackers=!(float(state.attackStrength)/total<=1.2f*desiredAttack) && !lastDefence;
    state.releaseDefenders=!(float(state.defenceStrength)/total<=1.2f*desiredDefence) && lastDefence;
    if(state.releaseAttackers || state.releaseDefenders)state.changed=true;
}

namespace {
uint32_t count(AiStrategicSide& side,bool attack){
    const auto& s=side.strategies().current();
    const auto& n=attack ? s.numberOfAttacks : s.numberOfDefences;
    demand(n.has_value(),"Strategy allocation count has no authored value");
    return *n;
}
bool neighbour(const Area& area,int status,int side){
    for(auto* n:area.neighbours){
        demand(n,"Missing strategic neighbour in allocation score");
        if(n->tacticalStatus(side)==status)return true;
    }
    return false;
}
float defenceNeed(const Area& area,int team){
    const size_t si=size_t(team-1);
    const auto& state=area.sides[si];
    if(state.status!=0)return 0.f;
    const float base=(state.temperature+state.enemyStrength)*(2.f-originalAiSCurve(area.ownedDefenseInput[si]));
    if(neighbour(area,1,team))return float(double(base)*1.5);
    if(neighbour(area,2,team))return float(double(base)*1.25);
    return base;
}
float attackValue(const Area& area,int team){
    const size_t si=size_t(team-1);
    const auto& state=area.sides[si];
    const float own=area.ownedDefenseInput[si];
    float base=0;
    if(state.status!=0 && neighbour(area,0,team)){
        base=state.temperature*(1.f+own);
        if(!neighbour(area,1,team))
            base=neighbour(area,2,team) ? float(double(base)*1.5) : float(double(base)*1.25);
    }
    const auto& enemyDefence=area.strategicStatistics[si].values[1]; // +8 on strategic EnemyStatistics
    demand(enemyDefence.has_value(),"Area attack cost needs the second strategic sample lane");
    const float cost=(*enemyDefence*std::fma(-.5f,own,1.5f))*(1.f+state.control);
    return base-cost;
}
float assignedRatio(const Area& area,size_t si){
    const auto& state=area.sides[si];
    const int desired=state.enemyStrategicStrength;
    if(desired==0)return 1.f;
    demand(!(state.assignedStrength==INT32_MIN && desired==-1),"Invalid original signed strength division");
    return float(state.assignedStrength/desired); // retail divw, then float conversion
}
float adjustedPriority(const World& world,const Area& area,int team,float base,bool attack){
    // Preserve the original threshold and authored eligibility, including
    // zero-value objectives. Only the relative preference may change.
    if(!(base>.1f)||!world.orders.objectiveWeight)return base;
    const float bias=world.orders.objectiveWeight(areaId(area),team,attack);
    return std::max(.100001f,base*bias);
}
struct Square {int id;float value;AiAreaRole role=AiAreaRole::Transit;};
using Squares=std::list<Square>;
template<class F> void eachCategory(const World& world,F action){
    const auto& registry=manager(world);
    if(registry.categories().empty()){action(registry.areas());return;}
    for(size_t i=0;i<registry.categories().size();++i)action(registry.categoryMembers(i));
}
Area* lookup(const World& world,int identity){return manager(world).areaById(identity);}
int release(AiStrategicSide& side,const Area& area,const World& world){
    demand(bool(world.areaUpdate),"Missing area release owner");
    return originalAiReleaseAssignedResources(area,side.side(),world.areaUpdate(side));
}
// The retail heap stops on equal values and chooses the right child on a
// sibling tie. Each comparison uses integer division of assigned/wanted.
class AllocationQueue {
    std::vector<Area*> entries_;
    size_t si_;
public:
    explicit AllocationQueue(size_t si):si_(si){}
    bool empty()const{return entries_.empty();}
    void push(Area& entry){
        size_t i=entries_.size();
        entries_.push_back(&entry);
        while(i){
            const size_t parent=(i-1)/2;
            if(!(assignedRatio(entry,si_)<assignedRatio(*entries_[parent],si_)))break;
            entries_[i]=entries_[parent];
            i=parent;
        }
        entries_[i]=&entry;
    }
    Area& pop(){
        auto* top=entries_.front();
        auto* replacement=entries_.back();
        entries_.pop_back();
        if(entries_.empty())return *top;
        size_t i=0;
        while(i*2+1<entries_.size()){
            size_t child=i*2+1;
            if(child+1<entries_.size() && !(assignedRatio(*entries_[child],si_)<assignedRatio(*entries_[child+1],si_)))++child;
            if(assignedRatio(*replacement,si_)<=assignedRatio(*entries_[child],si_))break;
            entries_[i]=entries_[child];
            i=child;
        }
        entries_[i]=replacement;
        return *top;
    }
};
// 0x8d3fc8 and 0x8d47dc. The retail comparison advances the left list
// for ordered >=; an unordered right value moves before the current left.
void sortSquares(Squares& squares){
    if(squares.size()<2)return;
    Squares right;
    right.splice(right.begin(),squares,std::next(squares.begin(),squares.size()/2),squares.end());
    sortSquares(squares);sortSquares(right);
    for(auto left=squares.begin();left!=squares.end() && !right.empty();++left){
        auto end=right.begin();
        while(end!=right.end() && !(end->value>=left->value))++end;
        squares.splice(left,right,right.begin(),end);
    }
    squares.splice(squares.end(),right);
}
void rank(Squares& squares){sortSquares(squares);squares.reverse();}
}

void originalAiDistributeDefence(AiStrategicSide& side,const World& world){
    if(count(side,false)==0)return;
    const size_t si=teamIndex(side);
    eachCategory(world,[&](const auto& entries){
        Squares ranked;
        int released=0;
        for(const auto* area:entries){
            if(!area)continue; // sparse category slots
            const float value=adjustedPriority(world,*area,side.side(),defenceNeed(*area,side.side()),false);
            if(!(value<=.1f))ranked.push_back({areaId(*area),value});
            else if(value<=0 && !area->firstAssignedStrength[si])
                released+=release(side,*area,world);
        }
        rank(ranked);
        uint32_t index=0;
        float cutoff=0;
        auto pos=ranked.begin();
        for(;pos!=ranked.end();++pos){
            if(++index==2u*count(side,false))cutoff=pos->value;
            else if(index>2u*count(side,false) && pos->value<.9f*cutoff)break;
        }
        for(auto it=pos;it!=ranked.end();++it){
            auto* area=lookup(world,it->id);
            if(area && !area->firstAssignedStrength[si])released+=release(side,*area,world);
        }
        ranked.erase(pos,ranked.end());
        auto& state=side.allocation();
        if(state.releaseDefenders && !state.changed && !released){
            ranked.reverse();
            for(const auto& sq:ranked){
                auto* area=lookup(world,sq.id);
                if(area && !area->firstAssignedStrength[si] && release(side,*area,world)>0)break;
            }
            return;
        }
        AllocationQueue queue(si);
        uint32_t selected=0;
        for(const auto& sq:ranked){
            auto* area=lookup(world,sq.id);
            if(!area)continue;
            area->firstAssignedStrength[si]=false;
            queue.push(*area);
            if(++selected>=count(side,false))break;
        }
        while(!queue.empty()){
            auto& area=queue.pop();
            if(originalAiCollectAdditionalStrategicResources(side,area,1,world))queue.push(area);
        }
    });
}

void originalAiDistributeAttack(AiStrategicSide& side,const World& world){
    if(count(side,true)==0)return;
    const size_t si=teamIndex(side);
    eachCategory(world,[&](const auto& entries){
        Squares ranked,selected;
        int available=0,released=0;
        for(const auto* area:entries){
            if(!area)continue;
            const float value=adjustedPriority(world,*area,side.side(),attackValue(*area,side.side()),true);
            available+=int(area->availableAttackers[si].size());
            if(!(value<=.1f)){
                const auto id=areaId(*area);
                const auto role=world.orders.areaRole?world.orders.areaRole(id,side.side()):AiAreaRole::Transit;
                ranked.push_back({id,value,role});
            }
        }
        // A high-temperature base may be explicitly uncapturable for this
        // team. Prefer a legal attack when SAI has one in this category.
        // Keep non-flag objectives, intermediate legs, scripted maneuvers
        // and maps whose only objective is to raid a permanent base.
        if(std::any_of(ranked.begin(),ranked.end(),[](const auto& s){return s.role==AiAreaRole::Capture;})){
            for(auto it=ranked.begin();it!=ranked.end();){
                if(it->role!=AiAreaRole::Protected){++it;continue;}
                auto* area=lookup(world,it->id);
                if(area&&area->firstAssignedStrength[si]&&!area->assignedUnits[si].empty())
                    released+=release(side,*area,world);
                it=ranked.erase(it);
            }
        }
        rank(ranked);
        uint32_t n=0;
        float cutoff=0;
        auto pos=ranked.begin();
        for(;pos!=ranked.end();++pos){
            if(++n<=count(side,true))cutoff=pos->value;
            else if(n>2u*count(side,true) || pos->value<.8f*cutoff)break;
        }
        for(auto it=pos;it!=ranked.end();++it){
            auto* area=lookup(world,it->id);
            if(area && area->firstAssignedStrength[si])released+=release(side,*area,world);
        }
        ranked.erase(pos,ranked.end());
        const auto& state=side.allocation();
        if(state.releaseAttackers && !state.changed && !released && !ranked.empty()){
            ranked.pop_back(); // 625d28..625da0: loop enters with false; erase [last,end).
            ranked.reverse();
            for(const auto& sq:ranked){
                auto* area=lookup(world,sq.id);
                if(area && area->firstAssignedStrength[si] && release(side,*area,world)>0)break;
            }
            return;
        }
        for(auto it=ranked.begin();it!=ranked.end() && selected.size()<=count(side,true);){
            auto* area=lookup(world,it->id);
            if(area && area->firstAssignedStrength[si]){
                auto moving=it++;
                selected.splice(selected.end(),ranked,moving);
            }else ++it;
        }
        for(auto it=ranked.begin();selected.size()<=count(side,true) && it!=ranked.end();++it)
            selected.push_back(*it); // intentional copy; original retains ranked entry
        for(auto it=selected.begin();it!=selected.end();){
            auto* area=lookup(world,it->id);
            if(!area){it=selected.erase(it);continue;}
            area->firstAssignedStrength[si]=true;
            int collected=0;
            if(originalAiCollectStrategicResources(side,*area,collected,world) || assignedRatio(*area,si)>.1f){
                available-=collected;
                ++it;
            }else{
                if(!ranked.empty())selected.splice(selected.end(),ranked,ranked.begin());
                it=selected.erase(it);
            }
        }
        AllocationQueue queue(si);
        for(const auto& sq:selected){
            auto* area=lookup(world,sq.id);
            if(area)queue.push(*area);
        }
        while(!queue.empty()){
            auto& area=queue.pop();
            if(originalAiCollectAdditionalStrategicResources(side,area,1,world)){
                queue.push(area);
                --available;
            }
        }
        // Reassign only after the native strategy has selected its
        // objectives and consumed the available attack force. Reuse its
        // normal connection, booking and order generation transaction.
        const auto& states=side.map().friendlyStates();
        if(world.orders.releaseGuard&&side.strategies().current().aggression>0&&
           (states[24]!=0||states[25]!=0)){
            for(const auto& sq:selected){
                auto* goal=lookup(world,sq.id);
                if(goal&&goal->firstAssignedStrength[si]&&goal->tacticalStatus(side.side())!=0)
                    reinforceStrategicAttack(side,*goal,world);
            }
        }
        while(available>0 && !ranked.empty()){
            auto* area=lookup(world,ranked.front().id);
            if(area){
                area->firstAssignedStrength[si]=true;
                int collected=0;
                (void)originalAiCollectStrategicResources(side,*area,collected,world);
                available-=collected;
            }
            ranked.pop_front();
        }
    });
}

void originalAiDistributeWithNoAreas(AiStrategicSide& side,const World& world){
    const size_t si=teamIndex(side);
    eachCategory(world,[&](const auto& entries){
        std::vector<int> ids;
        for(const auto* area:entries)if(area)ids.push_back(areaId(*area));
        for(const int object:ids){
            auto* area=lookup(world,object);
            if(!area)continue;
            for(bool attack:{false,true}){
                area->firstAssignedStrength[si]=attack;
                const auto size=(attack ? area->availableAttackers[si] : area->availableDefenders[si]).size();
                if(size)(void)originalAiCollectAdditionalStrategicResources(side,*area,int(size),world);
            }
        }
    });
}
}
