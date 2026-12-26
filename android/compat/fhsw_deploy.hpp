// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace fhsw_deploy {
template<class P> void seatBindings(P& patch,std::string& stations){
    // The inherited vehicle still declares its auxiliary seat. Retain the
    // FHSW primary entry and import just that seat's original FH plugins.
    const std::string file="objects/vehicles/land/jagdpanther/ai/objects.con";
    auto current=patch.read(file);
    if(!current.empty()&&current.find("aiTemplate.create JagdPantherBowMG")==std::string::npos){
        auto parent=patch.read("@dependency/fh/"+file);
        auto start=parent.find("rem  *** The JagdPantherBowMG");
        if(start!=std::string::npos)patch.set(file,current+"\n"+parent.substr(start));
    }
    // The additional placements point at names missing from the 0.81 AI
    // archive. Reuse the corresponding shipped station provider on these
    // specific objects. This private vehicle view never edits the RFA.
    const std::map<std::string,std::string> providers={
        {"breda37","Breda37Tripod"},{"browning","BrowningTripod"},{"dp1928","DT1928Tripod"},
        {"dshk38","DT1928Tripod"},{"lewis","LewisTripod"},{"mg34","MG34Tripod"},
        {"mg42","MG42Tripod"},{"nambu92","Nambu92Tripod_AI"},{"nambu92_noscp","Nambu92Tripod_AI"},
        {"wz30","Wz30Tripod"},{"vickers","Wz30Tripod"}
    };
    std::string out,role;std::istringstream input(stations);
    for(std::string row;std::getline(input,row);){
        auto w=tokens(row);
        if(!w.empty()&&(w[0]=="objecttemplate.create"||w[0]=="objecttemplate.active")){
            role.clear();
            if(w.size()==3&&w[1]=="playercontrolobject"){
                for(const auto& [part,provider]:providers)
                    if(w[2]=="middlepod_"+part+"_deploy"||w[2]=="aapod_"+part+"_deploy")role=provider;
                if(w[2]=="flamg42_deploy")role="MG42Tripod";
                if(w[2]=="dshk38_aamount_deploy")role="DT1928Tripod";
            }
        }
        if(!role.empty()&&w.size()==2&&w[0]=="objecttemplate.aitemplate")
            row="ObjectTemplate.aiTemplate "+role;
        out+=row+'\n';
    }
    stations=std::move(out);
}
// A complete assembly can inherit external parts or LOD declarations.
// Follow its dependencies without mounting every root in the archive.
inline std::string completeUnits(const std::string& packed,const std::set<std::string>& folders){
    auto selected=presentation::units(packed,folders);
    std::map<std::string,std::string> defs;
    std::set<std::string> todo,seen;
    auto links=[&](const Words& w){
        if(w.size()!=2)return;
        if(w[0]=="objecttemplate.addtemplate"||w[0]=="objecttemplate.projectiletemplate")todo.insert("o/"+w[1]);
        if(w[0]=="objecttemplate.geometry"||w[0]=="objecttemplate.setgeometry")todo.insert("g/"+w[1]);
        if(w[0]=="objecttemplate.lodselector")todo.insert("l/"+w[1]);
    };
    auto id=[](const Words& w)->std::string{
        if(w.size()!=3)return {};
        if(w[0]=="objecttemplate.create")return "o/"+w[2];
        if(w[0]=="geometrytemplate.create")return "g/"+w[2];
        if(w[0]=="lodselectortemplate.create")return "l/"+w[2];
        return {};
    };
    std::istringstream within(selected);
    for(std::string s;std::getline(within,s);){
        auto w=tokens(s);links(w);auto key=id(w);if(!key.empty())seen.insert(key);
    }
    std::istringstream rows(packed);std::string active;bool comment=false;
    for(std::string s;std::getline(rows,s);){
        auto w=tokens(s);if(w.empty())continue;
        if(w[0]=="beginrem")comment=true;
        if(w[0]=="endrem")comment=false;
        if(comment||w[0]=="rem")continue;
        auto key=id(w);
        if(!key.empty()){
            active=defs.count(key)||seen.count(key)?"":key;
        }else if(w[0].find(".active")!=std::string::npos)active.clear();
        if(!active.empty()&&(w[0].rfind("objecttemplate.",0)==0||w[0].rfind("geometrytemplate.",0)==0||
           w[0].rfind("lodselectortemplate.",0)==0))defs[active]+=s+'\n';
    }
    while(!todo.empty()){
        auto key=*todo.begin();todo.erase(todo.begin());
        if(!seen.insert(key).second||!defs.count(key))continue;
        selected+=defs.at(key);
        std::istringstream block(defs.at(key));
        for(std::string s;std::getline(block,s);)links(tokens(s));
    }
    return selected;
}
}
