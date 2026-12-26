// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_astar.hpp"
#include "binary.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace bf { namespace {
int32_t manhattan(AiMapPosition a,AiMapPosition b){
    auto d=std::abs(int64_t(a.x)-b.x)+std::abs(int64_t(a.z)-b.z);
    demand(d<=INT32_MAX,"Native AI guard: strategic distance exceeds signed cost");return int32_t(d);
}
bool inside(const AiStrategicMap& m,AiMapPosition p){return p.x<(m.width()<<6)&&p.z<(m.height()<<6);}
}
AiStrategicSearch::AiStrategicSearch(const AiStrategicMap& m,AiMapPosition a,AiMapPosition b,float t,AiSearchBounds bounds)
    :map_(&m),start_(m.position(a.x,a.z,a.layer)),goal_(m.position(b.x,b.z,b.layer)),bounds_(bounds){
    const float scaled=5.f*t; // fmuls then fctiwz, 0x64cc6c..94
    demand(std::isfinite(scaled)&&double(scaled)>=INT32_MIN&&double(scaled)<2147483648.,"Native AI guard: invalid goal tolerance");
    tolerance_=int32_t(scaled);
}
int32_t AiStrategicSearch::estimate(AiMapPosition p)const{return manhattan(p,goal_);}
bool AiStrategicSearch::isGoal(AiMapPosition p)const{
    return p.x/64==goal_.x/64&&p.z/64==goal_.z/64&&p.layer==goal_.layer&&
        (map_->cell(p.x,p.z).packed[8]&(1u<<(p.layer+4)))&&estimate(p)<=tolerance_;
}
std::optional<AiStrategicStep> AiStrategicSearch::successor(AiMapPosition p,unsigned direction)const{
    demand(direction<16&&p.layer<4,"Native AI guard: invalid strategic direction/layer");
    const auto layer=direction&3;AiMapPosition adjacent=p;bool linked=false;
    switch(direction>>2){
    case 0:linked=(map_->cell(p.x,p.z).word>>(p.layer*4))&(1u<<layer);adjacent.z+=64;break;
    case 1:linked=((map_->cell(p.x,p.z).word>>16)>>(p.layer*4))&(1u<<layer);adjacent.x+=64;break;
    case 2:adjacent.z-=64;if(inside(*map_,adjacent)){const auto& c=map_->cell(adjacent.x,adjacent.z);
        linked=(c.packed[8]&(1u<<(layer+4)))&&((c.word>>(layer*4))&(1u<<p.layer));}break;
    case 3:adjacent.x-=64;if(inside(*map_,adjacent)){const auto& c=map_->cell(adjacent.x,adjacent.z);
        linked=(c.packed[8]&(1u<<(layer+4)))&&(((c.word>>16)>>(layer*4))&(1u<<p.layer));}break;
    }
    if(!linked)return {};
    // Positive-direction edges trust the authored packed map in retail.
    // position() guards corrupt out-of-world edges instead of reading OOB.
    const auto next=map_->position(adjacent.x,adjacent.z,layer);
    const auto axis=[](uint32_t n,int32_t lo,int32_t hi){return lo==hi||(int64_t(n)>=lo&&int64_t(n)<hi);};
    if(!axis(next.x,bounds_.minX,bounds_.maxX)||!axis(next.z,bounds_.minZ,bounds_.maxZ))return {};
    const auto cost=manhattan(p,next);
    if(cost==0x100000)return {}; // original invalid-cost sentinel
    return AiStrategicStep{next,cost,estimate(next),direction};
}
std::unique_ptr<AiAStarQuery> AiStrategicSearch::clone()const{return std::make_unique<AiStrategicSearch>(*this);}
std::vector<AiSearchSuccessor> AiStrategicSearch::successors(const AiSearchPoint& p)const{
    std::vector<AiSearchSuccessor> out;collect(p,out);return out;
}
void AiStrategicSearch::collect(const AiSearchPoint& p,std::vector<AiSearchSuccessor>& out)const{
    out.clear();
    for(unsigned direction=0;direction<16;++direction)if(auto s=successor(p.position,direction))
        out.push_back({{s->position,int32_t(s->position.layer),s->estimate},float(s->cost)});
}
struct AiAStar::Impl {
    struct Node {AiMapPosition pos;int32_t data=0,h=0,g=0,f=0;size_t queue=0;Node* hashNext=nullptr;Node* parent=nullptr;};
    AiAStarRandom random;
    std::array<uint32_t,8> constructorRandom{};
    // Fixed addresses are required by heap links, hash chains and parent
    // pointers. Allocate in pages on demand and keep only two between jobs.
    static constexpr size_t page=128;
    std::vector<std::unique_ptr<Node[]>> pages;
    size_t allocated=0;
    std::vector<AiSearchSuccessor> neighbors;
    std::vector<Node*> heap{nullptr};
    std::array<Node*,1009> open{},closed{};
    std::array<Node*,256> scratch{};
    size_t scratchCount=0;
    std::unique_ptr<AiAStarQuery> search;
    Node *start=nullptr,*last=nullptr;
    AiSearchResult result=AiSearchResult::Failed;
    AiAStarStatistics stats;
    bool hosted=false;
    explicit Impl(AiAStarRandom r):random(std::move(r)){
        demand(bool(random.cRandom)&&bool(random.uniform),"AStar requires both original shared random streams");
        heap.reserve(4001);for(auto& value:constructorRandom)value=random.cRandom();pages.reserve(4);
    }
    void clearNodes(){
        allocated=0;heap.resize(1);open.fill(nullptr);closed.fill(nullptr);scratch.fill(nullptr);
        start=last=nullptr;stats.allocated=stats.open=0;
        if(pages.size()>2)pages.resize(2);
    }
    Node* newNode(){
        if(allocated==16384)return nullptr;
        const size_t block=allocated/page;
        if(block==pages.size())pages.push_back(std::make_unique<Node[]>(page));
        auto* node=&pages[block][allocated%page];
        ++allocated;
        *node=Node{};
        return node;
    }
    static size_t bucket(const Node* n){const uint32_t wrapped=n->pos.x*17u+n->pos.z*31u;return size_t(std::abs(int32_t(wrapped)%1009));}
    static Node* find(const Node* n,const std::array<Node*,1009>& hash){
        for(auto p=hash[bucket(n)];p;p=p->hashNext)if(p->pos.x==n->pos.x&&p->pos.z==n->pos.z&&p->data==n->data)return p;return nullptr;
    }
    static void insert(Node* n,std::array<Node*,1009>& hash){auto& head=hash[bucket(n)];n->hashNext=head;head=n;}
    static void erase(Node* n,std::array<Node*,1009>& hash){auto p=&hash[bucket(n)];while(*p&&*p!=n)p=&(*p)->hashNext;
        demand(*p==n,"AStar hash membership corrupted");*p=n->hashNext;n->hashNext=nullptr;}
    bool less(const Node* a,const Node* b){if(a->f!=b->f)return a->f<b->f;++stats.tieComparisons;return random.uniform()<.5f;}
    void upward(Node* n){size_t i=n->queue;while(i!=1){const auto parent=i>>1;if(!less(n,heap[parent]))break;
        heap[i]=heap[parent];heap[i]->queue=i;i=parent;heap[i]=n;n->queue=i;}}
    void push(Node* n){insert(n,open);if(n->queue&&n->queue<heap.size()&&heap[n->queue]==n){upward(n);return;}
        heap.push_back(n);n->queue=heap.size()-1;upward(n);}
    Node* pop(){Node* out=heap[1];out->queue=0;Node* held=heap.back();heap.pop_back();held->queue=0;size_t i=1;
        // Retail keeps descending even when held <= selected child. Replacing
        // this with a standard heap changes tie RNG consumption and routes.
        while((i<<1)<heap.size()){i*=2;if(i+1<heap.size()&&less(heap[i+1],heap[i]))++i;
            if(less(heap[i],held)){heap[i>>1]=heap[i];heap[i]->queue=i>>1;}
            else {heap[i>>1]=held;held->queue=i>>1;held=heap[i];}}
        if(i<heap.size()){heap[i]=held;held->queue=i;}erase(out,open);return out;
    }
};
AiAStar::AiAStar(AiAStarRandom r):impl_(std::make_unique<Impl>(std::move(r))){}
AiAStar::~AiAStar()=default;
void AiAStar::hostedScheduling(bool enabled){impl_->hosted=enabled;}
AiSearchResult AiAStar::resume(double budget,const std::function<double()>& clock){
    demand(impl_->search&&impl_->result==AiSearchResult::Pending,"Native AI guard: resume requires pending search");
    return perform(*impl_->search,true,budget,clock);
}
AiSearchResult AiAStar::perform(const AiAStarQuery& query,bool resume,double budget,const std::function<double()>& clock){
    demand(bool(clock)&&std::isfinite(budget),"AStar requires original timer and finite budget");auto& s=*impl_;
    const bool admission=s.hosted&&budget<=0.;
    const double deadline=admission?0.:clock()+budget;
    if(!resume){s.search=query.clone();s.clearNodes();s.stats={};auto goal=s.newNode();const auto g=s.search->initializeGoal();goal->pos=g.position;goal->data=g.data;
        s.start=s.newNode();const auto a=s.search->initializeStart();s.start->pos=a.position;s.start->data=a.data;s.start->h=a.estimate;s.start->f=s.start->h;
        s.stats.iterationsLeft=std::min(s.search->maximumIterations(),16384);
        s.scratchCount=s.search->maximumNeighbors();demand(s.scratchCount<=s.scratch.size(),"Native AI guard: query exceeds original successor capacity");s.push(s.start);
    }else demand(s.search&&s.result==AiSearchResult::Pending,"Native AI guard: resume requires pending search");
    auto current=s.start;bool found=false,timedOut=false;
    // Preserve zero-work admission. In a hosted game a positive slice
    // must advance the frontier, even on a slow virtual monotonic timer.
    // Check again after a small bounded group of complete expansions.
    unsigned untilClock=s.hosted?8u:0u;
    while(true){
        if(admission){timedOut=true;break;}
        if(!untilClock){
            timedOut=!(clock()<deadline);
            if(timedOut)break;
            untilClock=s.hosted?8u:1u;
        }
        --untilClock;
        if(s.heap.size()<2)break;
        if(--s.stats.iterationsLeft<=0)break;current=s.pop();++s.stats.expanded;
        AiSearchPoint currentPoint{current->pos,current->data,current->h};
        if(s.search->reached(currentPoint)){current->pos=currentPoint.position;current->data=currentPoint.data;found=true;break;}
        bool exhausted=false;for(size_t i=0;i<s.scratchCount;++i)if(!s.scratch[i]){s.scratch[i]=s.newNode();if(!s.scratch[i]){exhausted=true;break;}}
        if(exhausted)break;
        std::array<int32_t,256> costs{};size_t count=0;
        s.search->collect(currentPoint,s.neighbors);
        for(const auto& step:s.neighbors){
            demand(count<s.scratch.size(),"Native AI guard: successor capacity exceeded");
            auto n=s.scratch[count];demand(n,"AStar successor scratch missing");n->pos=step.point.position;n->data=step.point.data;n->h=step.point.estimate;
            demand(std::isfinite(step.cost)&&double(step.cost)>=INT32_MIN&&double(step.cost)<2147483648.,"Native AI guard: successor float cost outside fctiwz signed range");
            costs[count++]=int32_t(step.cost); // original fctiwz
        }
        s.scratchCount=count;
        for(size_t i=0;i<count;++i){auto candidate=s.scratch[i];auto n=Impl::find(candidate,s.open);const bool inOpen=n!=nullptr;
            if(!n)n=Impl::find(candidate,s.closed);const bool inClosed=!inOpen&&n; if(!n)n=candidate;
            s.stats.edgeCostSum+=uint32_t(costs[i]);++s.stats.edgeCount;
            const int32_t cost=int32_t(uint32_t(current->g)+uint32_t(costs[i]));
            // Equal-cost arrivals at a closed (X, Z, layer) state have
            // already produced exactly these successors. A cheaper route
            // can still reopen it. Preserve the original open-queue ties.
            if(s.hosted&&inClosed&&n->g==cost&&n->h==candidate->h&&
               n->pos.layer==candidate->pos.layer)continue;
            if((!inOpen&&!inClosed)||cost<=n->g){n->parent=current;n->g=cost;n->h=candidate->h;n->f=int32_t(uint32_t(cost)+uint32_t(n->h));n->data=candidate->data;
                if(!inOpen&&!inClosed)s.scratch[i]=nullptr;if(inClosed)Impl::erase(n,s.closed);
                if(!inOpen)s.push(n);else if(!inClosed)s.upward(n);}
        }
        Impl::insert(current,s.closed);
    }
    s.last=current;
    if(timedOut)s.result=AiSearchResult::Pending;
    else {s.search.reset();s.result=found?AiSearchResult::Found:AiSearchResult::Failed;if(!found)s.clearNodes();}
    return s.result;
}
std::vector<AiMapPosition> AiAStar::copyPath(size_t capacity,std::vector<int32_t>* data)const{
    const auto& s=*impl_;demand(s.result==AiSearchResult::Found,"AStar path requested before completed success");
    std::vector<AiMapPosition> path;std::vector<int32_t> values;auto n=s.last;
    while(n){demand(path.size()<16384,"Native AI guard: cyclic path parent chain");path.push_back(n->pos);values.push_back(n->data);n=n->parent;}
    std::reverse(path.begin(),path.end());std::reverse(values.begin(),values.end());path.resize(std::min(path.size(),capacity));values.resize(path.size());
    if(data)*data=std::move(values);return path;
}
std::vector<AiMapPosition> AiAStar::consumePath(){std::vector<int32_t> data;auto path=copyPath(16384,&data);for(size_t i=0;i<path.size();++i)path[i].layer=uint32_t(data[i]);restore();return path;}
void AiAStar::restore(){auto& s=*impl_;s.clearNodes();s.search.reset();s.result=AiSearchResult::Failed;}
AiAStarStatistics AiAStar::statistics()const{auto out=impl_->stats;out.allocated=impl_->allocated;out.open=impl_->heap.size()-1;return out;}
AiAStarPool::AiAStarPool(AiAStarRandom r):random_(std::move(r)){demand(bool(random_.cRandom)&&bool(random_.uniform),"AStar pool requires shared original random streams");}
void AiAStarPool::hostedScheduling(bool enabled){
    hosted_=enabled;
    for(auto& slot:entries_)if(slot.search)slot.search->hostedScheduling(enabled);
}
void AiAStarPool::resize(uint32_t count){demand(count<=INT32_MAX,"Native AI guard: resource ID exceeds signed interface");
    if(count<count_)for(size_t i=count;i<count_;++i){if(!entries_[i].busy)entries_[i].search.reset();auto f=std::find(free_.begin(),free_.end(),int(i));if(f!=free_.end())free_.erase(f);}
    for(size_t i=count_;i<count;++i){if(i==entries_.size())entries_.push_back({});auto& e=entries_[i];if(!e.search){e.search=std::make_unique<AiAStar>(random_);e.search->hostedScheduling(hosted_);e.busy=false;free_.push_back(int(i));}}
    count_=count;
}
bool AiAStarPool::require(int& id){while(!free_.empty()&&size_t(free_.front())>=count_)free_.erase(free_.begin());if(free_.empty())return false;
    id=free_.front();free_.erase(free_.begin());entries_[id].busy=true;return true;}
AiAStar& AiAStarPool::resource(int id){demand(id>=0&&size_t(id)<entries_.size()&&entries_[id].search&&entries_[id].busy,"Native AI guard: resource is not acquired");return *entries_[id].search;}
void AiAStarPool::release(int& id){auto& search=resource(id);auto& e=entries_[id];if(size_t(id)<count_){search.restore();free_.push_back(id);}else e.search.reset();e.busy=false;id=-1;}
}
