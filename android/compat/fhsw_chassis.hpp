// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Inside namespace layouts, compiled only into the FHSW module.
// A replacement track is a complete skeleton, not just a texture. Keep the
// SM/SKN pair, the ordered bone links and the helper wheels in one unit.
struct Chassis {
    struct Block {std::string source,type,text,file;};
    std::map<std::string,Block> objects,geometry;
    std::map<std::string,std::string> aliases;
    std::set<std::string> conflicts;
    void collect(const std::string& path,const std::string& bytes){
        Block* current=nullptr;
        bool comment=false;
        for(size_t start=0;start<bytes.size();){
            auto end=bytes.find('\n',start);
            if(end==std::string::npos)end=bytes.size();
            auto i=bytes.find_first_not_of(" \t\r",start);
            start=end+1;
            if(i>=end)continue;
            char c=bytes[i]|32;
            if(c!='o'&&c!='g'&&c!='e'&&c!='b'&&c!='l')continue;
            auto line=bytes.substr(i,end-i);
            auto space=line.find_first_of(" \t\r");
            auto op=lower(line.substr(0,space));
            if(op=="beginrem")comment=true;
            if(op=="endrem")comment=false;
            if(comment)continue;
            if(op=="objecttemplate.create"||op=="geometrytemplate.create"||op=="lodselectortemplate.create"||
               op=="objecttemplate.active"||op=="geometrytemplate.active"){
                current=nullptr;
                if(op!="objecttemplate.create"&&op!="geometrytemplate.create")continue;
                auto w=tokens(line);if(w.size()!=3)continue;
                if(op=="objecttemplate.create"&&w[1]!="animatedbundle"&&w[1]!="spring"&&w[1]!="simpleobject")continue;
                auto& table=op=="objecttemplate.create"?objects:geometry;
                auto [it,added]=table.try_emplace(w[2]);
                if(!added)continue;
                current=&it->second;current->source=path;current->type=w[1];
            }
            if(current&&op=="geometrytemplate.file"){
                auto w=tokens(line);if(w.size()==2)current->file=w[1];
            }
            if(current&&(op.rfind("objecttemplate.",0)==0||op.rfind("geometrytemplate.",0)==0))
                current->text+=line+"\n";
        }
    }
    static const Definition* find(const Table& defs,const std::string& name){
        auto it=defs.find(name);return it==defs.end()||!it->second.usable?nullptr:&it->second;
    }
    static std::vector<const Link*> belts(const Table& defs,const Definition& engine){
        std::vector<const Link*> result;
        for(auto& part:engine.children){
            auto t=find(defs,part.name);
            if(t&&t->type=="animatedbundle"&&t->boneDriven)result.push_back(&part);
        }
        return result;
    }
    static const Link* drive(const Table& defs,const Definition& body){
        const Link* result=nullptr;
        for(auto& child:body.children){
            auto engine=find(defs,child.name);
            if(engine&&engine->type=="engine"&&!belts(defs,*engine).empty()){
                if(result)return nullptr;
                result=&child;
            }
        }
        return result;
    }
    void remember(const std::string& from,const std::string& to){
        if(from==to||conflicts.count(from))return;
        auto [it,added]=aliases.emplace(from,to);
        if(!added&&it->second!=to){aliases.erase(it);conflicts.insert(from);}
    }
    void pair(const Table& base,const Table& packed){
        // Several variants inherit a complete drive from a different hull.
        // Match by parent declaration and unambiguous drive, not by suffix.
        for(auto& [name,n]:base){
            auto* other=find(packed,name);
            if(!n.usable||!other||other->type!=n.type||n.children.empty())continue;
            if(n.type!="bundle"&&n.type!="playercontrolobject")continue;
            auto a=drive(base,n),b=drive(packed,*other);
            if(!a||!b)continue;
            auto x=belts(base,base.at(a->name)),y=belts(packed,packed.at(b->name));
            if(x.size()!=y.size())continue;
            remember(a->name,b->name);
            auto side=[](auto u,auto v){
                float l[3],r[3];return vectorValue(u->pose[0],l)&&vectorValue(v->pose[0],r)&&l[0]<r[0];
            };
            std::stable_sort(x.begin(),x.end(),side);std::stable_sort(y.begin(),y.end(),side);
            for(size_t i=0;i<x.size();++i)remember(x[i]->name,y[i]->name);
        }
    }
    template<class P> void publish(P& p,const Table& packed,const Table& original){
        std::map<std::string,std::string> files;
        std::set<std::string> emitted,meshes;
        size_t rigs=0;
        auto includeMesh=[&](const std::string& id){
            auto g=geometry.find(id);
            if(g!=geometry.end()&&meshes.insert(id).second)files[g->second.source]+=g->second.text;
        };
        // The replacement can retarget the geometry key itself, or keep
        // that key and change GeometryTemplate.file. Mount both levels of
        // the reference together in the private vehicle view.
        for(const auto& [key,base]:original){
            if(base.geometry.empty())continue;
            auto updated=packed.find(aliases.count(key)?aliases.at(key):key);
            if(updated!=packed.end()&&updated->second.type==base.type&&!updated->second.geometry.empty())
                includeMesh(updated->second.geometry);
            includeMesh(base.geometry);
        }
        auto emit=[&](const std::string& name,const std::string& as){
            auto block=objects.find(name);auto def=packed.find(name);
            if(block==objects.end()||def==packed.end()||!emitted.insert(as).second)return;
            auto& src=block->second;
            auto code=src.text;
            if(name!=as){
                const auto first=code.find('\n');
                code="ObjectTemplate.create "+src.type+" "+as+code.substr(first);
            }
            auto key=def->second.geometry;
            if(!key.empty())includeMesh(key);
            files[src.source]+=code;
        };
        auto publishTrack=[&](const std::string& name,const std::string& as){
            auto def=find(packed,name);
            if(!def||def->type!="animatedbundle"||!def->boneDriven||!objects.count(name))return;
            if(!def->geometry.empty()){
                auto g=geometry.find(def->geometry);
                if(g==geometry.end()||g->second.type!="animatedmesh"||
                   lower(g->second.text).find("geometrytemplate.setskin")==std::string::npos)return;
            }
            for(auto& link:def->children){
                auto child=find(packed,link.name);
                if(child&&(child->type=="spring"||child->type=="simpleobject"))emit(link.name,link.name);
            }
            emit(name,as);++rigs;
        };
        for(auto& [from,to]:aliases)publishTrack(to,from);
        for(auto& [id,def]:packed)if(def.type=="animatedbundle"&&def.boneDriven)publishTrack(id,id);
        for(auto& [src,script]:files){
            const auto path=src.substr(0,src.rfind('/')+1)+"physics.con";
            p.set("@vehicles/"+path,script);p.set("@source/"+path,src);
        }
        if(rigs)p.log("chassis rigs="+std::to_string(rigs)+" bindings="+std::to_string(aliases.size())+
                      " ambiguous="+std::to_string(conflicts.size()));
    }
};
