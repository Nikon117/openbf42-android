// SPDX-License-Identifier: GPL-3.0-or-later
#include "registry.hpp"
#include "patch_api.hpp"
#include "jeep_live.hpp"
#include "terrain.hpp"
#include <android/log.h>
#include <dlfcn.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <fstream>
#include <sstream>
#include <map>
#include <stdexcept>
#include <cstring>
#include <cerrno>
#include <set>

namespace mobile {
using namespace bf;
namespace {
void logMessage(const char* message){
    __android_log_print(ANDROID_LOG_INFO,"OpenBF42","Mod compatibility: %s",message);
}
struct Session {
    Vfs& files;
    std::map<std::string,Bytes> inputs,outputs;
    std::string error;
    std::shared_ptr<void> library;
    const GameModActivation* active=nullptr;
    std::map<std::string,std::unique_ptr<Archive>> dependencies;
    static int read(void* context,const char* path,const uint8_t** data,size_t* size){
        auto& s=*static_cast<Session*>(context);
        try{
            auto [it,fresh]=s.inputs.try_emplace(path);
            auto& bytes=it->second;
            if(fresh){
                if(it->first.rfind("@lexicon/",0)==0){
                    const auto& p=s.files.originalLexiconFiles().at(std::stoul(it->first.substr(9)));
                    std::ifstream stream(p,std::ios::binary|std::ios::ate);
                    const auto length=stream.tellg();
                    if(length<0||length>16777216)throw std::runtime_error("Invalid mod lexicon size");
                    stream.seekg(0);bytes.resize(size_t(length));
                    if(!stream.read(reinterpret_cast<char*>(bytes.data()),length))throw std::runtime_error("Cannot read mod lexicon");
                }else if(it->first=="@levelobjects"){
                    std::string listing;
                    const auto prefix=s.files.levelPrefix()+"/objects/";
                    for(const auto& key:s.files.names())if(key.rfind(prefix,0)==0&&key.size()>4&&
                        key.compare(key.size()-4,4,".con")==0)listing+=key+'\n';
                    bytes.assign(listing.begin(),listing.end());
                }else if(it->first=="@objects"){
                    std::string listing;
                    for(const auto& key:s.files.names())if(key.rfind("objects/",0)==0&&key.size()>4&&
                        key.compare(key.size()-4,4,".con")==0)listing+=key+'\n';
                    bytes.assign(listing.begin(),listing.end());
                }else if(it->first.rfind("@dependency/",0)==0){
                    auto split=it->first.find('/',12);
                    if(!s.active||split==std::string::npos)return 0;
                    const auto id=canonical(it->first.substr(12,split-12));
                    const auto resource=canonical(it->first.substr(split+1));
                    if(resource.rfind("objects/",0)!=0||resource.find("..")!=std::string::npos)return 0;
                    auto& archive=s.dependencies[id];
                    if(!archive)for(const auto& root:s.active->searchRoots()){
                        if(canonical(root.filename().string())!=id)continue;
                        const auto name=gameModFile(root,"Archives/objects.rfa");
                        if(!name.empty())archive=std::make_unique<Archive>(name);
                        break;
                    }
                    if(!archive){s.inputs.erase(it);return 0;}
                    auto& entries=archive->entries();
                    auto found=std::find_if(entries.begin(),entries.end(),[&](auto& e){return canonical(e.name)==resource;});
                    if(found==entries.end()){s.inputs.erase(it);return 0;}
                    bytes=archive->read(*found);
                }else{
                    if(!s.files.contains(path)){s.inputs.erase(it);return 0;}
                    bytes=s.files.read(path);
                }
            }
            *data=bytes.data();*size=bytes.size();return 1;
        }catch(const std::exception& e){s.error=e.what();return -1;}
    }
    static int replace(void* context,const char* path,const uint8_t* data,size_t size){
        auto& s=*static_cast<Session*>(context);
        try{
            if(!path||!*path||size>32u*1024*1024||s.outputs.size()>4096)
                throw std::runtime_error("Invalid overlay data");
            auto& value=s.outputs[canonical(path)];
            if(size)value.assign(data,data+size);else value.clear();
            return 1;
        }catch(const std::exception& e){s.error=e.what();return -1;}
    }
    std::string read(const std::string& path){
        const uint8_t* bytes=nullptr;size_t size=0;
        const int status=read(this,path.c_str(),&bytes,&size);
        if(status<0)throw std::runtime_error(error);
        return status&&size?std::string(reinterpret_cast<const char*>(bytes),size):std::string{};
    }
    void set(const std::string& key,const std::string& bytes){
        if(!replace(this,key.c_str(),reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()))
            throw std::runtime_error("Could not prepare mounted resource: "+key);
    }
    void apply(const GameModActivation& active,const char* level,const char* mode){
        // This is the only opt-in. Never dispatch by a dependency name,
        // file contents, map spelling, saved preference or directory scan.
        this->active=&active;
        const auto& mod=active.mod();
        if(canonical(mod.id)!="fhsw")return;
        // Only a trusted, separately packaged APK library can be loaded.
        void* handle=dlopen("libopenbf42_fhsw.so",RTLD_NOW|RTLD_LOCAL);
        if(!handle)throw std::runtime_error(std::string("Missing compatibility library: ")+dlerror());
        library=std::shared_ptr<void>(handle,dlclose);
        auto patch=reinterpret_cast<ApplyModPatch>(dlsym(handle,"openbf42_apply_patch"));
        if(!patch)throw std::runtime_error("Invalid compatibility interface");
        ModPatchHost host{1,mod.id.c_str(),mod.version.c_str(),level,mode,files.originalLexiconFiles().size(),this,read,replace,logMessage};
        if(!patch(&host)){
            if(auto it=outputs.find("@error");it!=outputs.end())error.assign(it->second.begin(),it->second.end());
            throw std::runtime_error(error.empty()?"Mod compatibility pass failed":error);
        }
    }
};
// Recover a roster only when a later archive has actually shadowed a
// dependency declaration. Keep authored local kits, team numbers and slots.
struct RosterKit {
    std::string file,role,team,geometry;
    std::set<std::string> children;
};
using KitTable=std::map<std::string,RosterKit>;
static void readRoster(const std::string& file,const std::string& script,KitTable& kits,
                       std::map<std::string,std::string>& types){
    std::istringstream lines(script);std::string line;
    RosterKit* current=nullptr;unsigned comments=0;
    while(std::getline(lines,line)){
        std::istringstream args(line);std::string cmd,a,b;
        if(!(args>>cmd))continue;
        cmd=canonical(cmd);
        if(cmd=="beginrem"){++comments;continue;}
        if(cmd=="endrem"){if(comments)--comments;continue;}
        if(comments||!(args>>a))continue;
        a=canonical(a);
        if(cmd=="objecttemplate.create"&&args>>b){
            b=canonical(b);types.try_emplace(b,a);current=nullptr;
            if(a=="kit"){
                auto [it,first]=kits.try_emplace(b);
                if(first){current=&it->second;current->file=file;}
            }
        }else if(cmd=="objecttemplate.active")current=nullptr;
        else if(current){
            if(cmd=="objecttemplate.settype")current->role=a;
            if(cmd=="objecttemplate.setkitteam")current->team=a;
            if(cmd=="objecttemplate.geometry")current->geometry=a;
            if(cmd=="objecttemplate.addtemplate")current->children.insert(a);
        }
    }
}
static std::string rosterReplacement(const std::string& name,const KitTable& current,const KitTable& inherited,
    const std::map<std::string,std::string>& types,const std::map<std::string,std::string>& inheritedTypes){
    const auto original=inherited.find(name);
    if(original==inherited.end()||original->second.role.empty())return {};
    const auto& base=original->second;
    auto missingItem=[&](const RosterKit& kit){
        for(const auto& child:kit.children)if(!types.count(child)){
            auto i=inheritedTypes.find(child);
            if(i!=inheritedTypes.end()&&i->second=="handfirearms")return true;
        }
        return false;
    };
    const auto found=current.find(name);
    if(found!=current.end()&&(!missingItem(found->second)||found->second.children!=base.children))return {};
    std::string best;size_t score=0;bool ambiguous=false;
    for(auto& [id,candidate]:current){
        if(id==name||candidate.role!=base.role||missingItem(candidate))continue;
        if(!base.team.empty()&&!candidate.team.empty()&&base.team!=candidate.team)continue;
        size_t shared=0;
        for(const auto& child:candidate.children){
            auto t=types.find(child);
            if(t!=types.end()&&t->second=="kitpart"&&base.children.count(child))++shared;
        }
        // Same archive path is strongest evidence. An inherited regional
        // kit can instead match shared clothing of the same class.
        if(candidate.file==base.file){
            // A regional variant in the same file can carry a common radio
            // that the standard kit omits. Prefer the unsuffixed replacement.
            auto sep=id.rfind('_');
            if(sep!=std::string::npos){
                auto parent=current.find(id.substr(0,sep));
                if(parent!=current.end()&&parent->second.file==base.file&&parent->second.role==base.role&&
                    !missingItem(parent->second))continue;
            }
            shared+=128;
        }else{
            if(!shared||found==current.end()||inherited.count(id))continue;
            // A shared wearable alone cannot determine the team. Use
            // the parent declaration behind the candidate's own file.
            bool sameFamily=false,otherFamily=false;
            for(const auto& [key,donor]:inherited){
                if(donor.file!=candidate.file||donor.role!=base.role)continue;
                if(!base.geometry.empty()&&base.geometry==donor.geometry)sameFamily=true;
                else if(!base.team.empty()&&!donor.team.empty()&&base.team!=donor.team)otherFamily=true;
            }
            if(sameFamily)shared+=32;
            else if(otherFamily)continue;
        }
        if(shared>score){score=shared;best=id;ambiguous=false;}
        else if(shared==score){
            if(id.rfind(best+"_",0)==0)continue;
            if(best.rfind(id+"_",0)==0){best=id;continue;}
            ambiguous=true;
        }
    }
    return ambiguous?std::string{}:best;
}
static void inheritKitResources(Session& s,const GameModActivation& active,const std::string& level,
                                 const std::vector<std::string>& files){
    std::vector<std::string> parents;
    for(const auto& root:active.searchRoots()){
        auto id=canonical(root.filename().string());
        if(!id.empty()&&id!=canonical(active.mod().id))parents.push_back("@dependency/"+id+"/");
    }
    if(parents.empty())return;
    auto source=[&](const std::string& file){
        for(auto& prefix:parents){auto data=s.read(prefix+file);if(!data.empty())return data;}
        return std::string{};
    };
    KitTable kits,defaults;std::map<std::string,std::string> mounted,original;
    std::map<std::string,std::string> edited;
    const auto local=level+"/objects/";
    for(const auto& path:files){
        const bool items=path.rfind("objects/items/",0)==0;
        const bool handheld=path.rfind("objects/handweapons/",0)==0;
        if(!items&&!handheld&&path.rfind(local,0)!=0)continue;
        const auto leaf=std::filesystem::path(path).filename();
        if(leaf=="objects.con"||leaf=="weapons.con"||leaf=="compressed.con"){
            auto script=s.read(path);
            readRoster(path,script,kits,mounted);
            if(items||handheld){
                auto base=source(path);
                if(!base.empty())readRoster(path,base,defaults,original);
            }
            if(items)edited.emplace(path,std::move(script));
        }
        if(!items||leaf!="geometries.con"||path.find("/common/")==std::string::npos)continue;
        auto base=source(path);
        if(base.empty())continue;
        auto own=s.read(path);
        if(own.empty()||base==own)continue;
        // Merge whole missing declarations. A geometry defined by the
        // active package must not have its file or LOD values replaced.
        auto nameOf=[](const std::string& text){
            std::istringstream in(text);std::string action,type,id;
            if(in>>action>>type>>id&&canonical(action)=="geometrytemplate.create")return canonical(id);
            return std::string{};
        };
        std::set<std::string> present;std::string line,appendix;
        std::istringstream current(own),parent(base);
        while(std::getline(current,line))present.insert(nameOf(line));
        bool append=false;
        while(std::getline(parent,line)){
            auto id=nameOf(line);
            if(!id.empty())append=present.insert(id).second;
            if(append)appendix+=line+'\n';
        }
        if(!appendix.empty())s.set(path,own+"\n"+appendix);
    }
    auto init=level+"/init.con";
    std::istringstream input(s.read(init));std::string line,result;bool changed=false;
    while(std::getline(input,line)){
        std::istringstream fields(line);std::string command,name;int team,slot;
        if(fields>>command>>team>>slot>>name&&canonical(command)=="game.setkit"&&slot>=0){
            auto replacement=rosterReplacement(canonical(name),kits,defaults,mounted,original);
            if(!replacement.empty()){line.replace(line.find(name),name.size(),replacement);changed=true;}
        }
        result+=line+'\n';
    }
    if(changed)s.set(init,result);
    // Spelling aliases are resource data, not map identifiers. Never
    // displace a real declaration using the original spelling.
    const std::map<std::string,std::string> aliases{
        {"germ_deserthelmet","german_deserthelmet"},{"pol_medic_hippack","polish_medic_hippack"},
        {"pol_britt_bacpac","bac_pac_big_pol"}
    };
    for(auto& [path,script]:edited){
        bool dirty=false;std::istringstream data(script);std::string fixed;
        while(std::getline(data,line)){
            std::istringstream fields(line);std::string cmd,token;
            if(fields>>cmd>>token){
                cmd=canonical(cmd);auto key=canonical(token);
                if(cmd=="objecttemplate.addtemplate"&&!mounted.count(key)){
                    auto it=aliases.find(key);
                    if(it!=aliases.end()&&mounted.count(it->second)){
                        line.replace(line.find(token),token.size(),it->second);dirty=true;
                    }
                }else if(cmd=="objecttemplate.settype"&&key=="engineerlandmine"){
                    line.replace(line.find(token),token.size(),"Engineer");dirty=true;
                }
            }
            fixed+=line+'\n';
        }
        if(dirty)s.set(path,fixed);
    }
}
void append32(Bytes& b,size_t value){
    if(value>UINT32_MAX)throw std::runtime_error("Overlay too large");
    for(unsigned shift=0;shift<32;shift+=8)b.push_back(uint8_t(value>>shift));
}
constexpr char marker[]="OpenBF42 private overlay v1";
// A force-stop may not run C++ destructors. Reclaim only files written by
// this loader, under the current app root, with no active owner.
void collectStale(const std::filesystem::path& root){
    std::error_code error;
    for(std::filesystem::directory_iterator it(root,error),end;!error&&it!=end;it.increment(error)){
        const auto name=it->path().filename().string();
        if(name.rfind(".ob42-overlay-",0)!=0||name.size()!=20||!it->is_regular_file(error))continue;
        const auto file=it->path();
        int fd=open(file.c_str(),O_RDWR|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
        if(fd<0)continue;
        struct stat st{};char header[sizeof(marker)]{};
        if(fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_nlink==1&&
           flock(fd,LOCK_EX|LOCK_NB)==0&&pread(fd,header,sizeof(header),8)==sizeof(header)&&
           std::memcmp(header,marker,sizeof(marker))==0)unlink(file.c_str());
        ::close(fd);
    }
}
}
MenuLexicon activeLexicon(const GameModActivation& active,Vfs& files,AdditionalModes& modes){
    Session session{files};session.apply(active,nullptr,nullptr);
    modes.clear();
    for(const auto& [name,value]:session.outputs)if(name.rfind("@modes/",0)==0)
        modes.emplace(name.substr(7),std::string(value.begin(),value.end()));
    auto it=session.outputs.find("@lexicon");
    return it==session.outputs.end()?MenuLexicon::load(files):MenuLexicon::parse(it->second);
}
ModOverlay::~ModOverlay(){
    if(!file.empty()){std::error_code ec;std::filesystem::remove(file,ec);}
    if(!catalogFile.empty()){std::error_code ec;std::filesystem::remove(catalogFile,ec);}
    if(fileLock>=0)::close(fileLock);
    if(catalogLock>=0)::close(catalogLock);
}
const std::string& ModOverlay::visualSource(const std::string& source,const std::string& item)const{
    if(visualSources.empty())return source;
    auto it=visualSources.find(canonical(source+"/"+item));
    return it==visualSources.end()?source:it->second;
}
static void writeOverlay(const GameModActivation& active,const std::map<std::string,Bytes>& entries,
                         std::filesystem::path& file,int& lock){
    if(entries.empty())return;
    // Reuse the ordinary archive reader with a private, short-lived overlay.
    // No modification to engine parsers or to the user's RFA files.
    Bytes header(156,0),toc;append32(toc,entries.size());
    std::memcpy(header.data()+8,marker,sizeof(marker));
    size_t length=header.size();
    for(auto& [key,value]:entries){
        append32(toc,key.size());toc.insert(toc.end(),key.begin(),key.end());
        append32(toc,value.size());append32(toc,value.size());append32(toc,length);
        toc.resize(toc.size()+12);
        length+=value.size();
        if(length>UINT32_MAX)throw std::runtime_error("Overlay too large");
    }
    uint32_t offset=uint32_t(length);
    std::memcpy(header.data(),&offset,4);
    auto temp=(active.dataDirectory()/".ob42-overlay-XXXXXX").string();
    int fd=mkstemp(temp.data());
    if(fd<0)throw std::runtime_error("Cannot create private mod overlay");
    lock=fd;file=temp;
    if(flock(fd,LOCK_EX|LOCK_NB)!=0)std::memset(header.data()+8,0,sizeof(marker));
    auto write=[&](const Bytes& bytes){
        for(size_t done=0;done<bytes.size();){
            auto n=::write(fd,bytes.data()+done,bytes.size()-done);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)throw std::runtime_error("Cannot write private mod overlay");
            done+=size_t(n);
        }
    };
    write(header);
    for(auto& entry:entries)write(entry.second);
    write(toc);
}
void ModOverlay::mount(const GameModActivation& active,Vfs& files,const std::string& mode){
    level=files.levelPrefix();
    traceMounts=false;
    Session session{files};session.apply(active,level.c_str(),mode.c_str());
    library=std::move(session.library);
    if(library)bindings.accepts=reinterpret_cast<VehicleComponentBinding>(dlsym(library.get(),"openbf42_bind_component"));
    else{
        // These are capabilities of the mounted object graph. Each consumer
        // checks the corresponding component type and authored properties.
        traceMounts=true;
        bindings.accepts=[](const char*,const char*,const char* kind){
            return !std::strcmp(kind,"tracklayout")||!std::strcmp(kind,"itemlink")||
                !std::strcmp(kind,"poolpoint")||!std::strcmp(kind,"emptyitem")||!std::strcmp(kind,"itemvehicle");
        };
        const auto animations=level+"/animations/";
        const auto objects=level+"/objects/";
        const auto listing=files.names();
        for(const auto& path:listing){
            if(path.rfind(animations,0)==0){
                const auto name=path.substr(level.size()+1);
                const auto ext=std::filesystem::path(name).extension();
                if((ext==".ske"||ext==".baf"||ext==".skn")&&!files.contains(name))
                    session.outputs.emplace(name,files.read(path));
            }
            if(path.rfind(objects,0)==0&&std::filesystem::path(path).filename()=="geometries.con"){
                auto script=session.read(path);std::istringstream input(script);std::string line,fixed;bool changed=false;
                while(std::getline(input,line)){
                    std::istringstream args(line);std::string cmd,token,file;
                    if(args>>cmd>>token>>file&&canonical(cmd)=="geometrytemplate.file"&&canonical(token)=="rem"){
                        const auto asset="standardmesh/"+canonical(file)+".sm";
                        if(files.contains(asset)||files.contains(level+"/"+asset)){line=cmd+" "+file;changed=true;}
                    }
                    fixed+=line+'\n';
                }
                if(changed)session.set(path,fixed);
            }
        }
        const auto sky=level+"/init/skyandsun.con";
        auto skyScript=session.read(sky);
        std::istringstream skyLines(skyScript);
        for(std::string line;std::getline(skyLines,line);){
            std::string command,mesh;std::istringstream fields(line);
            if(!(fields>>command>>mesh)||canonical(command)!="geometrytemplate.file")continue;
            auto file="standardmesh/"+canonical(mesh)+".sm";
            if(files.contains(file)||files.contains(level+"/"+file))continue;
            // A missing sky needs a complete mesh/material pair.
            for(const auto& candidate:{"sky_wake_m1","sky_bocage_m1"}){
                const auto base=std::string("standardmesh/")+candidate;
                if(!files.contains(base+".sm")||!files.contains(base+".rs"))continue;
                skyScript.replace(skyScript.find(line)+line.find(mesh),mesh.size(),candidate);
                session.set(sky,skyScript);break;
            }
            break;
        }
        const auto minimap=level+"/textures/ingamemap.dds";
        if(!files.contains(minimap)&&!files.contains(level+"/textures/ingamemap.tga")){
            // Supply a north-up overview from the actual terrain textures
            // when an editor export omitted its minimap.
            auto terrain=Terrain::load(files,level.substr(level.rfind('/')+1));
            auto atlas=terrain.textureAtlas(files);
            constexpr uint32_t size=512;
            uint32_t header[32]={0x20534444,124,0x100f,size,size,4*size};
            header[19]=32;header[20]=0x41;header[22]=32;
            header[23]=255;header[24]=0xff00;header[25]=0xff0000;header[26]=0xff000000;header[27]=0x1000;
            auto& dds=session.outputs[minimap];dds.resize(128+size*size*4);
            std::memcpy(dds.data(),header,128);
            for(uint32_t y=0;y<size;++y)for(uint32_t x=0;x<size;++x){
                auto sx=x*atlas.width/size,sz=(size-1-y)*atlas.height/size;
                auto pixel=dds.data()+128+(y*size+x)*4;
                std::copy_n(atlas.rgba.data()+(sz*atlas.width+sx)*4,3,pixel);pixel[3]=255;
                float u=(x+.5f)*terrain.worldSize/size,v=(size-y-.5f)*terrain.worldSize/size;
                if(terrain.heightAt(u,v)<terrain.waterLevelAt(u,v)){pixel[0]=54;pixel[1]=96;pixel[2]=122;}
            }
        }
        inheritKitResources(session,active,level,listing);
        std::string line,result;
        // Resolve legacy template probes against the active archive stack
        // once, before the individual AI, roster and control point passes.
        auto tweaks=level+"/ai_tweaks.con";
        auto script=session.read(tweaks);
        if(canonical(script).find("objecttemplate.info")!=std::string::npos){
            std::set<std::string> templates;
            auto ends=[](const std::string& s,const std::string& suffix){return s.size()>=suffix.size()&&s.compare(s.size()-suffix.size(),suffix.size(),suffix)==0;};
            for(const auto& file:files.names()){
                if(file.rfind("objects/",0)!=0&&file.rfind(level+"/objects/",0)!=0)continue;
                if(!ends(file,"/objects.con")&&!ends(file,"/compressed.con"))continue;
                std::istringstream data(files.text(file));int depth=0;
                while(std::getline(data,line)){
                    std::istringstream args(line);std::string command,type,id;args>>command;command=canonical(command);
                    if(command=="beginrem")++depth;
                    if(command=="endrem"&&depth)--depth;
                    if(!depth&&command=="objecttemplate.create"&&args>>type>>id)templates.insert(canonical(id));
                }
            }
            result.clear();std::istringstream data(script);
            while(std::getline(data,line)){
                std::istringstream args(line);std::string command,id,arrow,target;
                if(args>>command>>id>>arrow>>target&&canonical(command)=="objecttemplate.info"&&arrow=="->")
                    line="echo "+(templates.count(canonical(id))?id:std::string("\"No object template\""))+" -> "+target;
                result+=line+'\n';
            }
            session.set(tweaks,result);
        }
    }
    session.inputs.clear();
    collectStale(active.dataDirectory());
    std::map<std::string,Bytes> catalog;
    files.levelScriptDefaults.clear();
    for(auto it=session.outputs.begin();it!=session.outputs.end();){
        if(it->first=="@leveldefaults"){
            files.levelScriptDefaults.assign(it->second.begin(),it->second.end());
            it=session.outputs.erase(it);
            continue;
        }
        if(it->first.rfind("@preload/",0)==0)bindings.preloads.push_back(it->first.substr(9));
        else if(it->first=="@mountedtracers")traceMounts=true;
        else if(it->first.rfind("@muzzle/",0)==0)
            sharedMuzzles.emplace(it->first.substr(8),std::string(it->second.begin(),it->second.end()));
        else if(it->first.rfind("@attachment/",0)==0){
            std::istringstream values(std::string(it->second.begin(),it->second.end()));
            float x,y,z;
            while(values>>x>>y>>z)if(std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z))
                attachmentOffsets[it->first.substr(12)].push_back(V3{x,y,z});
        }
        else if(it->first.rfind("@range/",0)==0)
            ranges.emplace(it->first.substr(7),std::stof(std::string(it->second.begin(),it->second.end())));
        else if(it->first.rfind("@visual/",0)==0)
            visualSources.emplace(it->first.substr(8),std::string(it->second.begin(),it->second.end()));
        else if(it->first.rfind("@source/",0)==0)
            aliases.emplace(it->first.substr(8),std::string(it->second.begin(),it->second.end()));
        else if(it->first.rfind("@vehicles/",0)==0)
            catalog.emplace(it->first.substr(10),std::move(it->second));
        else{++it;continue;}
        it=session.outputs.erase(it);
    }
    writeOverlay(active,catalog,catalogFile,catalogLock);
    writeOverlay(active,session.outputs,file,fileLock);
    if(!file.empty())files.mount(file);
}
std::unique_ptr<Vfs> ModOverlay::vehicleView(const GameModActivation& active,const Vfs& original,
        const std::filesystem::path& level)const{
    if(catalogFile.empty())return {};
    auto view=std::make_unique<Vfs>();active.mountLevel(*view,level);
    view->levelScriptMode=original.levelScriptMode;
    view->levelScriptDefaults=original.levelScriptDefaults;
    view->modeSources=original.modeSources;
    if(!file.empty())view->mount(file);
    view->mount(catalogFile);
    return view;
}
namespace {
template<class F> void eachModel(VehicleModels& models,F change){
    for(auto& m:models.vehicles)change(m);
    for(auto& entry:models.spawnTemplates)change(entry.second);
    for(auto& entry:models.weaponTargets)change(entry.second);
}
}
void ModOverlay::bindAttachments(const VehicleWeaponCatalog& catalog){
    // The active archive may already supply the correct display sockets.
    // Convert targets to deltas exactly once, against that live definition.
    for(auto it=attachmentOffsets.begin();it!=attachmentOffsets.end();){
        const auto pos=it->first.find_last_of('/');
        auto id=pos==std::string::npos?it->first:it->first.substr(pos+1);
        auto def=catalog.weapons.find(id);
        bool changed=false;
        if(def!=catalog.weapons.end()&&def->second.source.rfind("bf1942/levels/",0)!=0&&
           def->second.muzzles.size()==it->second.size()){
            for(size_t j=0;j<it->second.size();++j){
                auto& delta=it->second[j];
                delta-=def->second.muzzles[j].position;
                if(!simd::all(simd::isfinite(delta))||simd_length(delta)>32.f){changed=false;break;}
                changed|=simd_length_squared(delta)>1.e-8f;
            }
        }
        if(changed)++it;else it=attachmentOffsets.erase(it);
    }
}
void ModOverlay::bindWorld(JeepLiveWorld& world)const{
    if(!library){
        // Preserve signed supply changes on any map.
        world.vehicleSupplyHandler=[](ArmorState& target,float amount){
            if(std::isfinite(amount)&&amount<0)target.damage(-amount);
            else target.heal(amount);
        };
        return;
    }
    using RouteFor=DriveRoute (*)(const char*);
    if(auto route=reinterpret_cast<RouteFor>(dlsym(library.get(),"openbf42_driver_for"))){
        if(auto drive=route(level.c_str())){
            world.botGroundControl=[drive,states=std::map<int,ModDriverState>{}](const VehicleDynamics& v,int id,
                    VehicleTurretInput& controls,float dt)mutable{
                auto m=v.graph.nodes.front()->object.worldTransform();
                auto pos=m.columns[3],forward=m.columns[2];
                ModDriverInput input{id,pos.x,pos.z,forward.x,forward.z,simd_length(v.body.linear.velocity),
                                     dt,controls.throttle,controls.yaw};
                drive(&input,&states[id]);
                controls.throttle=input.throttle;controls.yaw=input.yaw;
            };
        }
    }
    auto adjust=reinterpret_cast<SupplyAdjustment>(dlsym(library.get(),"openbf42_supply_adjustment"));
    if(!adjust)return;
    world.vehicleSupplyHandler=[this,adjust](ArmorState& target,float amount){
        float damage=0;
        if(adjust(level.c_str(),amount,&damage))target.damage(damage);
        else target.heal(amount);
    };
}
void ModOverlay::resolveSources(VehicleModels& models)const{
    if(aliases.empty())return;
    eachModel(models,[&](VehicleModel& m){
        for(auto& node:m.nodes)if(auto i=aliases.find(node.source);i!=aliases.end())node.source=i->second;
    });
}
}
