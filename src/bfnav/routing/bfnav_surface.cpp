// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/routing/bfnav_surface.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <queue>
namespace bf::bfnav {namespace {
uint64_t key(int x,int z){return (uint64_t(uint32_t(x))<<32)|uint32_t(z);}
float dot(V3 a,V3 b){return simd_dot(a,b);}
float flat(V3 a){return std::hypot(a.x,a.z);}
float distance(V3 a){return std::sqrt(dot(a,a));}
V3 closest(V3 p,const Triangle& t){
    const V3 ab=t.b-t.a,ac=t.c-t.a,ap=p-t.a;const float d1=dot(ab,ap),d2=dot(ac,ap);
    if(d1<=0&&d2<=0)return t.a;
    const V3 bp=p-t.b;const float d3=dot(ab,bp),d4=dot(ac,bp);if(d3>=0&&d4<=d3)return t.b;
    const float vc=d1*d4-d3*d2;if(vc<=0&&d1>=0&&d3<=0)return t.a+ab*(d1/(d1-d3));
    const V3 cp=p-t.c;const float d5=dot(ab,cp),d6=dot(ac,cp);if(d6>=0&&d5<=d6)return t.c;
    const float vb=d5*d2-d1*d6;if(vb<=0&&d2>=0&&d6<=0)return t.a+ac*(d2/(d2-d6));
    const float va=d3*d6-d5*d4;if(va<=0&&d4-d3>=0&&d5-d6>=0)return t.b+(t.c-t.b)*((d4-d3)/((d4-d3)+(d5-d6)));
    const float sum=va+vb+vc;return std::fabs(sum)>1e-12f?t.a+ab*(vb/sum)+ac*(vc/sum):t.a;
}
std::optional<float> surface(const Triangle& t,float x,float z){
    const V3 a=t.b-t.a,b=t.c-t.a;
    const float den=a.x*b.z-a.z*b.x;
    const V3 n={a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
    const float l=distance(n);
    // Collision meshes use mixed winding across formats; clearance and
    // live support checks reject inaccessible undersides and low ceilings.
    if(l<1e-6f||std::fabs(n.y)/l<.60f||std::fabs(den)<1e-7f)return {};
    const float dx=x-t.a.x,dz=z-t.a.z,u=(dx*b.z-dz*b.x)/den,v=(a.x*dz-a.z*dx)/den;
    if(u<-.0001f||v<-.0001f||u+v>1.0001f)return {};
    const float y=t.a.y+a.y*u+b.y*v;return std::isfinite(y)?std::optional<float>(y):std::nullopt;
}
}
std::optional<RoadWalls::Hit> RoadWalls::query(V3 origin,V3 forward,float width,float from,float to,bool any)const{
    if(edges.empty())return {};
    const V3 right={forward.z,0,-forward.x};
    std::optional<Hit> result;
    auto inspect=[&](size_t first,size_t endIndex){
        for(size_t i=first;i<endIndex;++i){
            const auto& edge=edges[i];
            const auto start=edge.a-origin,end=edge.b-origin;
            const float z0=dot(start,forward),z1=dot(end,forward);
            if(std::max(z0,z1)<from||std::min(z0,z1)>to)continue;
            const float x0=dot(start,right),x1=dot(end,right);
            if(std::min(x0,x1)>width||std::max(x0,x1)<-width)continue;
            float lo=0.f,hi=1.f;
            auto clip=[&](float a,float b,float minimum,float maximum){
                if(std::fabs(b-a)<1.e-6f)return a>=minimum&&a<=maximum;
                const float t0=(minimum-a)/(b-a),t1=(maximum-a)/(b-a);
                lo=std::max(lo,std::min(t0,t1));hi=std::min(hi,std::max(t0,t1));
                return lo<=hi;
            };
            if(!clip(x0,x1,-width,width)||!clip(z0,z1,from,to))continue;
            const float t=z0<z1?lo:hi;
            const float hit=z0+(z1-z0)*t;
            if(!result||hit<result->distance)result=Hit{hit,x0+(x1-x0)*(.5f*(lo+hi))};
            if(any)return true;
            to=std::min(to,hit+.001f);
        }
        return false;
    };
    // Cull whole colliders against a conservative envelope of this
    // particular arc sample. Keep edge order and exact clipping for
    // every overlapping block, including edges appended by parked hulls.
    size_t start=0;
    const float square=forward.x*forward.x+forward.z*forward.z;
    if(!blocks_.empty()&&edges.size()>=24&&square>.01f&&forward.y==0.f){
        const float scale=1.f/square;
        const V3 a=origin+forward*(from*scale),b=origin+forward*(to*scale);
        const float dx=std::fabs(right.x)*width*scale+.01f,dz=std::fabs(right.z)*width*scale+.01f;
        const float x0=std::min(a.x,b.x)-dx,x1=std::max(a.x,b.x)+dx;
        const float z0=std::min(a.z,b.z)-dz,z1=std::max(a.z,b.z)+dz;
        for(const auto& block:blocks_){
            if(block.end>edges.size())break;
            if(x0<=block.x1&&x1>=block.x0&&z0<=block.z1&&z1>=block.z0&&inspect(start,block.end))return result;
            start=block.end;
        }
    }
    inspect(start,edges.size());
    return result;
}
RoadWalls SurfaceNav::roadWalls(V3 centre,float reach,float bottom,float top,uint32_t groups,bool detailed)const{
    RoadWalls result;
    if(!(centre.x>=0&&centre.z>=0&&centre.x<size_&&centre.z<size_&&
         reach>0&&reach<=64.f&&top>bottom))return result;
    for(const auto id:candidates(centre.x,centre.z,reach)){
        const auto* selected=collision_->faces(id,detailed);
        if(!selected)continue;
        const auto& c=*selected;
        if(c.high.y<=bottom||c.low.y>=top)continue;
        if(c.sceneInstance<scene_.instances.size()){
            const auto& item=scene_.instances[c.sceneInstance];
            if(item.type=="obstacle"||(groups&item.collisionGroups))continue;
        }
        const size_t first=result.edges.size();
        for(const auto& face:c.triangles){
            const auto low=simd::min(face.a,simd::min(face.b,face.c));
            const auto high=simd::max(face.a,simd::max(face.b,face.c));
            if(high.y<=bottom||low.y>=top||low.x>centre.x+reach||low.z>centre.z+reach||
               high.x<centre.x-reach||high.z<centre.z-reach)continue;
            const V3 n=simd_cross(face.b-face.a,face.c-face.a);
            const float square=simd_length_squared(n);
            if(square<1.e-9f||n.y*n.y>=.30f*square)continue; // decks, slopes and floors
            // Clip before projecting. A roof, an underpass and a railing
            // beside the deck must retain their actual vertical intervals.
            std::array<V3,6> polygon{face.a,face.b,face.c},scratch;
            size_t count=3;
            auto clip=[&](float plane,bool above){
                size_t written=0;
                for(size_t j=0;j<count;++j){
                    const auto a=polygon[j],b=polygon[(j+1)%count];
                    const bool inA=above?a.y>=plane:a.y<=plane,inB=above?b.y>=plane:b.y<=plane;
                    if(inA)scratch[written++]=a;
                    if(inA!=inB)scratch[written++]=a+(b-a)*((plane-a.y)/(b.y-a.y));
                }
                count=written;
                std::copy_n(scratch.begin(),count,polygon.begin());
            };
            if(low.y<bottom)clip(bottom,true);
            if(high.y>top)clip(top,false);
            for(size_t j=0;j<count;++j){
                auto a=polygon[j],b=polygon[(j+1)%count];a.y=b.y=0;
                if(simd_length_squared(a-b)>.0001f){
                    if(result.edges.empty())result.edges.reserve(64);
                    result.edges.push_back({a,b});
                }
            }
        }
        if(first!=result.edges.size())
            result.blocks_.push_back({result.edges.size(),c.low.x,c.low.z,c.high.x,c.high.z});
    }
    return result;
}
SurfaceNav::SurfaceNav(const Scene& scene,float size,SampleGround ground,std::shared_ptr<const StaticCollision> shared)
    :scene_(scene),collision_(shared?std::move(shared):std::make_shared<StaticCollision>(scene)),
     size_(size),ground_(std::move(ground)){
    for(size_t i=0;i<collision_->size();++i){const auto& c=collision_->bounds(i);if(!active(i))continue;
        if(!std::isfinite(c.low.x)||!std::isfinite(c.low.z)||!std::isfinite(c.high.x)||!std::isfinite(c.high.z)||std::fabs(c.low.x)>1e6f||std::fabs(c.high.x)>1e6f||std::fabs(c.low.z)>1e6f||std::fabs(c.high.z)>1e6f)continue;
        const int x0=int(std::floor(c.low.x/tile)),x1=int(std::floor(c.high.x/tile)),z0=int(std::floor(c.low.z/tile)),z1=int(std::floor(c.high.z/tile));
        if(int64_t(x1-x0+1)*(z1-z0+1)>128){wide_.push_back(i);continue;}
        for(int x=x0;x<=x1;++x)for(int z=z0;z<=z1;++z)index_[key(x,z)].push_back(i);
    }
}
bool SurfaceNav::active(size_t i)const{const auto n=collision_->bounds(i).sceneInstance;return n>=scene_.instances.size()||!scene_.instances[n].moving;}
void SurfaceNav::beginFrame(unsigned columns,unsigned expansions){
    columnBudget_=columns;expansionBudget_=expansions;
    if(columns_.size()>65536||sceneRevision_!=scene_.poseSerial)columns_.clear();
    if(cachedFaces_>524288||patches_.size()>32768||sceneRevision_!=scene_.poseSerial){
        patches_.clear();cachedFaces_=0;
    }
    sceneRevision_=scene_.poseSerial;
}
std::vector<size_t> SurfaceNav::candidates(float x,float z,float r)const{
    std::vector<size_t> out=wide_;
    for(int ix=int(std::floor((x-r)/tile));ix<=int(std::floor((x+r)/tile));++ix)for(int iz=int(std::floor((z-r)/tile));iz<=int(std::floor((z+r)/tile));++iz){auto i=index_.find(key(ix,iz));if(i!=index_.end())out.insert(out.end(),i->second.begin(),i->second.end());}
    std::sort(out.begin(),out.end());out.erase(std::unique(out.begin(),out.end()),out.end());
    out.erase(std::remove_if(out.begin(),out.end(),[&](size_t i){const auto& c=collision_->bounds(i);return !active(i)||x+r<c.low.x||x-r>c.high.x||z+r<c.low.z||z-r>c.high.z;}),out.end());return out;
}
bool SurfaceNav::nearStructure(V3 p,float r)const{
    if(!std::isfinite(r)||r<0||r>32||!(p.x>=0&&p.z>=0&&p.x<size_&&p.z<size_))return false;
    auto close=[&](size_t i){
        const auto& c=collision_->bounds(i);
        return active(i)&&p.x+r>=c.low.x&&p.x-r<=c.high.x&&p.z+r>=c.low.z&&p.z-r<=c.high.z;
    };
    for(auto i:wide_)if(close(i))return true;
    for(int x=int(std::floor((p.x-r)/tile));x<=int(std::floor((p.x+r)/tile));++x)
        for(int z=int(std::floor((p.z-r)/tile));z<=int(std::floor((p.z+r)/tile));++z){
            auto it=index_.find(key(x,z));if(it==index_.end())continue;
            for(auto i:it->second)if(close(i))return true;
        }
    return false;
}
const std::vector<SurfaceNav::Face>& SurfaceNav::patch(float x,float z,bool detailed)const{
    constexpr float span=2.f,edge=span*.5f+.35f;
    const int tx=int(std::floor(x/span)),tz=int(std::floor(z/span));
    auto [it,created]=patches_.try_emplace(key(2*tx+int(detailed),tz));
    auto& result=it->second;
    if(!created)return result;
    const float cx=(tx+.5f)*span,cz=(tz+.5f)*span;
    for(auto id:candidates(cx,cz,edge)){
        const auto* selected=collision_->faces(id,detailed);
        if(!selected)continue;
        const auto& c=*selected;
        for(size_t i=0;i<c.triangles.size();++i){
            const auto& t=c.triangles[i];
            // Keep the full standing radius plus the barycentric tolerance.
            const auto lo=simd::min(t.a,simd::min(t.b,t.c)),hi=simd::max(t.a,simd::max(t.b,t.c));
            const float guard=edge+.001f+.00025f*std::max(hi.x-lo.x,hi.z-lo.z);
            if(lo.x>cx+guard||hi.x<cx-guard||lo.z>cz+guard||hi.z<cz-guard)continue;
            result.push_back({uint32_t(id),uint32_t(i)});
        }
    }
    cachedFaces_+=result.size();
    return result;
}
// The terrain can drop steeply just inside the start of a bridge. Use
// continuity from the last wheel contact instead of projecting a vehicle
// down to the riverbed or lifting it onto an unrelated upper floor.
std::optional<SurfaceNav::RoadSupport> SurfaceNav::roadSupport(V3 previous,V3 destination,uint32_t groups,bool detailed)const{
    if(!nearStructure(destination,.1f))return {};
    const auto contact=roadTrace(previous,destination,groups,detailed);
    if(!contact||contact->height<=destination.y+.001f)return {};
    return contact;
}
std::optional<SurfaceNav::RoadSupport> SurfaceNav::roadTrace(V3 previous,V3 destination,uint32_t groups,bool detailed)const{
    const float dx=destination.x-previous.x,dz=destination.z-previous.z;
    const float span=std::hypot(dx,dz);
    if(!(span<=12.f&&previous.x>=0&&previous.z>=0&&previous.x<size_&&previous.z<size_&&
         destination.x>=0&&destination.z>=0&&destination.x<size_&&destination.z<size_)||
       !std::isfinite(previous.y)||!std::isfinite(destination.y))return {};
    const int count=std::max(1,int(std::ceil(span/.55f)));
    const float sx=dx/count,sz=dz/count;
    const float reach=.26f+.72f*span/count;
    RoadSupport support{previous.y,{0,1,0}};
    for(int n=1;n<=count;++n){
        const float x=n==count?destination.x:previous.x+sx*n;
        const float z=n==count?destination.z:previous.z+sz*n;
        std::optional<RoadSupport> next;
        float closest=reach;
        for(const auto& face:patch(x,z,detailed)){
            const auto& c=*collision_->faces(face.collider,detailed);
            if(c.low.y>support.height+reach||c.high.y<support.height-reach)continue;
            if(c.sceneInstance<scene_.instances.size()){
                const auto& instance=scene_.instances[c.sceneInstance];
                if(instance.moving||instance.type=="obstacle"||(groups&instance.collisionGroups))continue;
            }
            const auto& t=c.triangles[face.triangle];
            if(t.material==110)continue; // Same exclusion as BFEnvironment vehicle probes.
            const auto y=surface(t,x,z);
            if(!y||std::fabs(*y-support.height)>closest)continue;
            const auto raw=simd_cross(t.b-t.a,t.c-t.a);
            const V3 normal=raw*((raw.y<0?-1.f:1.f)/distance(raw));
            // Continue on the same plane, including a sloped seam with
            // reversed triangle winding. Do not step onto low obstacles.
            const float back=*y+(normal.x*sx+normal.z*sz)/normal.y;
            if(std::fabs(back-support.height)>.26f)continue;
            closest=std::fabs(*y-support.height);
            next=RoadSupport{*y,normal};
        }
        if(!next){
            // A long step may begin on the approach and end on the deck.
            if(!ground_)return {};
            const auto ground=ground_(x,z);
            if(ground.normalY<.6f||ground.height<ground.water-.15f||
               std::fabs(ground.height-support.height)>reach)return {};
            support={ground.height,{0,1,0}};
        }else support=*next;
    }
    return support;
}
SurfaceNav::Screen SurfaceNav::screening(V3 feet,V3 source,uint32_t groups)const{
    const V3 delta=source-feet;
    const float length=flat(delta);
    if(!(length>1.f&&std::isfinite(length)&&std::isfinite(feet.y)&&std::isfinite(source.y))||
       !(feet.x>=0&&feet.z>=0&&feet.x<size_&&feet.z<size_))return {};
    const float reach=std::min(4.5f,length-.35f);
    const int count=std::max(1,int(std::ceil(reach/.52f)));
    Screen result;
    const auto low=feet+V3{0,.66f,0},high=feet+V3{0,1.45f,0};
    const auto below=(source-low)*(reach/length),above=(source-high)*(reach/length);
    const bool scene=nearStructure(feet,reach);
    auto crossed=[](V3 origin,V3 segment,const Triangle& t){
        const V3 e1=t.b-t.a,e2=t.c-t.a;
        const auto p=simd_cross(segment,e2);
        const float det=simd_dot(e1,p);
        if(std::fabs(det)<1.e-6f)return false;
        const auto d=origin-t.a;
        const float u=simd_dot(d,p)/det;
        if(u<0||u>1)return false;
        const auto q=simd_cross(d,e1);
        const float v=simd_dot(segment,q)/det;
        if(v<0||u+v>1)return false;
        const float along=simd_dot(e2,q)/det;
        return along>.015f&&along<=1.f;
    };
    const std::vector<Face>* previous=nullptr;
    for(int k=0;k<count&&!(result.low&&result.standing);++k){
        const float f=(k+.5f)/count;
        const auto p=low+below*f;
        if(!(p.x>=0&&p.z>=0&&p.x<size_&&p.z<size_))break;
        if(ground_){
            const float h=ground_(p.x,p.z).height;
            result.low|=h>p.y;
            result.standing|=h>high.y+above.y*f;
        }
        if(!scene)continue;
        const auto& faces=patch(p.x,p.z);
        if(&faces==previous)continue;
        previous=&faces;
        for(const auto& ref:faces){
            const auto& c=*collision_->faces(ref.collider,true);
            if(c.sceneInstance<scene_.instances.size()){
                const auto& item=scene_.instances[c.sceneInstance];
                if(item.moving||item.type=="obstacle"||(item.collisionGroups&groups))continue;
            }
            const auto& t=c.triangles[ref.triangle];
            if(!result.low)result.low=crossed(low,below,t);
            if(!result.standing)result.standing=crossed(high,above,t);
            if(result.low&&result.standing)break;
        }
    }
    return result;
}
bool SurfaceNav::canStand(float x,float z,float y,const std::vector<Face>& faces)const{
    constexpr float radius=.34f,height=1.76f;
    for(auto ref:faces){
        const auto& c=*collision_->faces(ref.collider,true);if(y+height<c.low.y||y>c.high.y)continue;
        const auto& t=c.triangles[ref.triangle];
            if(x+radius<std::min({t.a.x,t.b.x,t.c.x})||x-radius>std::max({t.a.x,t.b.x,t.c.x})||z+radius<std::min({t.a.z,t.b.z,t.c.z})||z-radius>std::max({t.a.z,t.b.z,t.c.z})||y+height<std::min({t.a.y,t.b.y,t.c.y})||y+.025f>std::max({t.a.y,t.b.y,t.c.y}))continue;
            for(unsigned j=0;j<=7;++j){const V3 p={x,y+radius+.025f+(height-2*radius)*float(j)/7,z};if(distance(p-closest(p,t))<radius-.006f)return false;}
    }return true;
}
std::vector<float> SurfaceNav::layers(float x,float z)const{
    if(!(x>=0&&z>=0&&x<size_&&z<size_)||!ground_)return {};
    const auto g=ground_(x,z);const auto& faces=patch(x,z);std::vector<float> ys;
    if(g.normalY>=.60f&&g.height>=g.water-.15f)ys.push_back(g.height);
    for(auto ref:faces){
        const auto& c=*collision_->faces(ref.collider,true);
        if(x+.35f<c.low.x||x-.35f>c.high.x||z+.35f<c.low.z||z-.35f>c.high.z)continue;
        if(auto y=surface(c.triangles[ref.triangle],x,z);y&&*y>=g.height-.08f&&*y>=g.water-.15f)
            ys.push_back(*y);
    }
    std::sort(ys.begin(),ys.end());ys.erase(std::unique(ys.begin(),ys.end(),[](float a,float b){return std::fabs(a-b)<.06f;}),ys.end());
    ys.erase(std::remove_if(ys.begin(),ys.end(),[&](float y){return !canStand(x,z,y,faces);}),ys.end());
    return ys;
}
std::optional<V3> SurfaceNav::trace(V3 from,V3 to,float maxStep)const{
    const float d=flat(to-from);if(!std::isfinite(d)||d>18.f||!std::isfinite(from.y)||!std::isfinite(to.y))return {};
    const unsigned count=std::max(1u,unsigned(std::ceil(d/.22f)));float y=from.y;
    for(unsigned i=1;i<=count;++i){auto p=from+(to-from)*(float(i)/count);auto ys=layers(p.x,p.z);
        float best=maxStep+.0001f,chosen=y;for(float candidate:ys){const float delta=std::fabs(candidate-y);if(delta<best){best=delta;chosen=candidate;}}
        if(best>maxStep)return {};y=chosen;
    }return V3{to.x,y,to.z};
}
const std::vector<float>* SurfaceNav::column(int x,int z){const auto id=key(x,z);auto it=columns_.find(id);if(it!=columns_.end())return &it->second;
    if(!columnBudget_)return nullptr;--columnBudget_;return &columns_.emplace(id,layers((x+.5f)*spacing,(z+.5f)*spacing)).first->second;}
std::optional<V3> SurfaceNav::nextStep(V3 from,V3 goal,const std::function<bool(V3,V3)>& clear,unsigned maxExpanded){
    if(!expansionBudget_||flat(goal-from)>14.f||!std::isfinite(goal.y)||!nearStructure(from,3.f))return {};
    auto reachable=[&](V3 a,V3 b){auto end=trace(a,b);return end&&std::fabs(end->y-b.y)<.35f&&(!clear||clear(a,b));};
    if(reachable(from,goal))return goal;
    struct Node{int x,z;float y,g;size_t parent;};struct Open{float f;size_t i;bool operator<(const Open& o)const{return f>o.f;}};
    std::vector<Node> nodes;nodes.reserve(768);std::priority_queue<Open> open;
    std::unordered_map<uint64_t,std::vector<size_t>> visited;
    const int sx=int(std::floor(from.x/spacing)),sz=int(std::floor(from.z/spacing));
    auto position=[](const Node& n){return V3{(n.x+.5f)*spacing,n.y,(n.z+.5f)*spacing};};
    auto add=[&](int x,int z,float y,float g,size_t parent){auto& group=visited[key(x,z)];for(auto i:group)if(std::fabs(nodes[i].y-y)<.06f&&nodes[i].g<=g)return;
        const auto i=nodes.size();nodes.push_back({x,z,y,g,parent});group.push_back(i);open.push({g+distance(position(nodes.back())-goal),i});};
    if(auto ys=column(sx,sz))for(float y:*ys)if(std::fabs(y-from.y)<.56f&&reachable(from,V3{(sx+.5f)*spacing,y,(sz+.5f)*spacing}))add(sx,sz,y,0,SIZE_MAX);
    while(!open.empty()&&maxExpanded&&expansionBudget_){--maxExpanded;--expansionBudget_;const auto id=open.top().i;open.pop();const Node n=nodes[id];const auto p=position(n);
        if(flat(p-goal)<.8f&&std::fabs(p.y-goal.y)<.56f&&reachable(p,goal)){
            std::vector<V3> path{goal};for(size_t i=id;i!=SIZE_MAX;i=nodes[i].parent)path.push_back(position(nodes[i]));
            for(auto q:path)if(flat(q-from)>.32f&&flat(q-from)<=3.f&&reachable(from,q))return q;
            return {};
        }
        for(const auto d:std::array<std::array<int,2>,4>{{{{1,0}},{{-1,0}},{{0,1}},{{0,-1}}}}){const int x=n.x+d[0],z=n.z+d[1];if(std::abs(x-sx)>28||std::abs(z-sz)>28)continue;
            const auto* ys=column(x,z);if(!ys)continue; // pointer valid until next insertion, no insertion inside loop
            for(float y:*ys){if(std::fabs(y-n.y)>.56f)continue;const V3 q={(x+.5f)*spacing,y,(z+.5f)*spacing};if(!reachable(p,q))continue;add(x,z,y,n.g+distance(q-p),id);}
        }
    }return {};
}
}
