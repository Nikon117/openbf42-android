// SPDX-License-Identifier: GPL-3.0-or-later
#include "render.hpp"
#include "camera.hpp"
#include "collision_transform.hpp"
#include <algorithm>
#include <cstring>
#include <array>
#include <stdexcept>

namespace mobile {
namespace {
// Four adjacent RGBA32F texels hold one matrix. Each instance begins with
// its root, followed by the original, fully evaluated bone transforms.
constexpr int rowMatrices=64,rows=1024,chunk=64;
const char* actorVS=R"(#version 300 es
precision highp float;
precision highp int;
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUv;
layout(location=3) in vec2 aJoint;
layout(location=4) in vec4 aLocal0;
layout(location=5) in vec4 aLocal1;
uniform highp sampler2D uBones;
uniform int uBase[64];
uniform mat4 uView,uProj;
uniform vec3 uSun;
uniform vec2 uFog;
uniform vec3 uMaterial;
out highp vec2 uv;
out mediump float light,visibility;
out highp vec3 lightUV;
mat4 readMatrix(int n){
    ivec2 p=ivec2((n&63)*4,n>>6);
    return mat4(texelFetch(uBones,p,0),texelFetch(uBones,p+ivec2(1,0),0),
                texelFetch(uBones,p+ivec2(2,0),0),texelFetch(uBones,p+ivec2(3,0),0));
}
void main(){
    lightUV=vec3(0.);
    int base=uBase[gl_InstanceID];
    mat4 root=readMatrix(base);
    vec3 vertex=aPos;
    if(aJoint.x>=0.){
        vec3 p=(readMatrix(base+1+int(aJoint.x))*vec4(aLocal0.xyz,1.)).xyz;
        if(aJoint.y>=0.){
            vec3 q=(readMatrix(base+1+int(aJoint.y))*vec4(aLocal1.xyz,1.)).xyz;
            p=q*aLocal1.w+p*aLocal0.w;
        }
        vertex=p;
    }
    vec4 pos=uView*(root*vec4(vertex,1.));
    gl_Position=uProj*pos;
    gl_Position.z=gl_Position.z*2.-gl_Position.w;
    visibility=(uFog.y-pos.z)/(uFog.y-uFog.x);
    vec3 n=mat3(root)*aNormal;
    float cosine=dot(n,uSun)*inversesqrt(max(.0001,dot(n,n)));
    light=mix(1.,.67+.42*max(0.,cosine),uMaterial.x);
    uv=aUv;
}
)";
const char* sceneryVS=R"(#version 300 es
precision highp float;
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUv;
layout(location=3) in vec2 aOffset;
uniform mat4 uModel[48],uView,uProj;
uniform vec4 uLightRect[48];
out highp vec3 lightUV;
uniform vec3 uRight,uUp,uSun;
uniform vec2 uFog;
uniform vec3 uMaterial;
out highp vec2 uv;
out mediump float light,visibility;
void main(){
    mat4 model=uModel[gl_InstanceID];
    vec4 point=model*vec4(aPos,1.);
    vec4 rect=uLightRect[gl_InstanceID];
    if(uMaterial.z<0.)lightUV=vec3(rect.xy+aOffset*rect.zw,rect.w);
    else{
        lightUV=vec3(0.);
        point.xyz+=aOffset.x*uRight+aOffset.y*uUp;
    }
    vec4 p=uView*point;
    gl_Position=uProj*p;
    gl_Position.z=gl_Position.z*2.-gl_Position.w;
    visibility=(uFog.y-p.z)/(uFog.y-uFog.x);
    vec3 n=mat3(model)*aNormal;
    float cosine=dot(n,uSun)*inversesqrt(max(.0001,dot(n,n)));
    light=mix(1.,.67+.42*max(0.,cosine),uMaterial.x);
    uv=aUv;
}
)";
const char* actorFS=R"(#version 300 es
precision highp float;
uniform sampler2D uDiffuse,uObjectLightmaps;
in highp vec3 lightUV;
uniform vec3 uFogColor,uMaterial;
in highp vec2 uv;
in mediump float light,visibility;
layout(location=0) out vec4 color;
void main(){
    vec4 c=texture(uDiffuse,uv);
    if(c.a<=uMaterial.y)discard;
    if(lightUV.z>0.)c.rgb*=texture(uObjectLightmaps,lightUV.xy).rgb*2.;
    else c.rgb*=light;
    color=vec4(mix(uFogColor,c.rgb,clamp(visibility,0.,1.)),uMaterial.z>0.?c.a:1.);
}
)";
GLuint batchProgram(const char* vertex){
    auto id=glCreateProgram();
    for(GLenum stage:{GL_VERTEX_SHADER,GL_FRAGMENT_SHADER}){
        auto sh=glCreateShader(stage);
        auto source=stage==GL_VERTEX_SHADER?vertex:actorFS;
        glShaderSource(sh,1,&source,nullptr);glCompileShader(sh);
        GLint ok=0;glGetShaderiv(sh,GL_COMPILE_STATUS,&ok);
        if(!ok){
            char error[512]{};glGetShaderInfoLog(sh,sizeof(error),nullptr,error);
            LOGI("Instancing shader unavailable: %s",error);
            glDeleteShader(sh);glDeleteProgram(id);return 0;
        }
        glAttachShader(id,sh);glDeleteShader(sh);
    }
    glLinkProgram(id);
    GLint ok=0;glGetProgramiv(id,GL_LINK_STATUS,&ok);
    if(!ok){
        char error[512]{};glGetProgramInfoLog(id,sizeof(error),nullptr,error);
        LOGI("Instancing link failed: %s",error);glDeleteProgram(id);return 0;
    }
    return id;
}
}
void Renderer::openActors(){
    auto lightingUniforms=[&](GLuint id){
        auto uniform=[&](const char* s){return glGetUniformLocation(id,s);};
        glUseProgram(id);
        glUniform1i(uniform("uDiffuse"),0);
        glUniform1i(uniform("uObjectLightmaps"),3);
        const auto sun=simd_normalize(lighting.sunDirection);
        glUniform3f(uniform("uSun"),sun.x,sun.y,sun.z);
        glUniform3f(uniform("uFogColor"),fog.color.x,fog.color.y,fog.color.z);
    };
    sceneProgram=batchProgram(sceneryVS);
    if(sceneProgram){
        lightingUniforms(sceneProgram);
        sceneFog=glGetUniformLocation(sceneProgram,"uFog");
        sceneModels=glGetUniformLocation(sceneProgram,"uModel[0]");
        sceneRects=glGetUniformLocation(sceneProgram,"uLightRect[0]");
        sceneView=glGetUniformLocation(sceneProgram,"uView");
        sceneProj=glGetUniformLocation(sceneProgram,"uProj");
        sceneRight=glGetUniformLocation(sceneProgram,"uRight");
        sceneUp=glGetUniformLocation(sceneProgram,"uUp");
        sceneMode=glGetUniformLocation(sceneProgram,"uMaterial");
        glUseProgram(program);
    }
    auto id=batchProgram(actorVS);
    if(!id)return;
    glGenTextures(1,&boneTexture);glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D,boneTexture);
    glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA32F,rowMatrices*4,rows);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glActiveTexture(GL_TEXTURE0);
    if(glGetError()!=GL_NO_ERROR){
        glDeleteTextures(1,&boneTexture);glDeleteProgram(id);boneTexture=0;
        LOGI("Using CPU skinning: no matrix texture");return;
    }
    // The hands use a different lens, after the world pass. Do not
    // overwrite a palette the driver can still be reading for the crowd.
    glActiveTexture(GL_TEXTURE2);
    glGenTextures(1,&handTexture);
    glBindTexture(GL_TEXTURE_2D,handTexture);
    glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA32F,rowMatrices*4,16);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    if(glGetError()!=GL_NO_ERROR){glDeleteTextures(1,&handTexture);handTexture=0;}
    glActiveTexture(GL_TEXTURE0);
    auto uniform=[&](const char* s){return glGetUniformLocation(id,s);};
    lightingUniforms(id);
    actorFog=uniform("uFog");
    glUniform1i(uniform("uBones"),2);
    actorView=uniform("uView");actorProjection=uniform("uProj");
    actorMode=uniform("uMaterial");actorBase=uniform("uBase[0]");
    glUseProgram(program);
    actorProgram=id;LOGI("GPU skinning and instanced actor rendering enabled");
}
void Renderer::drawSceneGroups(float aspect,float fov){
    glUseProgram(sceneProgram);
    glUniform2f(sceneFog,frameFog.x,frameFog.y);
    auto v=originalRigidInverse(camera),p=projectionMatrix(aspect,fov,sceneNear,far+120);
    glUniformMatrix4fv(sceneView,1,GL_FALSE,reinterpret_cast<const float*>(&v));
    glUniformMatrix4fv(sceneProj,1,GL_FALSE,reinterpret_cast<const float*>(&p));
    auto right=camera.columns[0],up=camera.columns[1];
    glUniform3f(sceneRight,right.x,right.y,right.z);
    glUniform3f(sceneUp,up.x,up.y,up.z);
    for(auto& group:repeated){
        auto& poses=group.poses;
        if(poses.empty())continue;
        for(auto& part:group.mesh->parts){
            if(part.transparent||part.textureFade||part.indices.empty()||part.vertices.empty())continue;
            auto [it,added]=cached.try_emplace(&part);
            if(added)it->second=upload(part,false);
            auto& b=it->second;
            raster(!b.twoSided,false,false);
            glUniform3f(sceneMode,b.lit?1.f:0.f,b.cutoff,b.uv2?-1.f:0.f);
            if(lastTex!=b.tex)bindMaterialTexture(b.tex);
            glBindBuffer(GL_ARRAY_BUFFER,b.v);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,b.i);
            glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,40,nullptr);
            glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,40,(void*)12);
            glVertexAttribPointer(2,2,GL_FLOAT,GL_FALSE,40,(void*)24);
            glVertexAttribPointer(3,2,GL_FLOAT,GL_FALSE,40,(void*)32);
            for(size_t first=0;first<poses.size();first+=48){
                auto count=GLsizei(std::min<size_t>(48,poses.size()-first));
                glUniformMatrix4fv(sceneModels,count,GL_FALSE,reinterpret_cast<const float*>(&poses[first]));
                if(b.uv2)glUniform4fv(sceneRects,count,group.lightRects[first].data());
                glDrawElementsInstanced(GL_TRIANGLES,b.count,GL_UNSIGNED_SHORT,nullptr,count);
                ++sceneCalls;sceneInstances+=count;
            }
        }
        poses.clear();group.lightRects.clear();
    }
    glUseProgram(program);lastV=lastI=0;uniformsValid=false;
}
bool Renderer::queueActor(const Mesh& mesh,M4 pose,V3 scale,const SkinnedMesh* skin,const SkeletalPose* skeleton,const void* binding){
    if(!actorProgram||!instancing)return false;
    if(mesh.parts.empty())return true;
    const size_t count=1+(skeleton?skeleton->world.size():0);
    for(int i=0;i<3;i++)pose.columns[i]*=scale[i];
    auto base=GLint(bonePalette.size());
    // Parts of a single character share a per-frame pose. Their bindings
    // point to the same GPU matrices as long as their root is identical.
    if(extraGpu&&skeleton&&lastSkeleton==skeleton&&lastSkeletonBase>=0&&
       !std::memcmp(&pose,&bonePalette[lastSkeletonBase],sizeof(M4))){
        base=lastSkeletonBase;savedMatrices+=count;
    }else{
        if(bonePalette.size()+count>rowMatrices*(handPass?16:rows))return false;
        bonePalette.push_back(pose);
        if(skeleton){
            bonePalette.insert(bonePalette.end(),skeleton->world.begin(),skeleton->world.end());
            lastSkeleton=skeleton;lastSkeletonBase=base;
        }
    }
    // The binding shared by copies of a rig and all rigid kits outlive
    // this renderer. A mobile actor instance is never used as a cache key.
    const void* identity=binding?binding:skin?static_cast<const void*>(&skin->skinData()):static_cast<const void*>(&mesh);
    for(size_t p=0;p<mesh.parts.size();++p){
        auto& part=mesh.parts[p];if(part.indices.empty()||part.vertices.empty())continue;
        auto [it,fresh]=instanceIndex.try_emplace(std::make_pair(identity,p),instanceBatches.size());
        if(fresh){
            auto& group=instanceBatches.emplace_back();
            auto& b=group.batch;
            group.skinned=skin!=nullptr;
            if(!skin)b=upload(part,false);
            else{
                b.tex=texture(part.texture);b.lit=part.lighting;b.blend=part.transparent;
                b.cutoff=part.alphaTest?part.alphaTestRef:-1;
                stream.clear();stream.reserve(part.vertices.size()*18);
                for(size_t n=0;n<part.vertices.size();n++){
                    auto& v=part.vertices[n];auto x=v.position,y=v.normal;
                    std::array<float,18> data={x.x,x.y,x.z,y.x,y.y,y.z,v.uv.x,v.uv.y,-1,-1};
                    int index=skin->vertexMatches().at(p).at(n);
                    if(index>=0){
                        const auto& weights=skin->skinData().vertices.at(index).influences;
                        demand(weights.size()<=2,"Actor skin exceeds the decoded influence count");
                        for(size_t w=0;w<weights.size();w++){
                            auto& info=weights[w];data[8+w]=float(info.bone);
                            for(int a=0;a<3;a++)data[10+4*w+a]=info.local[a];
                            data[13+4*w]=info.weight;
                        }
                    }
                    stream.insert(stream.end(),data.begin(),data.end());
                }
                indices.clear();indices.reserve(part.indices.size());
                for(auto index:part.indices){
                    demand(index<part.vertices.size()&&index<=65535,"Invalid actor index");
                    indices.push_back(uint16_t(index));
                }
                b.count=GLsizei(indices.size());
                glGenBuffers(1,&b.v);glGenBuffers(1,&b.i);
                glBindBuffer(GL_ARRAY_BUFFER,b.v);
                glBufferData(GL_ARRAY_BUFFER,stream.size()*sizeof(float),stream.data(),GL_STATIC_DRAW);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,b.i);
                glBufferData(GL_ELEMENT_ARRAY_BUFFER,indices.size()*sizeof(uint16_t),indices.data(),GL_STATIC_DRAW);
                lastV=lastI=0;
            }
        }
        auto& group=instanceBatches[it->second];
        if(group.batch.blend||handPass)alphaOrder.emplace_back(it->second,base);
        else{
            if(group.roots.empty())opaqueOrder.push_back(it->second);
            group.roots.push_back(base);
        }
    }
    return true;
}
void Renderer::drawActors(float aspect,float fov){
    if(bonePalette.empty())return;
    static_assert(sizeof(M4)==16*sizeof(float));
    auto height=(bonePalette.size()+rowMatrices-1)/rowMatrices;
    bonePalette.resize(height*rowMatrices);
    glUseProgram(actorProgram);glUniform2f(actorFog,frameFog.x,frameFog.y);
    glActiveTexture(GL_TEXTURE2);glBindTexture(GL_TEXTURE_2D,handPass?handTexture:boneTexture);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,4*rowMatrices,GLsizei(height),GL_RGBA,GL_FLOAT,bonePalette.data());
    glActiveTexture(GL_TEXTURE0);
    auto v=originalRigidInverse(camera);auto p=projectionMatrix(aspect,fov,sceneNear,far+120);
    glUniformMatrix4fv(actorView,1,GL_FALSE,reinterpret_cast<const float*>(&v));
    glUniformMatrix4fv(actorProjection,1,GL_FALSE,reinterpret_cast<const float*>(&p));
    auto issue=[&](size_t i,const GLint* bases,size_t n){
        auto& group=instanceBatches[i];auto& b=group.batch;
        raster(false,b.blend,b.blend);
        glUniform3f(actorMode,b.lit?1.f:0.f,b.cutoff,b.blend?1.f:0.f);
        if(lastTex!=b.tex)bindMaterialTexture(b.tex);
        if(!group.vao){
            glGenVertexArrays(1,&group.vao);glBindVertexArray(group.vao);
            glBindBuffer(GL_ARRAY_BUFFER,b.v);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,b.i);
            auto attr=[](int id,int count,int stride,int offset){
                glEnableVertexAttribArray(id);
                glVertexAttribPointer(id,count,GL_FLOAT,GL_FALSE,stride*4,reinterpret_cast<void*>(uintptr_t(offset)*4));
            };
            int stride=group.skinned?18:10;
            attr(0,3,stride,0);attr(1,3,stride,3);attr(2,2,stride,6);
            if(group.skinned){attr(3,2,18,8);attr(4,4,18,10);attr(5,4,18,14);}
        }else glBindVertexArray(group.vao);
        if(!group.skinned)glVertexAttrib2f(3,-1,-1);
        actorInstances+=n;
        for(size_t offset=0;offset<n;offset+=chunk){
            auto instances=GLsizei(std::min<size_t>(chunk,n-offset));
            glUniform1iv(actorBase,instances,bases+offset);
            glDrawElementsInstanced(GL_TRIANGLES,b.count,GL_UNSIGNED_SHORT,nullptr,instances);
            ++actorCalls;
        }
    };
    for(auto i:opaqueOrder){
        auto& roots=instanceBatches[i].roots;issue(i,roots.data(),roots.size());roots.clear();
    }
    // Merge only consecutive, identical draws. Preserve alpha order.
    for(size_t n=0;n<alphaOrder.size();){
        const auto key=alphaOrder[n].first;
        GLint bases[chunk];size_t count=0;
        while(n<alphaOrder.size()&&alphaOrder[n].first==key&&count<chunk)
            bases[count++]=alphaOrder[n++].second;
        issue(key,bases,count);
    }
    glBindVertexArray(0);
    bonePalette.clear();opaqueOrder.clear();alphaOrder.clear();
    lastSkeleton=nullptr;lastSkeletonBase=-1;
    glDisableVertexAttribArray(5);glDisableVertexAttribArray(4);glVertexAttrib4f(4,1,1,1,1);
    glEnableVertexAttribArray(3);
    raster();glUseProgram(program);
    lastV=lastI=lastTex=0;uniformsValid=false;
}
}
