// SPDX-License-Identifier: GPL-3.0-or-later
#include "environment.hpp"
#include "level_textures.hpp"
#include "standard_mesh_material.hpp"
#include "binary.hpp"
#include "console_vector.hpp"
#include "console_reused_float.hpp"
#include "ppc_numeric.hpp"
#include <string_view>
#include "ai_startup.hpp"
#include "menu_font.hpp"
#include <sstream>
#include <regex>
#include <iostream>
#include <cmath>
#include <algorithm>
#pragma STDC FP_CONTRACT OFF
namespace bf {
namespace {
std::map<std::string,std::string> commands(const std::string& text) {
    std::map<std::string,std::string> out;std::istringstream lines(text);std::string line;bool block=false;
    while(std::getline(lines,line)) {std::istringstream s(line);std::string key,value;s>>key;key=canonical(key);
        if(key=="beginrem"){block=true;continue;}if(key=="endrem"){block=false;continue;}
        if(block||key=="rem"||key.empty())continue;
        std::getline(s,value);auto first=value.find_first_not_of(" \t");if(first==std::string::npos)continue;
        value=value.substr(first);while(!value.empty()&&std::isspace(static_cast<unsigned char>(value.back())))value.pop_back();
        if(key=="water.color")key="water.shallowcolor"; // ConsoleClass117 and 116 write the same RGB field.
        out[key]=value;
    }return out;
}
float scalar(const std::string& s){size_t n=0;float x=std::stof(s,&n);demand(n==s.size()&&std::isfinite(x),"Nonliteral environment value");return x;}
simd::float3 vector(std::string s) {if(s.find('/')==s.npos){float x=scalar(s);return {x,x,x};}std::replace(s.begin(),s.end(),'/',' ');std::istringstream in(s);float x,y,z;std::string extra;demand(bool(in>>x>>y>>z)&&!(in>>extra)&&std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z),"Invalid environment vector");return {x,y,z};}
simd::float2 direction(const std::string& argument){
    // ConsoleClass126 at 0x2dadb4 overwrites one float twice and leaves
    // trailing characters unread. The shader builder normalizes at 0x2ee24c.
    const auto components=originalConsoleReusedFloatComponents<2>(argument,"water scroll direction");
    const simd::float2 value={components[0],components[1]};
    const float squared=std::fma(value.x,value.x,value.y*value.y);
    constexpr float epsilon=1.1920928955078125e-7f;
    if(std::fabs(squared-1.f)<epsilon)return value;
    if(squared<epsilon*epsilon)return {0,0};
    return value*(1.f/float(std::sqrt(double(squared))));
}
}
std::array<std::string,6> AuthoredEnvironmentMap::readFaces(const std::string& text) {
    std::istringstream input(text);std::string line;
    auto next=[&]{demand(bool(std::getline(input,line)),"Incomplete original CubeMap description");if(!line.empty()&&line.back()=='\r')line.pop_back();};
    next();demand(line=="[CubeMap]","Invalid original CubeMap header");std::array<std::string,6> result;
    for(auto& face:result){next();auto at=line.find('=');demand(at!=line.npos,"Missing original CubeMap face assignment");
        ++at;while(at<line.size()&&line[at]==' ')++at;
        face=canonical(line.substr(at));}
    return result;
}
AuthoredEnvironmentMap AuthoredEnvironmentMap::load(Vfs& assets,const std::string& prefix) {
    AuthoredEnvironmentMap result;
    AiStartupConsole console([&](const std::string& path)->std::optional<std::string>{
        const auto file=canonical(std::filesystem::path(path).lexically_normal().generic_string());
        if(assets.contains(file))return assets.text(file);return {};
    },[&](const AiStartupCommand& command){
        // getParamHandle0x231498 calls equalsIgnoreCase0x3a4d98.
        if(canonical(command.name)=="shadermanager.settextureparam"&&command.args.size()==2&&canonical(command.args[0])=="envmap")
            result.source=canonical(command.args[1]);
        return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
    });
    console.readProperty=[&](const std::string& name){return assets.levelScriptMode.readProperty(name);};
    console.relativePaths=true;console.run({canonical(prefix)+"/init.con"});
    if(result.source.empty())return result; // ShaderManager::Param texture starts null.
    result.source=resolveLevelFile(assets,prefix,result.source);
    LevelTexturePaths paths(assets,prefix);
    auto base=std::filesystem::path(result.source);
    if(base.extension()==".rcm"&&assets.contains(result.source)){
        result.facePaths=readFaces(assets.text(result.source));
        // getInfo opens the first declared filename directly. load then fills
        // each existing face through the overload without a default texture.
        auto first=resolveLevelFile(assets,prefix,result.facePaths.front());
        if(assets.contains(first)){
            const auto metadata=assets.read(first);
            Reader header{metadata};
            uint32_t edge=0;
            if(std::filesystem::path(first).extension()==".dds"){
                if(header.u32()==0x20534444&&header.u32()==124){header.skip(8);edge=header.u32();}
            }else if(std::filesystem::path(first).extension()==".tga"){
                header.skip(12);edge=header.u16();
            }
            bool complete=true;
            for(size_t face=0;face<result.faces.size();++face){
                auto& name=result.facePaths[face];
                const auto stem=std::filesystem::path(name).replace_extension().generic_string();
                name=resolveLevelFile(assets,prefix,stem+".dds");
                if(!assets.contains(name))name=resolveLevelFile(assets,prefix,stem+".tga");
                if(!assets.contains(name)){complete=false;break;}
                auto bytes=assets.read(name);
                const bool dds=std::filesystem::path(name).extension()==".dds";
                auto image=dds?decodeDDS(bytes):decodeMenuTGA(bytes);
                if(dds&&image.width>edge&&image.width==image.height){
                    auto levels=decodeDDSMipmaps(bytes);
                    auto match=std::find_if(levels.begin(),levels.end(),[&](const Image& lod){return lod.width==edge;});
                    if(match!=levels.end())image=std::move(*match);
                }
                if(image.width!=edge||image.height!=edge){complete=false;break;}
                // TextureManager disables mip allocation during explicit RCM
                // loading. The authored DDS chain can exceed the destination.
                result.faces[face]=std::move(image);
            }
            if(complete)return result;
            result.faces={};
        }
    }
    // The outer TextureManager::load retries the requested basename and
    // resolves defaultTexture as a regular two-dimensional texture.
    result.texture2D=paths.resolveWithFallback(assets,base.replace_extension().generic_string());
    return result;
}
simd::float4 standardMeshEnvironmentColor(simd::float4 previous,simd::float3 environment) {
    // Mac operation16: GL_MODULATE_ADD_ATI(Texture,Previous,1-PreviousAlpha).
    for(unsigned i=0;i<3;++i)previous[i]=std::clamp(previous[i]+environment[i]*(1-previous.w),0.f,1.f);
    return previous;
}
namespace {
using ColorField=simd::float3 StandardMeshLighting::*;
struct LightingProperty {std::string_view name;ColorField field;};
constexpr std::array<LightingProperty,4> mapLighting{{
    {"globalambientcolor",&StandardMeshLighting::globalAmbient},
    {"ambientcolor",&StandardMeshLighting::ambient},
    {"diffusecolor",&StandardMeshLighting::diffuse},
    {"specularcolor",&StandardMeshLighting::specular}
}};
simd::float3 mapColorArgument(const std::string& argument){
    const auto rgb=originalConsoleReusedFloatComponents<3>(argument,"Renderer color");
    return {rgb[0],rgb[1],rgb[2]};
}
simd::float3 packedMapColor(simd::float3 color){
    for(unsigned channel=0;channel<3;++channel){
        const auto scaled=double(color[channel]*255.f);
        // PPC conversion 0x7a4420 saturates to an unsigned 32-bit integer
        // before the renderer retains only its low byte.
        demand(!std::isnan(scaled),"Invalid renderer color component");
        const auto packed=uint32_t(std::clamp(scaled,0.,double(UINT32_MAX)));
        color[channel]=float(packed&255u)/255.f;
    }
    return color;
}
}
bool WorldFog::setStart(float value){
    if(value>=viewDistance||value>=end)return false;
    start=value;return true;
}
bool WorldFog::setEnd(float value){
    if(value>=viewDistance)return false;
    end=value;return true;
}
AiStartupCommandResult LevelRenderSettings::command(const AiStartupCommand& command,bool aiLevel){
    auto key=canonical(command.name);
    if(key=="treerenderer.swayenable"||key=="treerenderer.setswayenable"){
        if(command.args.size()!=1)return {AiStartupCommandStatus::Unsupported,"TreeRenderer.swayEnable requires one bool"};
        try{treeSwayEnabled=treeSwayArgument.extract(command.args[0]);}
        catch(const std::exception& e){return {AiStartupCommandStatus::Rejected,e.what()};}
        return {AiStartupCommandStatus::Applied,{}};
    }
    if(key=="game.setlightmaps"||key=="game.lightmaps"){
        if(command.args.size()!=1)return {AiStartupCommandStatus::Rejected,"Game.lightmaps requires a bool"};
        try{objectLightmaps=OriginalConsoleBoolArgument{}.extract(command.args.front());}
        catch(const std::exception& e){return {AiStartupCommandStatus::Rejected,e.what()};}
        return {AiStartupCommandStatus::Applied,{}};
    }
    const bool viewDistance=key=="game.setviewdistance"||key=="game.viewdistance";
    if(!viewDistance){
        if(key.rfind("renderer.",0)!=0)return {};
        key.erase(0,9);
        if(key.rfind("set",0)==0)key.erase(0,3); // ConsoleObjects set-prefix lookup.
    }
    const auto color=std::find_if(mapLighting.begin(),mapLighting.end(),[&](const auto& item){return item.name==key;});
    if(color==mapLighting.end()&&!viewDistance&&key!="vertexfogenable"&&key!="fogcolorvec"&&key!="fogstart"&&key!="fogend")return {};
    if(command.args.size()!=1)return {AiStartupCommandStatus::Unsupported,"Renderer setting requires its typed setter argument"};
    try{
        const auto& input=command.args.front();
        if(color!=mapLighting.end()){
            auto rgb=mapColorArgument(input);
            if(color->field==&StandardMeshLighting::globalAmbient)rgb=packedMapColor(rgb);
            lighting.*color->field=rgb;
            assignedLighting[size_t(color-mapLighting.begin())]=true;
        }else if(key=="vertexfogenable"){
            fog.enabled=fogEnableArgument.extract(input);assignedFogEnable=true;
        }else if(key=="fogcolorvec"){
            fog.color=packedMapColor(mapColorArgument(input));assignedFogColor=true;
        }else{
            std::istringstream stream(input);stream.imbue(std::locale::classic());float value;
            if(!readOriginalConsoleFloat(stream,value)||!std::isfinite(value))return {AiStartupCommandStatus::Unsupported,"Unestablished renderer scalar conversion"};
            const bool changesRange=viewDistance||(key=="fogstart"?(value<fog.viewDistance&&value<fog.end):value<fog.viewDistance);
            if(aiLevel&&changesRange)return {AiStartupCommandStatus::Unsupported,"Original AI view-distance notification requires its settings owner"};
            if(viewDistance){fog.setViewDistance(value);assignedViewDistance=assignedFogStart=assignedFogEnd=true;}
            else if(key=="fogstart")assignedFogStart=fog.setStart(value)||assignedFogStart;
            else assignedFogEnd=fog.setEnd(value)||assignedFogEnd;
        }
        return {AiStartupCommandStatus::Applied,{}};
    }catch(const std::runtime_error& error){return {AiStartupCommandStatus::Unsupported,error.what()};}
}
void LevelRenderSettings::applyTo(WorldFog& target,StandardMeshLighting& lights) const{
    if(assignedViewDistance)target.viewDistance=fog.viewDistance;
    if(assignedFogEnable)target.enabled=fog.enabled;
    if(assignedFogColor)target.color=fog.color;
    if(assignedFogStart)target.start=fog.start;
    if(assignedFogEnd)target.end=fog.end;
    for(size_t i=0;i<mapLighting.size();++i)if(assignedLighting[i])
        lights.*mapLighting[i].field=lighting.*mapLighting[i].field;
}
LevelRenderSettings LevelRenderSettings::load(Vfs& assets,const std::string& prefix) {
    LevelRenderSettings result;bool foundStart=false,foundEnd=false;
    AiStartupConsole console([&](const std::string& path)->std::optional<std::string>{
        const auto file=canonical(std::filesystem::path(path).lexically_normal().generic_string());
        if(assets.contains(file))return assets.text(file);return {};
    },[&](const AiStartupCommand& command){
        auto key=canonical(command.name);
        if((key=="sky.sunlightdirectionvec"||key=="sky.setsunlightdirectionvec")&&command.args.size()==1)
            result.lighting.sunDirection=vector(command.args.front());
        if(key=="weather.initweather")result.weatherCommands.clear();
        else if(key.rfind("wpart.",0)==0&&!command.args.empty())result.weatherCommands.push_back(command);
        if(key.rfind("water.",0)==0&&!command.args.empty()){
            if(key.rfind("water.set",0)==0)key.erase(6,3);
            result.waterScript+=key;
            for(const auto& arg:command.args){result.waterScript+=' ';result.waterScript+=arg;}
            result.waterScript+='\n';
        }else if(result.command(command).status==AiStartupCommandStatus::Applied){
            if(key=="renderer.fogstart"||key=="renderer.setfogstart")foundStart=true;
            if(key=="renderer.fogend"||key=="renderer.setfogend")foundEnd=true;
        }
        return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
    });
    console.readProperty=[&](const std::string& name){return assets.levelScriptMode.readProperty(name);};
    console.constant=originalAiStartupConstant;
    console.relativePaths=true;console.run({canonical(prefix)+"/init.con"});
    if(!result.assignedFogEnable&&foundStart&&foundEnd)result.fog.enabled=true;
    // RenderSetup negates/normalizes the sun, and MacApplyLightSettings
    // negates the directional light again when supplying GL_POSITION.
    const auto length=simd::length_squared(result.lighting.sunDirection);
    if(std::fabs(length-1.f)>=1.1920928955078125e-7f)
        result.lighting.sunDirection=std::fabs(length)<1.1920928955078125e-7f?simd::float3{0,0,0}:result.lighting.sunDirection/float(std::sqrt(double(length)));
    return result;
}
StandardMeshLighting StandardMeshLighting::load(Vfs& assets,const std::string& prefix) {
    return LevelRenderSettings::load(assets,prefix).lighting;
}
simd::float3 StandardMeshLighting::vertexColor(const MeshPart& part,simd::float3 normal,simd::float3 eye,simd::float3 light) const {
    auto unit=[](simd::float3 v){const auto n=simd::length(v);return n>0?v/n:simd::float3{0,0,0};};
    normal=unit(normal);light=unit(light);const float diffuseFactor=std::max(0.f,simd::dot(normal,light));
    auto color=globalAmbient+ambient+part.materialDiffuse*diffuse*diffuseFactor;
    if(part.lightingSpecular&&part.materialSpecularPower>0&&diffuseFactor>0){
        const auto half=unit(light-unit(eye));const float specularFactor=std::pow(std::max(0.f,simd::dot(normal,half)),part.materialSpecularPower);
        color+=part.materialSpecular*specular*specularFactor;}
    for(unsigned i=0;i<3;++i)color[i]=std::clamp(color[i],0.f,1.f);return color;
}
WaterAppearance WaterAppearance::load(const std::string& script) {
    auto c=commands(script);WaterAppearance w;
    // Single-layer and non-reflective surfaces commonly omit the second
    // scroll, normal and specular settings. Unset motion is stationary.
    auto prop=[&](const char* name){return c.find(std::string("water.")+name);};
    auto s=[&](const char* name){auto i=prop(name);return i==c.end()?0.f:scalar(i->second);};
    auto v=[&](const char* name){auto i=prop(name);return i==c.end()?V3{0,0,0}:vector(i->second);};
    auto d=[&](const char* name){auto i=prop(name);return i==c.end()?V2{0,0}:direction(i->second);};
    auto texture=[&](const char* name){
        auto i=prop(name);if(i==c.end()||i->second.empty())return std::string{};
        auto path=canonical(i->second);
        return std::filesystem::path(path).has_extension()?path:path+".dds";
    };
    w.layer1=texture("texlayer1");w.layer2=texture("texlayer2");w.normalMap=texture("normalmap");
    if(w.layer2.empty())w.layer2=w.layer1;
    w.shallow=c.count("water.shallowcolor")?v("shallowcolor"):simd::float3{1,1,1};
    w.deep=c.count("water.deepcolor")?v("deepcolor"):simd::float3{.3f,.3f,.3f};w.specular=v("specularcolor");
    const auto light=c.count("water.lightdirection")?c.at("water.lightdirection"):"0/1/0";
    w.light=light.find('/')==light.npos?vector(light):originalConsoleVector3(light);
    if(simd_length_squared(w.light)==0)w.light={0,1,0};
    w.direction1=d("scrolldirection1");w.direction2=d("scrolldirection2");w.normalDirection=d("scrolldirectionnormalmap");
    w.tile1=s("tilelayer1");w.tile2=s("tilelayer2");w.normalTile=s("tilenormalmap");w.scroll1=s("scrolllayer1");w.scroll2=s("scrolllayer2");w.normalScroll=s("scrollnormalmap");
    // WaterPatch constructor 0x2f0d50 and its vertex reader 0x2f2e04.
    w.alphaDepth=c.count("water.wateralphadepth")?s("wateralphadepth"):1.7f;
    w.colorDepth=c.count("water.watercolordepth")?s("watercolordepth"):5.f;
    w.shallowAlpha=c.count("water.watershallowalpha")?s("watershallowalpha"):0.f;w.streak=s("specularstreakfactor");w.specularEnabled=s("specularenable")!=0;
    demand(w.colorDepth>=0,"Invalid water color depth");return w;
}
void WaterAppearance::resolveTextures(Vfs& assets,const std::string& levelPrefix) {
    // PatchShaderBuilder setters 0x2ee4bc / 0x2ee730 / 0x2ee9a0 dispatch
    // through TextureManager virtual +0x0c, not a direct file lookup.
    const LevelTexturePaths paths(assets,levelPrefix);
    for(auto* path:{&layer1,&layer2,&normalMap})*path=paths.resolveWithFallback(assets,*path);
}
simd::float4 WaterAppearance::vertexColor(float water,float ground) const {
    demand(std::isfinite(water)&&std::isfinite(ground),"Invalid water surface height");
    // WaterPatch::fillColorVertexBlock 0x2f2df8..0x2f2f18.
    // The above-ground branch uses shallowAlpha; exact equality uses depth 0.
    auto rgb=shallow;float alpha;
    // The setter stores fctiwz(alpha * 255) as a signed word (0x2d98a8).
    // The dry vertex loads only its low byte (0x2f2e04..0x2f2e0c).
    if(water<ground)alpha=float(uint8_t(originalPpcFctiwz(shallowAlpha*255.f)));
    else {float depth=water-ground;
        // 2f2e14..38: positive/zero is capped at 255; at equality, PPC's
        // invalid float-to-word result for 0/0 contributes a zero low byte.
        alpha=alphaDepth==0?(depth>0?255.f:0.f):std::min((depth/alphaDepth)*255.0f,255.0f);
        const float blend=colorDepth==0?(depth>0?1.f:0.f):std::min(depth/colorDepth,1.f);rgb=shallow+(deep-shallow)*blend;}
    for(unsigned i=0;i<3;++i)rgb[i]=float(uint8_t(std::clamp(rgb[i]*255.0f,0.0f,255.0f)))/255.0f;
    return {rgb.x,rgb.y,rgb.z,float(uint8_t(originalPpcFctiwz(alpha)))/255.0f};
}
std::array<Image,6> WaterAppearance::halfVectorCube() const {
    // setLightDirection / setSpecularStreakFactor 0x2edf98 / 0x2ee050;
    // calcCubeMap type 1: 0x246a9c..0x246bc4, 0x246f00..0x246f38.
    auto normalize=[](simd::float3 v) {
        float n=std::fma(v.x,v.x,v.y*v.y);n=std::fma(v.z,v.z,n);
        constexpr float epsilon=1.1920928955078125e-7f;
        if(std::fabs(n-1)<epsilon)return v;
        if(std::fabs(n)<epsilon)return simd::float3{0,0,0};
        return v*(1.0f/float(std::sqrt(double(n))));
    };
    demand(std::isfinite(streak)&&streak>=0,"Invalid water specular streak");
    for(unsigned i=0;i<3;++i)demand(std::isfinite(light[i]),"Invalid water light");
    auto sun=normalize(simd::float3{light.x,light.y*streak,light.z});
    std::array<Image,6> faces;
    for(unsigned face=0;face<6;++face) {
        auto& image=faces[face];image.width=image.height=64;image.rgba.resize(64*64*4);
        for(unsigned y=0;y<64;++y)for(unsigned x=0;x<64;++x) {
            float u=std::fma(2.0f,float(x)/63.0f,-1.0f),v=std::fma(2.0f,float(y)/63.0f,-1.0f);
            const simd::float3 directions[]={{1,-v,-u},{-1,-v,u},{u,1,v},{u,-1,-v},{u,-v,1},{-u,-v,-1}};
            auto half=normalize(normalize(directions[face])+sun);
            size_t p=(y*64+x)*4;
            for(unsigned c=0;c<3;++c)image.rgba[p+c]=uint8_t(std::fma(127.0f,half[c],128.0f));
            image.rgba[p+3]=255;
        }
    }
    return faces;
}
simd::float3 WaterAppearance::specularColor() const {
    auto color=specular;
    for(unsigned i=0;i<3;++i){demand(std::isfinite(color[i])&&color[i]>=0&&color[i]<=1,"Invalid water specular color");color[i]=float(uint8_t(color[i]*255.0f))/255.0f;}
    return color;
}
float WaterAppearance::normalMipBias(float camera,float water) {
    demand(std::isfinite(camera)&&std::isfinite(water),"Invalid water view height");
    // 0x2ef1c4 and 0x2ed918: camera-water distance, NOT streak factor.
    return std::min(std::fma(.3f,std::fabs(camera-water),-5.0f),0.0f);
}
namespace {
std::string skyGeometry(Vfs& assets,const std::string& prefix,const std::string& file){
    auto path=resolveGeometryFile(assets,prefix,file);
    path=std::filesystem::path(path).lexically_normal().generic_string();
    if(assets.contains(path))return path;
    // A copied level can retain the donor prefix. Require the exact mesh
    // and its material under the active map before using a local copy.
    if(path.rfind("bf1942/levels/",0)==0){
        const auto pos=path.find("/standardmesh/",14);
        if(pos!=std::string::npos){
            const auto local=prefix+path.substr(pos);
            if(assets.contains(local)&&assets.contains(local.substr(0,local.size()-3)+".rs")){
                std::clog<<"Local sky geometry "<<path<<" -> "<<local<<"\n";
                return local;
            }
        }
    }
    return path;
}
Mesh skyMesh(Vfs& assets,const LevelTexturePaths& levelTextures,const std::string& path,
             const std::string& overrideTexture={}){
    auto mesh=decodeStandardMesh(assets.read(path));
    auto rs=assets.text(path.substr(0,path.size()-3)+".rs");
    // Sky and cloud meshes use the same material flags as other standard
    // meshes. Leave absent faces transparent instead of painting a fallback.
    applyStandardMeshMaterialScript(mesh,assets,levelTextures,rs,false);
    for(auto& part:mesh.parts){
        if(!overrideTexture.empty())part.texture=overrideTexture;
        if(part.texture.empty()||!assets.contains(part.texture))part.indices.clear();
    }
    return mesh;
}
}
SkyAppearance SkyAppearance::load(Vfs& assets,const std::string& prefix) {
    SkyAppearance out;
    const LevelTexturePaths levelTextures(assets,prefix);
    // Keep each named geometry separate. initSky and addCloud instantiate
    // the template in effect at that command, not the last file in the CON.
    struct Definition {std::string type,file;};
    std::map<std::string,Definition> definitions;
    std::string active;
    std::vector<Cloud> pending;
    float height=0,spacing=0;
    auto snapshot=[&](const std::string& name){
        auto it=definitions.find(name);
        return it!=definitions.end()&&it->second.type=="standardmesh"?it->second.file:std::string{};
    };
    AiStartupConsole script([&](const std::string& file)->std::optional<std::string>{
        const auto path=canonical(std::filesystem::path(file).lexically_normal().generic_string());
        if(!assets.contains(path))return {};
        return assets.text(path);
    },[&](const AiStartupCommand& command){
        const auto key=canonical(command.name);const auto& a=command.args;
        auto number=[&](size_t n=0){return originalConsoleScalar(a.at(n),key.c_str());};
        if(key=="geometrytemplate.create"&&a.size()==2){
            active=canonical(a[1]);definitions[active]={canonical(a[0]),{}};
        }else if(key=="geometrytemplate.active"&&a.size()==1)active=canonical(a[0]);
        else if(key=="geometrytemplate.file"&&a.size()==1&&!active.empty())definitions[active].file=a[0];
        else if(key=="sky.initsky")out.meshPath=snapshot("skybox");
        else if(key=="sky.setrotangle"&&a.size()==1)out.rotationDegrees=number();
        else if(key=="sky.changeofsskyheight"&&a.size()==1)out.heightOffset=number();
        else if(key=="sky.setcloudfog"&&a.size()==1)out.cloudFog=number()!=0;
        else if(key=="sky.addcloud"){
            auto& layer=pending.emplace_back();
            layer.meshPath=snapshot("cloud");
            layer.height=height-float(pending.size()-1)*spacing;
        }else if(key=="sky.removeall")pending.clear();
        else if((key=="sky.changeofscloudheight"||key=="sky.changeofsclouddist")&&a.size()==1){
            // 0x5bd8c0 recomputes the existing layer positions in creation order.
            if(key=="sky.changeofscloudheight")height=number();else spacing=number();
            for(size_t i=0;i<pending.size();++i)pending[i].height=height-float(i)*spacing;
        }else if(!pending.empty()&&key.rfind("cloud.",0)==0){
            auto& layer=pending.back();
            if(key=="cloud.setname"&&a.size()==1)layer.name=a[0];
            if(key=="cloud.setheight"&&a.size()==1)layer.height=number();
            if(key=="cloud.settexscale"&&a.size()==1)layer.scale=number();
            if(key=="cloud.setspeed"&&a.size()==2)layer.speed={number(),number(1)};
            if(key=="cloud.settexpos"&&a.size()==2)layer.offset={number(),number(1)};
            if(key=="cloud.settexture"&&a.size()==1)layer.texture=canonical(a[0]);
            if(key=="cloud.setdstblend"&&a.size()==1)layer.additive=canonical(a[0])=="bmone";
        }
        return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
    });
    script.relativePaths=true;script.constant=originalAiStartupConstant;
    script.readProperty=[&](const std::string& name){return assets.levelScriptMode.readProperty(name);};
    script.projectCommand=[](const std::string& key){
        return key.rfind("geometrytemplate.",0)==0||key.rfind("cloud.",0)==0||key.rfind("sky.",0)==0;
    };
    script.run({canonical(prefix)+"/init/skyandsun.con"});
    for(const auto& d:script.diagnostics)std::clog<<d.source.file<<":"<<d.source.line<<" "<<d.message<<"\n";
    if(out.meshPath.empty())out.meshPath=snapshot("skybox");
    // Some maps provide the backdrop as scenery or use the fog clear
    // colour. An unbound SkyBox should not suppress separately bound clouds.
    if(!out.meshPath.empty()){
        out.meshPath=skyGeometry(assets,prefix,out.meshPath);
        out.mesh=skyMesh(assets,levelTextures,out.meshPath);
    }
    for(auto& layer:pending){
        // An unbound Cloud template contributes no mesh. In particular,
        // do not duplicate clouds already placed as map objects.
        if(layer.meshPath.empty())continue;
        try{
            layer.meshPath=skyGeometry(assets,prefix,layer.meshPath);
            if(!layer.texture.empty()){
                auto file=layer.texture;
                if(file.find('/')==std::string::npos)file="texture/"+file;
                layer.texture=levelTextures.resolve(assets,file);
                if(layer.texture.empty()||!assets.contains(layer.texture)){
                    std::clog<<prefix<<": missing cloud texture "<<file<<", using mesh material\n";
                    layer.texture.clear();
                }
            }
            layer.mesh=skyMesh(assets,levelTextures,layer.meshPath,layer.texture);
            if(std::none_of(layer.mesh.parts.begin(),layer.mesh.parts.end(),[](const auto& p){return !p.indices.empty();}))
                throw std::runtime_error("No drawable cloud surfaces");
            out.clouds.push_back(std::move(layer));
        }catch(const std::exception& e){
            std::clog<<prefix<<": cloud "<<layer.name<<" "<<layer.meshPath<<": "<<e.what()<<"\n";
        }
    }
    return out;
}
void WaterScroll::advance(float dt,const WaterAppearance& w) {
    demand(std::isfinite(dt)&&dt>=0,"Invalid water animation time");
    // PatchShaderBuilder 0x2ef1e4..0x2ef224, 0x2ef464..0x2ef478:
    // cumulative single-precision fused updates, on the render clock.
    layer1=std::fma(dt,w.scroll1,layer1);layer2=std::fma(dt,w.scroll2,layer2);normal=std::fma(dt,w.normalScroll,normal);
}
simd::float4 WaterScroll::offsets(const WaterAppearance& w) const {
    auto wrap=[](float x){return x>=1||x<=-1?x-std::trunc(x):x;};
    return {wrap(layer1*w.direction1.x),wrap(layer1*w.direction1.y),wrap(layer2*w.direction2.x),wrap(layer2*w.direction2.y)};
}
simd::float2 WaterScroll::normalOffset(const WaterAppearance& w) const {
    auto wrap=[](float x){return x>=1||x<=-1?x-std::trunc(x):x;};
    return {wrap(normal*w.normalDirection.x),wrap(normal*w.normalDirection.y)};
}
void WorldFog::setViewDistance(float distance) {
    demand(std::isfinite(distance)&&distance>0,"Invalid original view distance");
    viewDistance=distance;start=.25f*distance;end=distance;
    // RenderSetup::setViewDistance0x5ca8f0..0x5ca928.
    if(start>50.f){start-=50.f;end-=50.f;}
}
WorldFog WorldFog::load(const std::string& script) {
    WorldFog fog;bool foundEnable=false,foundStart=false,foundEnd=false;
    // Preserve execution order: a later view-distance command replaces a
    // previous explicit start/end, just like the original setters.
    std::istringstream lines(script);std::string line;bool block=false;
    while(std::getline(lines,line)) {
        std::istringstream tokens(line);std::string key,args;tokens>>key;key=canonical(key);
        if(key=="beginrem"){block=true;continue;}if(key=="endrem"){block=false;continue;}
        if(block||key.empty()||key=="rem")continue;
        std::getline(tokens,args);auto first=args.find_first_not_of(" \t");if(first==args.npos)continue;
        args=args.substr(first);while(!args.empty()&&std::isspace(static_cast<unsigned char>(args.back())))args.pop_back();
        if(key=="game.setviewdistance"||key=="game.viewdistance")fog.setViewDistance(scalar(args));
        else if(key=="renderer.vertexfogenable"||key=="renderer.setvertexfogenable"){fog.enabled=scalar(args)!=0;foundEnable=true;}
        // ConsoleObjects::getConsoleObject (0x39169c) also accepts set<Property>.
        else if(key=="renderer.fogcolorvec"||key=="renderer.setfogcolorvec") {
            fog.color=packedMapColor(mapColorArgument(args));
        }else if(key=="renderer.fogstart"||key=="renderer.setfogstart") {fog.setStart(scalar(args));foundStart=true;}
        else if(key=="renderer.fogend"||key=="renderer.setfogend") {fog.setEnd(scalar(args));foundEnd=true;}
    }
    if(!foundEnable&&foundStart&&foundEnd)fog.enabled=true;
    demand(fog.end>fog.start,"Unsupported original fog range");return fog;
}
float WorldFog::visibility(float depth) const {
    demand(std::isfinite(depth)&&end>start,"Invalid fog depth/range");
    return enabled?std::clamp((end-std::fabs(depth))/(end-start),0.f,1.f):1.f;
}
simd::float3 WorldFog::waterColor(bool specularEnabled) const {
    // 0x2eecf0 selects method 0; 0x2eed94 loads the literal 0.5.
    // PPC fmuls divides normalized RGB before multiplication by 255,
    // then fctiwz/stb packs each byte. Both water passes inherit it.
    auto out=color;
    for(unsigned i=0;i<3;++i) {
        demand(std::isfinite(out[i])&&out[i]>=0&&out[i]<=1,"Invalid water fog color");
        if(specularEnabled)out[i]*=.5f;
        out[i]=float(uint8_t(out[i]*255.f))/255.f;
    }
    return out;
}
bool WaterSurface::hasVisibleCells(const Terrain& terrain){
    if(terrain.waterLevel==0)return false;
    const float count=terrain.worldSize*(1.f/256.f);
    demand(count>=1&&count<=256&&count==std::floor(count),"Unsupported original water grid");
    // Same samples as the original cell visibility test below. All-periodic
    // cells above the water plane never submit a draw or consume textures.
    for(unsigned z=0;z<unsigned(count);++z)for(unsigned x=0;x<unsigned(count);++x)
        for(unsigned vz=0;vz<=16;++vz)for(unsigned vx=0;vx<=16;++vx)
            if(terrain.facetedCollisionSurfaceAt(128.f+float(x*256+vx*16),128.f+float(z*256+vz*16)).height<=terrain.waterLevel)return true;
    return false;
}
WaterSurface WaterSurface::load(const Terrain& terrain,const WaterAppearance& appearance,bool shorelineDetail) {
    WaterSurface out;
    float count=terrain.worldSize*(1.f/256.f);
    demand(std::isfinite(count)&&count>=1&&count<=256&&count==std::floor(count),"Unsupported original water grid");
    out.side_=unsigned(count);demand(!(out.side_&(out.side_-1)),"Water grid must be a power of two");
    out.level_=terrain.waterLevel;out.cells.resize(size_t(out.side_)*out.side_);
    if(out.level_==0)return out; // PatchTerrain::drawWater original gate.
    // Each detailed cell searches a shared halo. Adjacent and wrapped cells
    // therefore agree on the distance to land, even across the map seam.
    constexpr int fine=64, halo=8, sampleSide=fine+1+2*halo;
    struct Offset {int index;float distance;};
    std::vector<Offset> search;
    if(shorelineDetail){
        for(int dz=-halo;dz<=halo;++dz)for(int dx=-halo;dx<=halo;++dx){
            const float meters=4.f*std::hypot(float(dx),float(dz));
            if(meters<=32)search.push_back({dx+dz*sampleSide,meters});
        }
        std::sort(search.begin(),search.end(),[](auto a,auto b){return a.distance<b.distance;});
    }
    for(unsigned z=0;z<out.side_;++z)for(unsigned x=0;x<out.side_;++x) {
        auto& cell=out.cells[size_t(z)*out.side_+x];
        const float originX=128.f+float(x*256),originZ=128.f+float(z*256);
        auto groundAt=[&](float dx,float dz){return terrain.facetedCollisionSurfaceAt(originX+dx,originZ+dz).height;};
        std::vector<float> heights;
        if(shorelineDetail){
            heights.resize(sampleSide*sampleSide);
            bool wet=false,dry=false;
            for(int j=0;j<sampleSide;++j)for(int i=0;i<sampleSide;++i){
                const auto h=groundAt((i-halo)*4.f,(j-halo)*4.f);
                heights[j*sampleSide+i]=h;
                if(h>out.level_)dry=true;
                else if(i>=halo&&i<=fine+halo&&j>=halo&&j<=fine+halo)wet=true;
            }
            if(!wet)continue;
            if(dry)cell.divisions=fine;
        }
        const auto n=cell.divisions;cell.vertices.reserve((n+1)*(n+1));
        for(unsigned vz=0;vz<=n;++vz)for(unsigned vx=0;vx<=n;++vx){
            const float localX=float(vx)*(256.f/n),localZ=float(vz)*(256.f/n);
            const auto index=(vz*(fine/n)+halo)*sampleSide+vx*(fine/n)+halo;
            const float ground=heights.empty()?groundAt(localX,localZ):heights[index];
            float shore=32;
            if(n==fine)for(const auto& offset:search)if(heights[int(index)+offset.index]>out.level_){
                shore=offset.distance;break;
            }
            cell.visible|=ground<=out.level_;
            cell.vertices.push_back({{localX,0,localZ},appearance.vertexColor(out.level_,ground),
                {localX/16,localZ/16},shore,out.level_-ground});
        }
    }
    return out;
}
float WaterSurface::visibleRadius(float fov,float aspect,float farPlane) {
    demand(std::isfinite(fov)&&fov>0&&fov<3.14f&&std::isfinite(aspect)&&aspect>0&&std::isfinite(farPlane)&&farPlane>0,"Invalid water view range");
    // The native Metal projection scales the far rectangle's width by the
    // viewport aspect. Scaling the angle instead creates a tangent pole at
    // valid widescreen settings (e.g. 90 degrees vertical on a 2:1 display).
    const float y=float(std::tan(double(fov)*.5));
    const float x=y*aspect;
    float square=std::fma(y,y,x*x);square=std::fma(1.f,1.f,square);
    float diagonal=float(std::sqrt(double(square)));
    return std::max(farPlane,200.f)*diagonal;
}
std::vector<WaterSurfaceInstance> WaterSurface::instances(simd::float3 eye,float fov,float aspect,float farPlane) const {
    demand(side_>0&&std::isfinite(eye.x)&&std::isfinite(eye.z),"Invalid water instance query");
    std::vector<WaterSurfaceInstance> result;if(level_==0)return result;
    float radius=visibleRadius(fov,aspect,farPlane);
    auto index=[](float v){double n=std::floor(double(v*(1.f/256.f)));demand(n>=-1000000&&n<=1000000,"Water camera range unsupported");return int(n);};
    int minX=index(eye.x-radius),maxX=index(eye.x+radius),minZ=index(eye.z-radius),maxZ=index(eye.z+radius);
    demand(int64_t(maxX-minX+1)*(maxZ-minZ+1)<=65536,"Water instance range too large");
    for(int z=minZ;z<=maxZ;++z)for(int x=minX;x<=maxX;++x) {
        size_t source=(unsigned(x)&(side_-1))+(unsigned(z)&(side_-1))*side_;
        if(cells[source].visible)result.push_back({source,{256.f*(float(x)+.5f),level_,256.f*(float(z)+.5f)}});
    }
    return result;
}
}
