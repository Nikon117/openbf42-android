// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_startup.hpp"
#include "console_arguments.hpp"
#include "level_textures.hpp"
#include "menu_font.hpp"
#include "particle_effects.hpp"
#include <algorithm>
#include <cmath>
#include <sstream>

namespace bf {
// WPart is a camera-centred weather volume. It uses level textures and its
// own clock, independent of projectile emission, physics and the shared RNG.
class WeatherParticles {
    struct Drop { V3 position,velocity; float phase; };
    std::vector<Drop> drops;
    std::vector<std::string> images;
    V3 extent{},speed{},offset{};
    V2 size{};
    simd::float4 tint{1,1,1,1};
    float age=0,fadeZ=0,fadeIn=0,acceleration=0,minPixels=0,maxPixels=0;
    bool streak=false,placed=false;

    static float number(const std::string& word){
        std::istringstream in(word);
        float value;
        if(!(in>>value)||!std::isfinite(value)||!(in>>std::ws).eof())throw std::runtime_error("Invalid weather value");
        return value;
    }
    static V3 triple(const std::string& word){
        std::istringstream in(word);std::string x,y,z;
        std::getline(in,x,'/');std::getline(in,y,'/');std::getline(in,z,'/');
        return {number(x),number(y),number(z)};
    }
    V3 center(M4 view)const{
        return view.columns[3].xyz+view.columns[0].xyz*offset.x+
               view.columns[1].xyz*offset.y+view.columns[2].xyz*offset.z;
    }
public:
    size_t count()const{return drops.size();}
    void load(Vfs& assets,const std::vector<AiStartupCommand>& commands,ParticleEffects& effects){
        *this=WeatherParticles{};
        bool active=false,camera=true;
        int count=0;float radius=0,variation=0;V3 scale{1,1,1};
        std::map<int,std::string> textures;
        for(const auto& command:commands)try{
            if(command.args.empty())continue;
            auto key=canonical(command.name).substr(6);
            if(key.rfind("set",0)==0)key.erase(0,3);
            const auto& arg=command.args[0];
            if(key=="active"){
                const auto token=canonical(arg);
                if(token=="c_true"||token=="true")active=true;
                else if(token=="c_false"||token=="false")active=false;
                else active=OriginalConsoleBoolArgument{}.extract(arg);
            }
            else if(key=="centeraroundobject")camera=canonical(arg)=="objectmanagercamera";
            else if(key=="type")streak=number(arg)==1;
            else if(key=="radius")radius=number(arg);
            else if(key=="numparticles")count=std::stoi(arg);
            else if(key=="partsize"){
                const auto split=arg.find('/');
                size={number(arg.substr(0,split)),number(split==std::string::npos?arg:arg.substr(split+1))};
            }
            else if(key=="scale")scale=triple(arg);
            else if(key=="speed")speed=triple(arg);
            else if(key=="displacement")offset=triple(arg);
            else if(key=="random")variation=number(arg);
            else if(key=="pointspriteminsize")minPixels=number(arg);
            else if(key=="pointspritemaxsize")maxPixels=number(arg);
            else if(key=="acceleration")acceleration=number(arg);
            else if(key=="fadez")fadeZ=number(arg);
            else if(key=="fadeinvalue")fadeIn=number(arg);
            else if(key=="color"){
                if(arg.find('/')==std::string::npos){
                    const float v=number(arg);tint={v,v,v,1};
                }else{
                    const auto rgb=triple(arg);
                    const auto alpha=std::count(arg.begin(),arg.end(),'/')==3?number(arg.substr(arg.rfind('/')+1)):1.f;
                    tint={rgb.x,rgb.y,rgb.z,alpha};
                }
            }else if(key=="texture"&&command.args.size()==2)textures[std::stoi(arg)]=canonical(command.args[1]);
        }catch(const std::bad_alloc&){throw;}
        catch(const std::exception& e){
            effects.issues.push_back(command.source.file+":"+std::to_string(command.source.line)+" "+command.name+": "+e.what());
        }
        if(!active||!camera||count<=0||textures.empty())return;
        extent=scale*radius;
        if(count>65536||!simd::all(simd::isfinite(extent))||simd::any(extent<=V3{})||size.x<=0||size.y<=0){
            effects.issues.push_back("Invalid weather particle volume");return;
        }
        const LevelTexturePaths paths(assets,assets.levelPrefix());
        for(auto& [id,authored]:textures)try{
            if(authored.empty())continue;
            const auto key=paths.resolve(assets,authored.rfind("texture/",0)? "texture/"+authored:authored);
            if(key.empty()||!assets.contains(key))throw std::runtime_error("Missing texture");
            if(!effects.textures.count(key)){
                auto data=assets.read(key);
                auto image=std::filesystem::path(key).extension()==".dds"?decodeDDS(data):decodeMenuTGA(data);
                effects.textures.emplace(key,std::move(image));
            }
            images.push_back(key);
        }catch(const std::bad_alloc&){throw;}
        catch(const std::exception& e){effects.issues.push_back("WPart "+authored+": "+e.what());}
        if(images.empty())return;
        uint32_t seed=originalEngineRandomSeed;
        auto unit=[&]{return 2.f*originalEngineUniform(seed)-1.f;};
        drops.reserve(count);
        for(int i=0;i<count;++i){
            const V3 p{unit(),unit(),unit()},v{unit(),unit(),unit()};
            drops.push_back({p*extent,speed+v*variation,unit()*3.14159265f});
        }
    }
    void update(float dt,const M4& view){
        if(drops.empty())return;
        const auto middle=center(view);
        age+=dt;
        for(auto& drop:drops){
            if(!placed)drop.position+=middle;
            else{
                drop.position+=drop.velocity*dt;
                if(!streak)drop.position.x+=std::sin(age+drop.phase)*acceleration*dt;
            }
            // Wrap in world space. A turn or a respawn must never drag the
            // whole cloud along with the camera or accumulate stale drops.
            for(unsigned axis=0;axis<3;++axis){
                const float delta=drop.position[axis]-middle[axis],half=extent[axis];
                if(std::abs(delta)>half)drop.position[axis]-=2*half*std::floor((delta+half)/(2*half));
            }
        }
        placed=true;
    }
    void append(std::vector<ParticleSprite>& sprites,const M4& view,float tanX,float tanY,int height)const{
        if(!placed||drops.empty())return;
        const V3 right=view.columns[0].xyz,up=view.columns[1].xyz;
        // Batch by authored texture to avoid a state change for each streak.
        for(size_t t=0;t<images.size();++t)for(size_t i=t;i<drops.size();i+=images.size()){
            const auto& drop=drops[i];
            const auto rel=drop.position-view.columns[3].xyz;
            const float z=simd::dot(rel,view.columns[2].xyz);
            if(z<=.05f||std::abs(simd::dot(rel,right))>tanX*z+size.y||std::abs(simd::dot(rel,up))>tanY*z+size.y)continue;
            float alpha=fadeZ>0?std::clamp((fadeZ-z)/std::max(fadeIn,1.f),0.f,1.f):1;
            if(fadeIn>0)alpha*=std::min(1.f,z/fadeIn);
            if(alpha<=0)continue;
            ParticleSprite s;s.texture=images[t];s.center=drop.position;s.viewDepth=z;
            s.color=tint;s.color.w*=alpha;s.uv=originalParticleUV(0,0);
            V2 dir{0,1};float x=.5f*size.x,y=.5f*size.y;
            if(streak){
                const V2 projected{simd::dot(drop.velocity,right),simd::dot(drop.velocity,up)};
                const float length=std::hypot(projected.x,projected.y);
                if(length>1.e-5f)dir=projected/length;
            }else{
                const float unit=z*tanY/std::max(height,1);
                if(minPixels>0)x=std::max(x,unit*minPixels);
                if(maxPixels>0)x=std::min(x,unit*maxPixels);
                y=x;
            }
            const auto halfHeight=dir*y,halfWidth=V2{dir.y,-dir.x}*x;
            s.offsets={halfHeight-halfWidth,halfHeight+halfWidth,halfWidth-halfHeight,-halfHeight-halfWidth};
            sprites.push_back(std::move(s));
        }
    }
};
}
