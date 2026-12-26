// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Included only in the FHSW library. A packed replacement can keep an FH
// mesh filename while moving the origin of its entire attachment hierarchy.
// Match declarations, never filenames alone or a guessed global offset.
namespace layouts {
struct Link {
    std::string name;
    size_t begin=0,end=0;
    std::string pose[2]={"0/0/0","0/0/0"};
    bool assigned[2]={true,true};
};
struct Definition {
    std::string type,visual,geometry,source;
    std::vector<Link> children;
    std::vector<std::string> sockets;
    size_t end=0;
    bool usable=true,boneDriven=false;
};
using Table=std::map<std::string,Definition>;
inline bool vectorValue(const std::string& s,float (&v)[3]){
    const char* p=s.c_str();
    for(int i=0;i<3;++i){
        char* next=nullptr;v[i]=std::strtof(p,&next);
        if(next==p||!std::isfinite(v[i]))return false;
        // Match the native child-transform setters. A short component
        // list retains the last successfully parsed value on later axes.
        if(!*next){
            for(int j=i+1;j<3;++j)v[j]=v[i];
            return true;
        }
        if(i==2||*next!='/')return false;
        p=next+1;
    }
    return !*p;
}
inline void scan(const std::string& source,Table& table,const std::string& file={}){
    Definition* parent=nullptr;
    int member=-1;
    bool comment=false;
    for(size_t start=0;start<source.size();){
        auto end=source.find('\n',start);
        if(end==std::string::npos)end=source.size();
        auto i=source.find_first_not_of(" \t\r",start);
        start=end+1;
        if(i>=end)continue;
        const char c=source[i]|32;
        if(c!='o'&&c!='b'&&c!='e')continue;
        auto words=tokens(source.substr(i,end-i));
        if(words.empty())continue;
        const auto& op=words[0];
        if(op=="beginrem"){comment=true;continue;}
        if(op=="endrem"){comment=false;continue;}
        if(comment)continue;
        if(op=="objecttemplate.create"||op=="objecttemplate.active"){
            if(parent)parent->end=i;
            parent=nullptr;member=-1;
            if(op=="objecttemplate.create"&&words.size()==3){
                auto [it,fresh]=table.try_emplace(words[2]);
                if(!fresh){it->second.usable=false;continue;}
                parent=&it->second;
                parent->type=words[1];parent->end=source.size();
                if(parent->type=="playercontrolobject")parent->source=file;
            }
            continue;
        }
        if(!parent||!parent->usable)continue;
        if(op=="objecttemplate.useasbone")parent->boneDriven=true;
        if((op=="objecttemplate.geometry"||op=="objecttemplate.setgeometry")&&words.size()==2){
            parent->geometry=words[1];
        }else if(op=="objecttemplate.visibledummyprojectiletemplate"&&words.size()==2){
            parent->visual=words[1];
        }else if(op=="objecttemplate.addfirearmsposition"&&words.size()>=2){
            parent->sockets.push_back(words[1]);
        }else if(op=="objecttemplate.addtemplate"){
            if(words.size()!=2){parent->usable=false;continue;}
            member=int(parent->children.size());
            parent->children.push_back({words[1],i,end});
        }else if(op=="objecttemplate.setactivetemplate"&&words.size()==2){
            member=std::atoi(words[1].c_str());
        }else if(op=="objecttemplate.setposition"||op=="objecttemplate.setrotation"){
            int id=words.size()==3?std::atoi(words[2].c_str()):member;
            float v[3];
            if(id<0||size_t(id)>=parent->children.size())continue;
            // An unusable axis on one link does not invalidate the rest
            // of the vehicle. Keep that setter with the engine's parser.
            unsigned axis=op=="objecttemplate.setrotation";
            auto& child=parent->children[id];
            child.assigned[axis]=words.size()>=2&&words.size()<=3&&vectorValue(words[1],v);
            if(child.assigned[axis])child.pose[axis]=words[1];
        }
    }
}
inline bool anchor(const std::string& type){
    return type=="simpleobject"||type=="rotationalbundle"||type=="engine"||type=="lodobject"||
        type=="camera"||type=="seatobject"||type=="wing"||type=="bundle"||type=="landinggear"||type=="spring"||
        type=="animatedbundle"||type=="playercontrolobject"||type=="entrypoint"||type=="effectbundle"||type=="firearms";
}
inline bool same(const std::string& a,const std::string& b){
    if(a==b)return true;
    float x[3],y[3];
    return vectorValue(a,x)&&vectorValue(b,y)&&std::equal(x,x+3,y);
}
// A replacement may split one visible child into parallel display and
// hidden logic nodes. Co-located copies describe only one visual slot.
// Require a unique match by class AND geometry in this exact parent.
inline std::vector<size_t> renamed(const std::string& name,const Definition& before,const Definition& after,
                                   const Table& base,const Table& packed,
                                   const std::map<std::string,std::string>* files=nullptr){
    auto old=base.find(name);
    if(old==base.end()||old->second.geometry.empty()||!old->second.usable)return {};
    auto matches=[&](const Definition& def){
        if(!def.usable||def.type!=old->second.type)return false;
        if(def.geometry==old->second.geometry)return true;
        // Two independently named templates may resolve to the same mesh.
        // Only pair siblings if the filename and part class are unambiguous.
        if(!files||def.geometry.empty())return false;
        auto left=files->find(def.geometry),right=files->find(old->second.geometry);
        return left!=files->end()&&right!=files->end()&&!left->second.empty()&&left->second==right->second;
    };
    for(auto& child:before.children)if(child.name!=name){
        auto it=base.find(child.name);
        if(it!=base.end()&&matches(it->second))return {};
    }
    std::vector<size_t> ids;
    for(size_t i=0;i<after.children.size();++i){
        auto& slot=after.children[i];
        auto it=packed.find(slot.name);
        if(it==packed.end()||!matches(it->second))continue;
        if(std::none_of(ids.begin(),ids.end(),[&](size_t n){
            return same(slot.pose[0],after.children[n].pose[0])&&same(slot.pose[1],after.children[n].pose[1]);
        }))ids.push_back(i);
    }
    return ids;
}
// A steering fork can move beneath a translated engine and be split
// into left and right child templates. Match its original X/Z slot and
// its spring child. Preserve the donor fork's own mirrored orientation.
inline std::string movedFork(const Link& old,const Definition& replacement,const Table& base,const Table& packed){
    auto fork=[](const Table& table,const std::string& name){
        auto d=table.find(name);
        if(d==table.end()||d->second.type!="rotationalbundle")return false;
        for(auto& child:d->second.children){
            auto s=table.find(child.name);
            if(s!=table.end()&&s->second.type=="spring")return true;
        }
        return false;
    };
    if(!fork(base,old.name))return {};
    float original[3];if(!vectorValue(old.pose[0],original))return {};
    std::string result;
    for(auto& mount:replacement.children){
        auto engine=packed.find(mount.name);
        if(engine==packed.end()||!engine->second.usable||engine->second.type!="engine"||!same(mount.pose[1],"0/0/0"))continue;
        float root[3];if(!vectorValue(mount.pose[0],root))continue;
        for(auto& child:engine->second.children){
            if(!fork(packed,child.name)||!same(child.pose[1],"0/0/0"))continue;
            float point[3];if(!vectorValue(child.pose[0],point))continue;
            if(std::abs(root[0]+point[0]-original[0])>.01f||std::abs(root[2]+point[2]-original[2])>.01f)continue;
            if(!result.empty())return {};
            result=std::to_string(root[0]+point[0])+"/"+std::to_string(root[1]+point[1])+"/"+std::to_string(root[2]+point[2]);
        }
    }
    return result;
}
// A map may declare its own vehicle body but reference entire LOD trees
// from one of the packed vehicles. Mount just the declaring units in the
// private vehicle view. The level's own objects retain first priority.
template<class P> std::set<std::string> externalSelectors(P& p){
    std::set<std::string> wanted,local;
    std::istringstream listing(p.read("@levelobjects"));
    for(std::string path;std::getline(listing,path);){
        std::istringstream source(p.read(path));
        bool comment=false;
        for(std::string line;std::getline(source,line);){
            auto w=tokens(line);if(w.empty())continue;
            if(w[0]=="beginrem")comment=true;
            if(w[0]=="endrem")comment=false;
            if(comment)continue;
            if(w.size()==2&&w[0]=="objecttemplate.lodselector")wanted.insert(w[1]);
            if(w.size()==2&&w[0]=="objecttemplate.addtemplate")wanted.insert("@"+w[1]);
            if(w.size()==3&&w[0]=="lodselectortemplate.create")local.insert(w[2]);
        }
    }
    for(auto& key:local)wanted.erase(key);
    return wanted;
}
template<class P> void dependencies(P& p,const std::string& path,const std::string& script,const std::string& folded,
                                   const std::set<std::string>& wanted){
    if(wanted.empty())return;
    std::set<std::string> groups;
    for(size_t pos=0;(pos=folded.find("lodselectortemplate.create ",pos))!=std::string::npos;++pos){
        if(pos&&folded[pos-1]!='\n')continue;
        auto line=tokens(folded.substr(pos,folded.find('\n',pos)-pos));
        if(line.size()!=3||!wanted.count(line[2]))continue;
        auto start=folded.rfind("rem folder = ",pos);
        if(start==std::string::npos)continue;
        start+=13;
        groups.insert(folded.substr(start,folded.find_first_of(" \r\t\n",start)-start));
    }
    // Some map-local tracks use a spring from a common chassis unit.
    // A selected unit can also refer to springs outside its own folder.
    auto linked=wanted;
    if(!groups.empty()){
        std::istringstream source(presentation::units(script,groups));
        for(std::string line;std::getline(source,line);){
            auto w=tokens(line);if(w.size()==2&&w[0]=="objecttemplate.addtemplate")linked.insert("@"+w[1]);
        }
    }
    for(size_t pos=0;(pos=folded.find("objecttemplate.create spring ",pos))!=std::string::npos;++pos){
        if(pos&&folded[pos-1]!='\n')continue;
        auto line=tokens(folded.substr(pos,folded.find('\n',pos)-pos));
        if(line.size()!=3||!linked.count("@"+line[2]))continue;
        auto start=folded.rfind("rem folder = ",pos);
        if(start==std::string::npos)continue;
        start+=13;
        groups.insert(folded.substr(start,folded.find_first_of(" \r\t\n",start)-start));
    }
    if(groups.empty())return;
    auto units=presentation::units(script,groups);
    if(units.empty())return;
    const auto dest=path.substr(0,path.rfind('/')+1)+"geometries.con";
    p.set("@vehicles/"+dest,units);p.set("@source/"+dest,path);
    p.log("level vehicle LOD dependencies "+path+" units="+std::to_string(groups.size()));
}
// These offsets affect the detached decoration pass only. They never
// replace the simulation's positions or change the authored slot count.
template<class P> void sockets(P& p,const std::string& key,const Definition& old,const Definition& fresh){
    if(old.visual.empty()||old.visual!=fresh.visual||old.sockets.size()!=fresh.sockets.size())return;
    std::ostringstream values;
    bool changed=false;
    for(size_t i=0;i<old.sockets.size();++i){
        float before[3],after[3];
        if(!vectorValue(old.sockets[i],before)||!vectorValue(fresh.sockets[i],after))return;
        for(int a=0;a<3;++a){
            float delta=after[a]-before[a];if(std::abs(delta)>32.f)return;
            changed|=delta!=0.f;values<<after[a]<<" ";
        }
    }
    if(changed)p.set("@attachment/"+key,values.str());
}
template<class P> void inheritedSockets(P& p,const std::string& key,const Definition& old,const Definition& fresh,
                                      const Table& local,const Table& packed){
    // A legacy decorative rack can live at the old origin even when its
    // visible siblings were moved to a new one. Require the camera, seat
    // and an engine to prove the same translation, with no relative turn.
    float shift[3]{};
    unsigned evidence=0;
    for(auto& x:old.children){
        auto d=local.find(x.name);if(d==local.end())continue;
        auto& type=d->second.type;
        unsigned bit=type=="camera"?1:type=="seatobject"?2:type=="engine"?4:0;
        if(!bit)continue;
        auto match=std::find_if(fresh.children.begin(),fresh.children.end(),[&](auto& y){return y.name==x.name;});
        if(match==fresh.children.end()||!same(x.pose[1],match->pose[1]))return;
        float a[3],b[3];if(!vectorValue(x.pose[0],a)||!vectorValue(match->pose[0],b))return;
        for(int j=0;j<3;++j){
            float v=b[j]-a[j];
            if((evidence&&std::abs(v-shift[j])>.002f)||std::abs(v)>10.f)return;
            shift[j]=v;
        }
        evidence|=bit;
    }
    if(evidence!=7||std::abs(shift[0])+std::abs(shift[1])+std::abs(shift[2])<.01f)return;
    for(auto& x:old.children){
        if(packed.count(x.name)||!same(x.pose[0],"0/0/0")||!same(x.pose[1],"0/0/0"))continue;
        auto d=local.find(x.name);
        if(d==local.end()||d->second.visual.empty()||!d->second.usable)continue;
        auto match=std::find_if(fresh.children.begin(),fresh.children.end(),[&](auto& y){return y.name==x.name;});
        if(match==fresh.children.end()||!same(x.pose[0],match->pose[0])||!same(x.pose[1],match->pose[1]))continue;
        std::ostringstream offsets;
        bool valid=true;
        for(auto& point:d->second.sockets){
            float v[3];
            if(!vectorValue(point,v)){valid=false;break;}
            for(int j=0;j<3;++j)offsets<<v[j]+shift[j]<<" ";
        }
        if(!valid)continue;
        if(!offsets.str().empty())p.set("@attachment/"+key+"/"+x.name,offsets.str());
    }
}
#include "fhsw_chassis.hpp"
// Collapse a newly inserted mount at its rest position. Resolve an
// unambiguous chain only. A moving joint on the active tree stays live.
inline bool combine(const Link& outer,const Link& inner,Link& result){
    if(!outer.assigned[0]||!outer.assigned[1]||!inner.assigned[0]||!inner.assigned[1])return false;
    result=inner;
    if(same(inner.pose[0],"0/0/0")&&same(inner.pose[1],"0/0/0")){
        result.pose[0]=outer.pose[0];result.pose[1]=outer.pose[1];return true;
    }
    if(!same(outer.pose[1],"0/0/0"))return false;
    float a[3],b[3];
    if(!vectorValue(outer.pose[0],a)||!vectorValue(inner.pose[0],b))return false;
    result.pose[0]=std::to_string(a[0]+b[0])+"/"+std::to_string(a[1]+b[1])+"/"+std::to_string(a[2]+b[2]);
    return true;
}
inline const Definition* typed(const Table& table,const std::string& key,const std::string& type){
    const auto* def=Chassis::find(table,key);
    return def&&def->type==type?def:nullptr;
}
inline std::string onlyChild(const Definition& parent,const Table& table,const std::string& type){
    std::string id;
    for(auto& link:parent.children)if(typed(table,link.name,type)){
        if(!id.empty())return {};
        id=link.name;
    }
    return id;
}
// Some mobile stations put the name of a base SimpleObject in their
// Geometry field. Detect an already drawn base at the same socket before
// following the reference. Do not duplicate a gun, engine, slot or mesh.
inline std::string stationGeometry(const Table& packed,const Chassis& rigs){
    const std::string dummy="_towed_supplyobj_dummy_m1";
    auto ends=[](const std::string& name,const std::string& suffix){
        return name.size()>suffix.size()&&name.compare(name.size()-suffix.size(),suffix.size(),suffix)==0;
    };
    auto origin=[](const Link& link){
        return link.assigned[0]&&link.assigned[1]&&same(link.pose[0],"0/0/0")&&same(link.pose[1],"0/0/0");
    };
    std::map<std::string,std::set<std::string>> links;
    for(const auto& [key,owner]:packed){
        const auto& id=owner.geometry;
        if(!owner.usable||owner.type!="playercontrolobject"||id.empty()||rigs.geometry.count(id))continue;
        if(ends(id,dummy)&&id==key+"_dummy_m1"&&!onlyChild(owner,packed,"supplydepot").empty()){
            // The tiny supply marker belongs to the same export group.
            // Different groups in one pack can select different markers.
            std::set<std::string> markers;
            for(const auto& [candidate,geo]:rigs.geometry){
                if(geo.source!=owner.source||geo.type!="standardmesh"||geo.file.empty()||!ends(candidate,dummy))continue;
                if(ends(candidate,"mobilemobile"+dummy)!=ends(id,"mobilemobile"+dummy))continue;
                markers.insert(geo.file);
            }
            if(markers.size()==1)links[id].insert("file "+id+" "+*markers.begin());
            continue;
        }
        if(!ends(key,"_shipadd")||!ends(id,"_base"))continue;
        const auto* base=typed(packed,id,"simpleobject");
        const auto ref=rigs.objects.find(id);
        if(!base||!base->children.empty()||ref==rigs.objects.end()||ref->second.source!=owner.source)continue;
        auto mesh=rigs.geometry.find(base->geometry);
        if(mesh==rigs.geometry.end()||mesh->second.type!="standardmesh"||mesh->second.file.empty())continue;
        const auto& file=mesh->second.file;
        bool present=false;
        for(const auto& child:owner.children)if(origin(child)){
            const auto* station=typed(packed,child.name,"playercontrolobject");
            if(!station)continue;
            for(const auto& part:station->children)if(origin(part)){
                auto* mount=Chassis::find(packed,part.name);
                if(mount&&mount->geometry==base->geometry)present=true;
            }
        }
        links[id].insert(present?"frame "+id+" "+base->geometry:"file "+id+" "+file);
    }
    std::string result;
    for(auto& [name,choices]:links)if(choices.size()==1)result+=*choices.begin()+"\n";
    return result;
}
inline void alignStations(Chassis& rigs,const Table& base,const Table& packed,const Chassis& baseline){
    for(const auto& [key,parent]:base){
        if(parent.type!="rotationalbundle"||!parent.usable)continue;
        const auto* replacement=typed(packed,key,parent.type);
        if(!replacement)continue;
        auto old=onlyChild(parent,base,"playercontrolobject");
        if(old.empty())continue;
        std::set<std::string> stations;
        for(const auto& part:replacement->children){
            if(part.name.find("stabilizer")==std::string::npos)continue;
            auto* pivot=Chassis::find(packed,part.name);
            if(!pivot)continue;
            auto id=onlyChild(*pivot,packed,"playercontrolobject");
            if(!id.empty())stations.insert(id);
        }
        // Prefer an exact station identity when more than one stabilized
        // position shares the parent. A rename requires a unique alternative.
        if(!stations.count(old)&&(stations.size()!=1||packed.count(old)))continue;
        auto next=stations.count(old)?old:*stations.begin();
        rigs.remember(old,next);
        for(int depth=0;depth<2;++depth){
            old=onlyChild(base.at(old),base,"rotationalbundle");
            if(old.empty()||packed.count(old))break;
            const auto& parent=packed.at(next);
            next=onlyChild(parent,packed,"rotationalbundle");
            // A shared station ID may have a new holder containing two
            // hide/show pivots. Only the one carrying the original visible
            // mesh can be paired. Leave the independent seat pivot alone.
            if(next.empty()){
                auto asset=baseline.geometry.find(base.at(old).geometry);
                if(asset==baseline.geometry.end()||asset->second.file.empty())break;
                std::set<std::string> matches;
                for(auto& outer:parent.children){
                    auto* pivot=typed(packed,outer.name,"rotationalbundle");
                    if(!pivot||!pivot->geometry.empty())continue;
                    for(auto& inner:pivot->children){
                        auto* def=typed(packed,inner.name,"rotationalbundle");
                        if(!def)continue;
                        auto entry=rigs.geometry.find(def->geometry);
                        if(entry!=rigs.geometry.end()&&entry->second.file==asset->second.file)
                            matches.insert(inner.name);
                    }
                }
                if(matches.size()!=1)break;
                next=*matches.begin();
            }
            rigs.remember(old,next);
        }
    }
}
inline bool viaWrapper(const Definition& parent,const std::string& id,const Table& packed,Link& result){
    bool matched=false;
    for(const auto& part:parent.children){
        const auto* pivot=Chassis::find(packed,part.name);
        if(!pivot||(pivot->type!="rotationalbundle"&&pivot->type!="bundle"))continue;
        for(const auto& child:pivot->children)if(child.name==id){
            if(matched||!combine(part,child,result))return false;
            matched=true;
        }
    }
    return matched;
}
template<class P> void apply(P& p,const std::string& branch,const Table& packed,Chassis& rigs){
    if(packed.empty())return;
    auto prefix="objects/vehicles/"+branch+"/";
    const std::string filesList=p.read("@objects");
    Table original;
    Chassis baseline;
    std::set<std::string> retainedChildren;
    for(const auto& [id,node]:packed)for(const auto& child:node.children)retainedChildren.insert(child.name);
    {
        std::istringstream sources(filesList);
        for(std::string path;std::getline(sources,path);){
            if(path.rfind(prefix,0)||path.find("/!_pack_")!=std::string::npos)continue;
            const auto file=path.substr(path.rfind('/')+1);
            if(file=="objects.con"||file=="physics.con"||file=="weapons.con")scan(p.read(path),original);
            if(file=="geometries.con")baseline.collect(path,p.read(path));
        }
        if(!rigs.objects.empty()){
            if(branch=="land")alignStations(rigs,original,packed,baseline);
            if(branch=="sea"){
                // A station can be renumbered without moving its entries.
                // Require a unique numbered successor, with the same entry
                // links and all of the original attachments still present.
                for(auto& [id,old]:original){
                    if(!old.usable||old.type!="playercontrolobject"||packed.count(id))continue;
                    const auto prefix=id+"pco";
                    std::string match;
                    for(auto it=packed.lower_bound(prefix);it!=packed.end()&&!it->first.compare(0,prefix.size(),prefix);++it){
                        auto& def=it->second;
                        if(!def.usable||def.type!=old.type||it->first.size()==prefix.size()||
                           it->first.find_first_not_of("0123456789",prefix.size())!=std::string::npos)continue;
                        size_t entries=0;
                        bool valid=std::all_of(old.children.begin(),old.children.end(),[&](const Link& link){
                            if(typed(original,link.name,"entrypoint"))++entries;
                            return std::any_of(def.children.begin(),def.children.end(),[&](const Link& q){
                                return q.name==link.name&&same(q.pose[0],link.pose[0]);
                            });
                        });
                        if(!valid||entries<2)continue;
                        if(!match.empty()){match.clear();break;}
                        match=it->first;
                    }
                    if(!match.empty())rigs.remember(id,match);
                }
            }
            rigs.pair(original,packed);
            rigs.publish(p,packed,original);
        }
    }
    std::map<std::string,std::string> meshFiles;
    for(auto* table:{&baseline.geometry,&rigs.geometry})
        for(const auto& [name,part]:*table)
            if(part.type=="standardmesh"&&!part.file.empty())meshFiles[name]=part.file;
    std::set<std::string> obsolete;
    // The replacement can integrate separate pieces of trim into the new
    // hull. Exclude only childless legacy visuals which disappeared with
    // that exact source mesh. Their collision components remain intact.
    for(const auto& [key,a]:original){
        auto it=packed.find(key);
        if(!a.usable||it==packed.end()||!it->second.usable||a.type!=it->second.type||a.geometry.empty())continue;
        auto old=baseline.geometry.find(a.geometry),fresh=rigs.geometry.find(it->second.geometry);
        if(old==baseline.geometry.end()||fresh==rigs.geometry.end()||fresh->second.file.empty()||
           old->second.file.empty()||old->second.file==fresh->second.file)continue;
        for(auto& child:a.children){
            auto def=Chassis::find(original,child.name);
            if(!def||!def->children.empty()||def->geometry.empty()||
               (def->type!="simpleobject"&&def->type!="bundle")||
               packed.count(child.name)||retainedChildren.count(child.name))continue;
            if(renamed(child.name,a,it->second,original,packed,&meshFiles).empty())obsolete.insert(child.name);
        }
    }
    const auto target=[&](const std::string& key)->const std::string&{
        auto it=rigs.aliases.find(key);return it==rigs.aliases.end()?key:it->second;
    };
    std::istringstream listing(filesList);
    size_t corrected=0,files=0,ambiguous=0;
    for(std::string path;std::getline(listing,path);){
        if(path.rfind(prefix,0)!=0||path.find("/!_pack_")!=std::string::npos)continue;
        auto file=path.substr(path.rfind('/')+1);
        if(file!="objects.con"&&file!="physics.con"&&file!="weapons.con")continue;
        auto source=p.read(path);
        Table base;scan(source,base);
        std::map<size_t,std::string> edits;
        std::map<size_t,size_t> replaceLengths;
        Table inherited;
        bool loaded=false;
        auto inheritedParts=[&]()->const Table& {
            if(!loaded){
                inherited=base;
                const auto folder=path.substr(0,path.rfind('/')+1);
                for(std::string local:{"objects.con","physics.con","weapons.con"})
                    if(local!=file)scan(p.read(folder+local),inherited);
                loaded=true;
            }
            return inherited;
        };
        for(const auto& [key,a]:base){
            if(obsolete.count(key))edits[a.end]+="\nObjectTemplate.createInvisible 1\n";
            auto it=packed.find(target(key));
            if(!a.usable||it==packed.end())continue;
            const auto& b=it->second;
            if(!b.usable||a.type!=b.type)continue;
            if(!a.visual.empty())sockets(p,key,a,b);
            if(!a.geometry.empty()&&!b.geometry.empty()&&a.geometry!=b.geometry&&rigs.geometry.count(b.geometry)&&
               rigs.geometry.at(b.geometry).type=="standardmesh"&&a.type!="animatedbundle"){
                edits[a.end]+="\nObjectTemplate.geometry "+b.geometry+"\n";
                ++corrected;
            }
            if(a.children.empty())continue;
            // A packed hull can point at a different, already loaded LOD.
            // Follow it when the old rig has separate mesh-only belts and
            // donor bogies, while the replacement carries both in one tree.
            if(a.type=="playercontrolobject"&&a.children.size()==1&&b.children.size()==1&&
               a.children.front().name!=b.children.front().name&&branch=="land"){
                const auto& from=a.children.front();const auto& to=b.children.front();
                auto split=[&](const Link& link,bool donor){
                    auto lod=Chassis::find(original,link.name);
                    if(!lod||lod->type!="lodobject"||lod->children.empty())return false;
                    auto hull=Chassis::find(original,lod->children.front().name);
                    if(!hull)return false;
                    auto drive=Chassis::drive(original,*hull);if(!drive)return false;
                    auto links=Chassis::belts(original,original.at(drive->name));
                    return links.size()==2&&std::all_of(links.begin(),links.end(),[&](const Link* belt){
                        return original.at(belt->name).geometry.empty()==donor;
                    });
                };
                if(split(from,true)&&split(to,false)&&same(from.pose[0],to.pose[0])&&same(from.pose[1],to.pose[1])){
                    edits[from.begin]="ObjectTemplate.addTemplate "+to.name;
                    replaceLengths[from.begin]=from.end-from.begin;
                    ++corrected;continue;
                }
            }
            if(branch=="air"&&a.type=="bundle")inheritedSockets(p,key,a,b,inheritedParts(),packed);
            std::map<std::string,std::vector<size_t>> oldSlots,newSlots;
            for(size_t i=0;i<a.children.size();++i)oldSlots[a.children[i].name].push_back(i);
            for(size_t i=0;i<b.children.size();++i)newSlots[b.children[i].name].push_back(i);
            for(const auto& [child,slots]:oldSlots){
                auto found=newSlots.find(child);
                if(found==newSlots.end())found=newSlots.find(target(child));
                if(found==newSlots.end()){
                    auto slotsByMesh=renamed(child,a,b,inheritedParts(),packed,&meshFiles);
                    if(slotsByMesh.empty())slotsByMesh=renamed(child,a,b,original,packed,&meshFiles);
                    if(slotsByMesh.size()==slots.size())found=newSlots.emplace(child,std::move(slotsByMesh)).first;
                }
                if(found==newSlots.end()&&slots.size()==1){
                    Link combined;
                    if(viaWrapper(b,target(child),packed,combined)){
                        const auto at=slots.front();
                        auto& prev=a.children[at];
                        for(unsigned axis=0;axis<2;++axis){
                            if(!prev.assigned[axis]||same(prev.pose[axis],combined.pose[axis]))continue;
                            edits[a.end]+=std::string(axis?"\nObjectTemplate.setRotation ":"\nObjectTemplate.setPosition ")+
                                combined.pose[axis]+" "+std::to_string(at)+"\n";
                            ++corrected;
                        }
                        continue;
                    }
                }
                if(found==newSlots.end()){
                    if(branch=="land"&&a.type=="bundle")for(auto slot:slots){
                        auto point=movedFork(a.children[slot],b,inheritedParts(),packed);
                        if(point.empty()||same(a.children[slot].pose[0],point))continue;
                        edits[a.end]+="\nObjectTemplate.setPosition "+point+" "+std::to_string(slot)+"\n";
                        ++corrected;
                    }
                    continue;
                }
                // A pack can override a parent's placement while inheriting
                // the child definition from the original physics file.
                const Table& definitions=packed.count(child)?packed:original;
                auto def=definitions.find(child);
                // A child's internal layout does not determine the validity
                // of its parent attachment. Shared physics can live outside
                // this unit, and old inner scripts can contain unrelated errors.
                if(def==definitions.end()||!anchor(def->second.type))continue;
                const auto& other=found->second;
                if(other.size()!=slots.size()){++ambiguous;continue;}
                for(size_t k=0;k<slots.size();++k){
                    auto at=slots[k];
                    auto& before=a.children[at];auto& after=b.children[other[k]];
                    bool changed=false;
                    for(unsigned axis=0;axis<2;++axis){
                        if(!before.assigned[axis]||!after.assigned[axis]||same(before.pose[axis],after.pose[axis]))continue;
                        // The native setters take an explicit child index.
                        // Do not change the active member or any physics flags.
                        edits[a.end]+=std::string(axis?"\nObjectTemplate.setRotation ":"\nObjectTemplate.setPosition ")+
                            after.pose[axis]+" "+std::to_string(at)+"\n";
                        changed=true;
                    }
                    corrected+=changed;
                }
            }
        }
        if(edits.empty())continue;
        for(auto e=edits.rbegin();e!=edits.rend();++e)source.replace(e->first,replaceLengths[e->first],e->second);
        p.set("@vehicles/"+path,source);++files;
    }
    p.log(branch+" layout sources="+std::to_string(files)+" paired="+std::to_string(corrected)+
        " count-mismatch="+std::to_string(ambiguous));
}
}
