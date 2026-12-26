// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by the optional compatibility library.
#pragma once
namespace presentation {
inline bool replace(std::string& value,const std::string& old,const std::string& fixed){
    bool changed=false;
    for(size_t i=0;(i=value.find(old,i))!=std::string::npos;i+=fixed.size()){
        value.replace(i,old.size(),fixed);changed=true;
    }
    return changed;
}
// Some packed PCOs contain two consecutive copies of the entire
// include + pilot SpawnPoint sequence. Both copies instantiate a full
// aircraft, with coincident geometry, engines, crew and entry points.
// Require the same include, the same untransformed pilot point and an
// actual SpawnPoint declaration. A carried ObjectSpawner never qualifies.
inline bool repeatedAssembly(std::string& script,const std::string& folded){
    const std::string start="objecttemplate.create playercontrolobject ";
    size_t cur=0;
    bool changed=false;
    auto lineAt=[&](size_t& offset){
        offset=folded.find_first_not_of(" \t\r\n",offset);
        if(offset==std::string::npos)return Words{};
        auto eol=folded.find('\n',offset);
        auto line=tokens(folded.substr(offset,eol-offset));
        offset=eol==std::string::npos?folded.size():eol+1;
        return line;
    };
    while((cur=folded.find(start,cur))!=std::string::npos){
        if(cur!=0&&folded[cur-1]!='\n'){cur+=start.size();continue;}
        cur=folded.find('\n',cur+start.size());
        if(cur==std::string::npos)break;
        auto pos=cur;
        const auto file=lineAt(pos);
        if(file.size()!=2||file[0]!="include"||file[1].size()<5||
           file[1].compare(file[1].size()-4,4,".inc"))continue;
        const auto point=lineAt(pos);
        if(point.size()!=2||point[0]!="objecttemplate.addtemplate")continue;
        auto first=pos;
        if(lineAt(pos)!=file||lineAt(pos)!=point)continue;
        const auto end=pos;
        auto next=lineAt(pos);
        if(!next.empty()&&next[0]!="rem"&&next[0]!="objecttemplate.create")continue;
        auto marker="objecttemplate.create spawnpoint "+point[1];
        auto declaration=folded.find(marker);
        if(declaration==std::string::npos||declaration+marker.size()>=folded.size()||
           folded.find_first_of(" \t\r\n",declaration+marker.size())!=declaration+marker.size())continue;
        // Preserve diagnostic line numbers for the remainder of the pack.
        for(size_t i=first;i<end;++i)if(script[i]!='\r'&&script[i]!='\n')script[i]=' ';
        changed=true;cur=end;
    }
    return changed;
}
// Build a render-only copy. Culling radius belongs to an object instance,
// intensity to the emitter. Neither is a property of a sprite's color curve.
// Zero armor fields on discarded cases must not request an Armor component.
inline std::string drawCommands(const std::string& source){
    std::istringstream lines(source);
    std::string kind,text;bool unarmored=false;
    for(std::string line;std::getline(lines,line);){
        const auto key=lower(line.substr(0,line.find_first_of(" \t\r")));
        if(key=="objecttemplate.create"||key=="objecttemplate.active"){
            auto w=tokens(line);
            kind=w.size()==3?w[1]:"";unarmored=false;
        }
        if(kind=="spriteparticle"&&(key=="objecttemplate.cullradiusscale"||key=="objecttemplate.intensity"))continue;
        if(kind=="simpleobject"||kind=="bundle"){
            if(key=="objecttemplate.saveinseparatefile")continue;
            if(key=="objecttemplate.hasarmor"){auto w=tokens(line);unarmored=w.size()==2&&w[1]=="0";}
            if(unarmored&&(key=="objecttemplate.hitpoints"||key=="objecttemplate.maxhitpoints"||
                key=="objecttemplate.damagefromwater"||key=="objecttemplate.explosiondamage"||
                key=="objecttemplate.hplostwhileupsidedown")){
                auto w=tokens(line);if(w.size()==2&&w[1]=="0")continue;
            }
        }
        text+=line+'\n';
    }
    return text;
}
template<class P> void standaloneEffects(P& p){
    std::istringstream files(p.read("@objects"));
    for(std::string path;std::getline(files,path);){
        const bool cartridge=path.rfind("objects/effects/e_cartridgeejection_",0)==0&&
                             path.find("/effects.con")!=std::string::npos;
        const bool debris=path.rfind("objects/move_files/gibb_",0)==0&&path.find("/objects.con")!=std::string::npos;
        if(!cartridge&&!debris)continue;
        auto original=p.read(path);auto clean=drawCommands(original);
        if(!clean.empty()&&clean!=original)p.set("@vehicles/"+path,clean);
    }
}
// Some mounted models use two firing components on the same rigid
// bundle, with the visible barrel authored on only one of them. Keep both
// original firing schedules. Export a reference to the visual source only.
template<class P> void pairedEmitters(P& p,const std::string& source){
    struct Part {
        bool group=false,gun=false,offset=false,flash=false,geometry=false,tracer=false;
        std::string input="c_pifire";
        Words links;
    };
    std::map<std::string,Part> parts;
    std::istringstream stream(source);Part* active=nullptr;
    bool block=false;
    for(std::string line;std::getline(stream,line);){
        auto a=tokens(line);if(a.empty())continue;
        if(a[0]=="beginrem")block=true;
        if(a[0]=="endrem")block=false;
        if(block||a.size()<2)continue;
        if(a[0]=="objecttemplate.create"&&a.size()==3){
            active=&parts[a[2]];
            active->group=a[1]=="bundle"||a[1]=="rotationalbundle";
            active->gun=a[1]=="firearms";continue;
        }
        if(a[0]=="objecttemplate.active"){active=&parts[a[1]];continue;}
        if(!active)continue;
        if(active->group){
            if(a[0]=="objecttemplate.addtemplate")active->links.push_back(a[1]);
            if(a[0]=="objecttemplate.setposition"||a[0]=="objecttemplate.setrotation"||
               a[0]=="objecttemplate.setscale")active->offset=true;
        }
        if(active->gun){
            if(a[0]=="objecttemplate.geometry")active->geometry=true;
            if(a[0]=="objecttemplate.setinputfire")active->input=a[1];
            if(a[0]=="objecttemplate.settracertemplate")active->tracer=true;
            if((a[0]=="objecttemplate.addtemplate"||a[0]=="objecttemplate.visiblebarreltemplate")&&
               a[1].find("muzz")!=std::string::npos)active->flash=true;
        }
    }
    unsigned count=0;
    for(auto& [id,part]:parts){
        if(!part.group||part.offset||part.links.size()!=2)continue;
        auto first=parts.find(part.links[0]),second=parts.find(part.links[1]);
        if(first==parts.end()||second==parts.end())continue;
        if(!first->second.flash)std::swap(first,second);
        const auto& a=first->second;const auto& b=second->second;
        if(a.gun&&b.gun&&a.flash&&!b.flash&&!b.geometry&&b.tracer&&a.input==b.input){
            p.set("@muzzle/"+id+"/"+second->first,first->first);++count;
        }
    }
    p.log("shared mounted flash bindings="+std::to_string(count));
}
template<class P> void bursts(P& p,const std::string& stream){
    // Preserve the authored simulation time and true world position. These
    // particular end effects can lie beyond the map's terrain clipping plane.
    std::istringstream reader(stream);
    for(std::string row;std::getline(reader,row);){
        if(row.size()<30||lower(row.substr(0,20))!="objecttemplate.creat")continue;
        auto w=tokens(row);
        if(w.size()!=3||w[1]!="spriteparticle"||w[2].rfind("fx_flak",0)!=0)continue;
        if(w[2].find("burst")!=std::string::npos||w[2].find("explode")!=std::string::npos||
           w[2].find("smoke")!=std::string::npos)p.set("@range/"+w[2],"4096");
    }
    for(std::string suffix:{"small","big","mega","giga","tera"}){
        const auto name="flak"+suffix;
        const auto script="objects/effects/e_"+name+"/sounds/"+name+".ssc";
        auto bytes=p.read(script);
        if(bytes.empty())continue;
        // Extend the burst distance ramp. The mixer still applies spatial
        // attenuation, panning and the pitch envelope from the source.
        std::istringstream lines(bytes);
        std::string result,row;bool distance=false,changed=false;
        int param=0;
        while(std::getline(lines,row)){
            auto w=tokens(row);
            if(!w.empty()&&w[0]=="begineffect"){distance=false;param=0;}
            if(w.size()==2&&w[0]=="controlsource")distance=w[1]=="distance";
            if(distance&&w.size()==2&&w[0]=="param"&&++param==2&&
               (w[1]=="250"||w[1]=="300"||w[1]=="400"||w[1]=="500"||w[1]=="700")){
                row="    param 4096";changed=true;
            }
            if(w.size()==2&&w[0]=="mindistance"&&w[1]=="100")row="minDistance 200";
            result+=row+'\n';
        }
        if(changed)p.set(script,result);
    }
    p.set("@mountedtracers","1");
}
// Keep FHSW's whole hierarchy including its separate cockpit and mechanical
// parts. Load the packed folder units in the original virtual directory so
// relative resource paths resolve exactly as in the combined script.
inline std::string units(const std::string& source,const std::set<std::string>& wanted){
    auto text=lower(source);
    std::string result;
    const std::string marker="rem folder = ";
    for(auto pos=text.find(marker);pos!=std::string::npos;){
        auto end=text.find(marker,pos+marker.size());
        auto start=pos+marker.size(),stop=text.find_first_of(" \r\t\n",start);
        if(wanted.count(text.substr(start,stop-start))){
            auto file=text.find("rem sauce = ",stop);
            if(file<end&&text.compare(file+12,11,"network.con")!=0)
                result+=source.substr(pos,end-pos)+"\n";
        }
        pos=end;
    }
    return result;
}
// A packed file replaces its entire lower-priority file. Recover only
// specific still-referenced declarations, never overlay the whole parent.
template<class P> void dependencies(P& p){
    auto supply=[&](std::string mod,std::string path,std::set<std::string> names){
        auto bytes=p.read("@dependency/"+mod+"/"+path);
        if(bytes.empty())return;
        std::istringstream rows(bytes);
        auto current=lower(p.read(path));
        std::string restore;
        bool selected=false,comment=false;
        for(std::string row;std::getline(rows,row);){
            auto w=tokens(row);
            if(w.empty())continue;
            if(w[0]=="beginrem"){comment=true;continue;}
            if(w[0]=="endrem"){comment=false;continue;}
            if(comment||w[0]=="rem")continue;
            if(w[0]=="objecttemplate.create"||w[0]=="objecttemplate.active")
                selected=w.size()==3&&w[1]=="projectile"&&names.count(w[2])&&
                         current.find("objecttemplate.create projectile "+w[2]+"\r")==std::string::npos&&
                         current.find("objecttemplate.create projectile "+w[2]+"\n")==std::string::npos;
            if(selected&&w[0].rfind("objecttemplate.",0)==0)restore+=row+'\n';
        }
        if(!restore.empty())p.set(path.substr(0,path.rfind('/')+1)+"inherited.con",restore);
    };
    supply("fh","objects/handweapons/common/weapons.con",{
        "20mmaaprojectile","20mmprojectile","23mmprojectile","30mmprojectile","40mmaaprojectile",
        "cal50projectile","tracer_25mmaa_projectile","tracer_40mmaaprojectile","tracer_cal50projectile",
        "tracer_cal50projectilegreen","tracer_cal50projectileorange","tracer_projectile20mm",
        "tracer_projectile20mmorange","tracer_projectile20mmpink","tracer_projectile23mm",
        "tracer_projectile30mm","tracer_projectileflak20"});
    supply("fh","objects/vehicles/common/weapons.con",{"53cmtorpedo","60cmtorpedo"});
    supply("bf1942","objects/stationary_weapons/common/objects.con",{"browning_projectile","tracer_projectile"});
}
template<class P> void outfits(P& p){
    for(std::string target:{"ausssoldier","canadiansoldier","ddaypolish","turbowrenchbritishsoldier",
                            "turbowrenchussoldier","usmarinesoldier"}){
        const std::string base="objects/soldiers/",path=base+target+"/objects.con";
        auto body=p.read(path);
        const bool us=target.find("usmarinesoldier")!=std::string::npos||target=="turbowrenchussoldier";
        const std::string head=us?"ussoldiercomplexhead":"britsoldiercomplexhead";
        const std::string child="objecttemplate.addtemplate ",decl="objecttemplate.create animatedbundle ";
        if(lower(body).find(child+head)==std::string::npos||lower(body).find(decl+head+"1")!=std::string::npos)continue;
        auto source=p.read(base+(us?"ussoldier":"britishsoldier")+"/objects.con");
        auto folded=lower(source);
        std::string extra;
        for(int i=1;i<=6;++i){
            const auto pos=folded.find(decl+head+std::to_string(i));
            if(pos==std::string::npos)throw std::runtime_error("Missing shared soldier head: "+head);
            const auto end=folded.find("objecttemplate.create ",pos+decl.size());
            auto item=source.substr(pos,end-pos);
            item.insert(decl.size(),target+"_");
            extra+='\n'+item;
        }
        for(size_t pos=0;(pos=lower(body).find(child+head,pos))!=std::string::npos;){
            pos+=child.size();body.insert(pos,target+"_");
        }
        if(target=="usmarinesoldier"){
            auto at=folded.find("objecttemplate.create simpleobject ussoldierhead");
            if(at==std::string::npos)at=folded.find("objecttemplate.create animatedbundle ussoldierhead");
            if(at!=std::string::npos)extra+="\n"+source.substr(at);
        }
        p.set(path,body+extra);
    }
}
}