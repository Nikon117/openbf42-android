// SPDX-License-Identifier: GPL-3.0-or-later
#include "render.hpp"
#include "front_movie.hpp"
#include "mod_media.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <limits>
#include <thread>
#include <unordered_set>
#include <string_view>
#include <unistd.h>
#include "quad_indices.hpp"
#include "attachment_visual.hpp"
#include "camera.hpp"
#include "player_render_view.hpp"
#include "soldier_kit_world.hpp"
#include "land_sea_controls.hpp"
#include "menu_font.hpp"
#include "collision_transform.hpp"
#include "object_distance_lod.hpp"
#include <algorithm>
#include <cstring>
#include <cstdlib>
namespace mobile {
void Display::createContext(EGLConfig config){
    EGLint attributes[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    c=eglCreateContext(d,config,EGL_NO_CONTEXT,attributes);
    if(c==EGL_NO_CONTEXT){
        eglGetError();
        attributes[1]=2;
        c=eglCreateContext(d,config,EGL_NO_CONTEXT,attributes);
    }
}
void Display::open(ANativeWindow* window){
    d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    demand(eglInitialize(d,nullptr,nullptr),"Cannot initialize EGL");
    EGLint attrs[]={EGL_SURFACE_TYPE,window?EGL_WINDOW_BIT:EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_DEPTH_SIZE,24,EGL_NONE};
    EGLint count=0;
    EGLConfig config;
    if(!eglChooseConfig(d,attrs,&config,1,&count)||!count){
        attrs[11]=16;
        demand(eglChooseConfig(d,attrs,&config,1,&count)&&count,"No OpenGL ES depth buffer");
    }
    createContext(config);
    if(window){
        EGLint format=0;
        eglGetConfigAttrib(d,config,EGL_NATIVE_VISUAL_ID,&format);
        ANativeWindow_setBuffersGeometry(window,0,0,format);
        s=eglCreateWindowSurface(d,config,window,nullptr);
    }else{
        // Offscreen tests can exercise a phone-shaped viewport too.
        const bool phone=std::getenv("OB42_PHONE_QA");
        const int width=phone?2800:std::getenv("OB42_CLASSIC_QA")?720:std::getenv("OB42_WIDE_QA")?1200:960;
        EGLint size[]={EGL_WIDTH,width,EGL_HEIGHT,phone?1272:540,EGL_NONE};
        s=eglCreatePbufferSurface(d,config,size);
    }
    demand(c&&s&&eglMakeCurrent(d,s,s,c),"Cannot open the Android render surface");
    eglQuerySurface(d,s,EGL_WIDTH,&w);eglQuerySurface(d,s,EGL_HEIGHT,&h);
    LOGI("Display %d x %d, %s, %s",w,h,glGetString(GL_RENDERER),glGetString(GL_VERSION));
}
Display::~Display(){
    if(!d)return;
    eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    if(s)eglDestroySurface(d,s);
    if(c)eglDestroyContext(d,c);
    eglTerminate(d);eglReleaseThread();
}

static const char* vs=R"(
#if __VERSION__ >= 300
#define INPUT in
#define VARY out
uniform mat4 uModels[48];
uniform highp ivec2 uPoseRange;
#else
#define INPUT attribute
#define VARY varying
uniform mat4 uModel;
#endif
INPUT vec3 aPos,aNormal;
INPUT vec2 aUv,aOffset;
INPUT vec4 aColor;
VARY lowp vec4 tint;
uniform mat4 uView,uProj;
uniform vec3 uRight,uUp,uSun;
uniform vec2 uFog;
uniform vec4 uMode;
uniform vec4 uCloudUV,uLightRect;
VARY highp vec3 lightUV;
VARY highp vec2 uv;
VARY mediump float light,visibility;
void main(){
#if __VERSION__ >= 300
    int pose=gl_InstanceID;
    if(uPoseRange.y>0)pose=(gl_VertexID-uPoseRange.x)/uPoseRange.y;
    mat4 uModel=uModels[pose];
#endif
    tint=aColor;
    vec4 point=uModel*vec4(aPos,1.);
    // StandardMesh UV2 and TreeMesh billboard offsets are mutually exclusive.
    if(uLightRect.w<0.)point.xyz+=aOffset.x*uRight+aOffset.y*uUp;
    lightUV=vec3(uLightRect.xy+aOffset*uLightRect.zw,uLightRect.w);
    vec4 p=uView*point;
    // Distance fades cover open doors/windows only from a distance. The
    // StandardMesh parameter is the inverse squared end distance.
    if(uMode.x==8.)tint.a*=clamp(dot(p.xyz,p.xyz)*uMode.w,0.,1.);
    gl_Position=uProj*p;
    gl_Position.z=uMode.x==2.?gl_Position.w:gl_Position.z*2.-gl_Position.w;
    // Interpolate linear depth before saturation. Corners of the water
    // mesh can be outside the far plane while its centre is near the eye.
    visibility=(uFog.y-p.z)/(uFog.y-uFog.x);
    vec3 n=mat3(uModel)*aNormal;
    // A fading, single-sided particle shell should thin at grazing angles.
    // Preserve the authored time curve head-on and avoid a polygonal rim.
    if(uMode.x==11.&&tint.a<1.){
        vec3 normal=mat3(uView)*n;
        float norm=dot(normal,normal)*dot(p.xyz,p.xyz);
        if(norm>.000001){
            float facing=abs(dot(normal,p.xyz))*inversesqrt(norm);
            tint.a*=smoothstep(.12,.72,facing);
        }
    }
    float cosine=dot(n,uSun)*inversesqrt(max(.0001,dot(n,n)));
    // Unlit, large additive billboards carry terrain clearance in the
    // otherwise unused normal attribute and lighting interpolator.
    light=uMode.x==10.?aNormal.x:mix(1.,.67+.42*max(0.,cosine),uMode.y);
    if(uMode.x==2.)visibility=1.;
    // Explicit distant billboards stay behind opaque world geometry and
    // preserve their projected centre, size and depth testing against terrain.
    if(uMode.x==6.){gl_Position.z=min(gl_Position.z,gl_Position.w*.999999);visibility=1.;}
    uv=aUv;
    if(uMode.x==12.||uMode.x==13.){
        // The cloud layer follows the observer and sits behind the world.
        // Fade the distant edge in mesh space only when cloud fog is on.
        gl_Position.z=gl_Position.w;
        light=1.;visibility=1.;
        uv=aUv*uCloudUV.z+uCloudUV.xy;
        if(uCloudUV.w>0.)tint.a*=clamp((1000.-length(aPos.xz))/500.,0.,1.);
    }
}
)";
static const char* fs=R"(
precision highp float;
#if __VERSION__ >= 300
#define VARY in
#define SAMPLE texture
layout(location=0) out vec4 color;
#define FRAG color
#else
#define VARY varying
#define SAMPLE texture2D
#define FRAG gl_FragColor
#endif
VARY lowp vec4 tint;
VARY highp vec2 uv;
VARY mediump float light,visibility;
VARY highp vec3 lightUV;
uniform sampler2D uDiffuse,uDetail,uObjectLightmaps;
uniform vec4 uMode;
uniform vec3 uFogColor,uWater;
uniform float uTime;
void main(){
    vec4 c=SAMPLE(uDiffuse,uv)*tint;
    if(c.a<=uMode.z)discard;
    if(uMode.x==10.){
        vec2 edge=min(uv,1.-uv);
        c.a*=smoothstep(0.,1.,light)*smoothstep(0.,.0625,min(edge.x,edge.y));
    }else if(lightUV.z>0.)c.rgb*=SAMPLE(uObjectLightmaps,lightUV.xy).rgb*2.;
    else c.rgb*=light;
    if(uMode.x==1.){
        vec3 detail=SAMPLE(uDetail,uv*uMode.w).rgb;
        c.rgb*=mix(vec3(1.),detail*2.,.78);
    }else if(uMode.x==3.){
        vec3 wave=SAMPLE(uDiffuse,uv*.71+vec2(-.009,.018)*uTime).rgb;
        vec3 ripple=SAMPLE(uDiffuse,uv+vec2(.012,.009)*uTime).rgb;
        c.rgb=uWater*.8+.22*(wave+ripple);
    }
    // The inverse glint layer has white RGB even at zero coverage. Mask the
    // inverse term by actual coverage and preserve the luminous core below.
    if(uMode.x==5.)c.a*=1.-c.a;
    // Additive light fades to zero in fog. Adding the fog colour itself
    // turns dark texels into pale, rectangular streaks.
    float fogWeight=clamp(visibility,0.,1.);
    FRAG=uMode.x==7.?vec4(c.rgb*fogWeight,c.a):
        vec4(mix(uFogColor,c.rgb,fogWeight),uMode.x==3.?.86:(uMode.x>=4.?c.a:1.));
}
)";
static GLuint shader(GLenum type,const char* source){
    GLuint sh=glCreateShader(type);glShaderSource(sh,1,&source,nullptr);glCompileShader(sh);
    GLint ok=0;glGetShaderiv(sh,GL_COMPILE_STATUS,&ok);
    if(!ok){char msg[1024]{};glGetShaderInfoLog(sh,sizeof(msg),nullptr,msg);throw std::runtime_error(msg);}
    return sh;
}
static GLuint pixels(Image img,bool tile,int limit){
    GLint max=0;glGetIntegerv(GL_MAX_TEXTURE_SIZE,&max);
    limit=std::min(limit,max);
    while(img.width>unsigned(limit)||img.height>unsigned(limit)){
        unsigned w=std::max(1u,img.width/2),h=std::max(1u,img.height/2);
        for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++){
            size_t a=4*(2*y*img.width+2*x),b=4*(y*w+x);
            for(int n=0;n<4;n++)img.rgba[b+n]=img.rgba[a+n];
        }
        img.width=w;img.height=h;
    }
    GLuint id;glGenTextures(1,&id);glBindTexture(GL_TEXTURE_2D,id);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,img.width,img.height,0,GL_RGBA,GL_UNSIGNED_BYTE,img.rgba.data());
    bool pot=!(img.width&(img.width-1))&&!(img.height&(img.height-1));
    if(pot)glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,pot?GL_LINEAR_MIPMAP_LINEAR:GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,pot&&tile?GL_REPEAT:GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,pot&&tile?GL_REPEAT:GL_CLAMP_TO_EDGE);
    return id;
}
// One worker per scene with movie materials. Only visible textures request
// frames, with at most one pending decode per file. GL stays on its owner.
struct Renderer::VideoTextures {
    struct Clip {
        FrontMovie decoder;
        bool visible=false;
        double age=0,interval=0,next=0,request=0;
        std::atomic<bool> busy{false};
        const Image* ready=nullptr;
        bool warned=false;
    };
    std::unordered_map<GLuint,Clip> clips;
    std::mutex mutex;
    std::condition_variable wake;
    bool stopping=false;
    std::deque<Clip*> jobs;
    std::thread worker;

    ~VideoTextures(){
        {std::lock_guard lock(mutex);stopping=true;}
        wake.notify_one();
        if(worker.joinable())worker.join();
    }
    void run(){
        for(;;){
            Clip* clip;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock,[&]{return stopping||!jobs.empty();});
                if(stopping)return;
                clip=jobs.front();jobs.pop_front();
            }
            clip->ready=clip->decoder.frame(clip->request);
            clip->busy.store(false,std::memory_order_release);
        }
    }
    GLuint open(const Vfs& assets,const std::string& name){
        const auto& roots=assets.originalSearchRoots();
        demand(!roots.empty(),"Video texture has no mounted media folder");
        std::filesystem::path path;
        for(const auto& root:roots){
            path=checkedModMedia(roots.front(),gameModFile(root,name));
            if(!path.empty())break;
        }
        demand(!path.empty(),"Video texture is outside the mounted mod folders");
        GLuint id=0;glGenTextures(1,&id);
        demand(id!=0,"No texture handle for Bink material");
        auto& clip=clips[id];
        try{
            if(!clip.decoder.open(path))throw std::runtime_error(clip.decoder.lastError());
            const auto* img=clip.decoder.frame(0);
            if(!img)throw std::runtime_error(clip.decoder.lastError());
            GLint maximum=0;glGetIntegerv(GL_MAX_TEXTURE_SIZE,&maximum);
            demand(img->width<=unsigned(maximum)&&img->height<=unsigned(maximum),"Video texture exceeds device size");
            glBindTexture(GL_TEXTURE_2D,id);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,img->width,img->height,0,GL_RGBA,GL_UNSIGNED_BYTE,img->rgba.data());
            glGenerateMipmap(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_REPEAT);
            clip.interval=clip.next=clip.decoder.frameInterval();
            if(!worker.joinable())worker=std::thread([this]{run();});
            LOGI("Video texture %s %u x %u",name.c_str(),img->width,img->height);
            return id;
        }catch(...){clips.erase(id);glDeleteTextures(1,&id);throw;}
    }
    void advance(double dt){
        for(auto& [id,clip]:clips){
            if(!std::exchange(clip.visible,false)||clip.warned)continue;
            clip.age+=dt;
            if(clip.busy.load(std::memory_order_acquire))continue;
            if(const auto* img=std::exchange(clip.ready,nullptr)){
                glBindTexture(GL_TEXTURE_2D,id);
                glTexSubImage2D(GL_TEXTURE_2D,0,0,0,img->width,img->height,GL_RGBA,GL_UNSIGNED_BYTE,img->rgba.data());
                glGenerateMipmap(GL_TEXTURE_2D);
            }
            if(!clip.decoder.lastError().empty()){
                LOGI("Video texture playback: %s",clip.decoder.lastError().c_str());
                clip.warned=true;continue;
            }
            if(clip.age<clip.next)continue;
            clip.next=(std::floor(clip.age/clip.interval)+1)*clip.interval;
            clip.request=clip.age;
            clip.busy.store(true,std::memory_order_relaxed);
            {std::lock_guard lock(mutex);jobs.push_back(&clip);}
            wake.notify_one();
        }
    }
};
Renderer::~Renderer()=default;
void Renderer::bindMaterialTexture(GLuint texture){
    glBindTexture(GL_TEXTURE_2D,texture);lastTex=texture;
    if(videos)if(auto it=videos->clips.find(texture);it!=videos->clips.end())it->second.visible=true;
}
GLuint Renderer::texture(const std::string& name,size_t* budget){
    if(name.empty())return white;
    auto [it,added]=textures.try_emplace(name,white);
    if(added){
        lastTex=0;
        try{
            if(name.size()>=4&&name.compare(name.size()-4,4,".bik")==0){
                // Do not open a decoder for a speculative prefetch.
                if(budget){textures.erase(it);return 0;}
                if(!videos)videos=std::make_unique<VideoTextures>();
                it->second=videos->open(m.assets,name);
                return it->second;
            }
            FrameWorkers::Scope decode(m.workers);
            auto bytes=m.assets.read(name);
            bool dds=bytes.size()>=4&&bytes[0]=='D'&&bytes[1]=='D'&&bytes[2]=='S';
            auto image=dds?decodeDDSForUpload(bytes,512):decodeMenuTGA(bytes);
            size_t cost=0;
            if(budget){
                uint32_t w=image.width,h=image.height;
                cost=size_t(w)*h*4;
                if(w&&h&&!(w&(w-1))&&!(h&(h-1)))while(w>1||h>1){
                    w=std::max(1u,w/2);h=std::max(1u,h/2);cost+=size_t(w)*h*4;
                }
            }
            if(budget&&cost>*budget){textures.erase(it);return 0;}
            it->second=pixels(std::move(image),true,512);
            if(budget){
                if(auto error=glGetError();error!=GL_NO_ERROR){
                    LOGI("Deployment texture upload deferred: %s GL %u",name.c_str(),unsigned(error));
                    glDeleteTextures(1,&it->second);textures.erase(it);*budget=0;return 0;
                }
                *budget-=cost;
            }
        }catch(std::exception& e){
            LOGI("Texture %s - %s",name.c_str(),e.what());
            if(budget){textures.erase(it);return 0;}
        }
    }
    return it->second;
}
void Renderer::warmDeployment(const std::vector<SpawnMenuGroup>& groups,int selected){
    if(!warmBudget||groups.empty())return;
    const auto& player=m.world->playerState();
    if(player.alive)return;
    if(player.requestedGroup)selected=player.requestedGroup;
    if(warmTeam!=player.team||warmGroup!=selected){
        std::vector<V3> centers;
        for(const auto& group:groups)if(group.active&&group.team==player.team&&
            (!selected||group.id==selected))centers.push_back(group.position);
        if(centers.empty())return;
        warmQueue.clear();warmTeam=player.team;warmGroup=selected;
        // With many equally likely starts, wait until one has been chosen.
        if(centers.size()>8&&!selected)return;
        const float range=std::max(fog.viewDistance,200.f)+120.f;
        struct Candidate {float distance;const Mesh* mesh;bool rigid;};
        std::vector<Candidate> near;
        auto distance=[&](V3 point){
            float best=range*range;
            for(auto c:centers)best=std::min(best,simd_length_squared(point-c));
            return best;
        };
        for(const auto& item:scenery){
            float d=distance(item.center);
            if(d<range*range)near.push_back({d,item.mesh,false});
        }
        for(size_t i=0;i<vehiclePlans.size();++i){
            const auto& plan=vehiclePlans[i];
            if(!plan.source||m.world->modelRemoved(i))continue;
            float d=distance(m.world->modelWorld(i,0).columns[3].xyz);
            if(d>=range*range)continue;
            for(const auto& part:plan.nodes)if(part.mesh)near.push_back({d,part.mesh,part.belt==SIZE_MAX});
        }
        std::stable_sort(near.begin(),near.end(),[](const auto& a,const auto& b){return a.distance<b.distance;});
        std::unordered_set<std::string> names;
        std::unordered_set<const MeshPart*> buffers;
        auto include=[&](const Mesh& mesh,bool rigid){
            for(const auto& part:mesh.parts){
                const bool textureNeeded=!part.texture.empty()&&!textures.count(part.texture)&&
                    names.insert(part.texture).second;
                const bool bufferNeeded=rigid&&!part.vertices.empty()&&!part.indices.empty()&&
                    !cached.count(&part)&&buffers.insert(&part).second;
                if(textureNeeded||bufferNeeded)warmQueue.push_back({part.texture,bufferNeeded?&part:nullptr});
            }
        };
        for(const auto& part:m.hands->parts)include(part.geometry.mesh,false);
        for(const auto& item:near)include(*item.mesh,item.rigid);
        std::reverse(warmQueue.begin(),warmQueue.end());
        return;
    }
    // A waiting frame may upload a single image or a short run of small
    // vertex buffers. The regular draw path handles all unfinished work.
    for(unsigned n=0;n<6&&!warmQueue.empty()&&warmBudget;++n){
        const auto& task=warmQueue.back();
        auto found=textures.find(task.texture);
        if(!task.texture.empty()&&found==textures.end()){
            glActiveTexture(GL_TEXTURE0);
            if(!texture(task.texture,&warmBudget)||!task.rigid)warmQueue.pop_back();
            return;
        }
        const auto* part=task.rigid;
        warmQueue.pop_back();
        if(!part||cached.count(part))continue;
        const size_t cost=part->vertices.size()*40+part->indices.size()*2;
        if(cost>warmBudget||cost>(1u<<20))continue;
        Batch batch;
        vehiclePass=true;
        try{batch=upload(*part,false,found==textures.end()?white:found->second);}
        catch(const std::exception& e){LOGI("Deployment buffer deferred: %s",e.what());}
        bindVehicleArray(0);vehiclePass=false;
        if(auto error=glGetError();error!=GL_NO_ERROR){
            LOGI("Deployment buffer deferred: GL %u",unsigned(error));
            if(batch.vao)glDeleteVertexArrays(1,&batch.vao);
            if(batch.i)glDeleteBuffers(1,&batch.i);
            if(batch.v)glDeleteBuffers(1,&batch.v);
            warmBudget=0;return;
        }
        if(batch.count){cached.emplace(part,batch);warmBudget-=cost;}
        if(cost>65536)break;
    }
}
void Renderer::bindVehicleArray(GLuint vao){
    if(vao==boundVehicleArray)return;
    glBindVertexArray(vao);boundVehicleArray=vao;
    // Element-buffer binding belongs to the VAO, while the current
    // array-buffer binding is shared. Invalidate both software shadows.
    lastV=lastI=0;
}
void Renderer::packVertices(const MeshPart& part,size_t base){
    stream.resize((base+part.vertices.size())*10);
    float* out=stream.data()+base*10;
    size_t index=0;
    const bool uv2=part.lightmapUV.size()==part.vertices.size();
    for(const auto& v:part.vertices){
        const auto p=v.position,n=v.normal;
        out[0]=p.x;out[1]=p.y;out[2]=p.z;
        out[3]=n.x;out[4]=n.y;out[5]=n.z;
        out[6]=v.uv.x;out[7]=v.uv.y;
        const auto secondary=uv2?part.lightmapUV[index]:v.spriteOffset;
        out[8]=secondary.x;out[9]=secondary.y;++index;
        out+=10;
    }
}
void Renderer::packIndices(const MeshPart& part,size_t base){
    const size_t start=base?indices.size():0;
    indices.resize(start+part.indices.size());
    for(size_t k=0;k<part.indices.size();++k){
        const uint32_t i=part.indices[k];
        demand(base<=65535&&i<=65535-base&&i<part.vertices.size(),"Invalid mobile mesh index");
        indices[start+k]=uint16_t(base+i);
    }
}
Renderer::Batch Renderer::meshMaterial(const MeshPart& part,GLuint tex){
    Batch b;
    if(part.indices.empty()||part.vertices.empty())return b;
    b.tex=tex?tex:texture(part.texture);
    b.uv2=part.lightmapUV.size()==part.vertices.size();
    b.lit=part.lighting;
    b.cutoff=part.alphaTest?part.alphaTestRef:-1.f;
    // The transparent StandardMesh pass uses continuous coverage for
    // blended layers that do not populate the depth buffer. A cutout
    // threshold here would turn a soft gradient into isolated hard islands.
    if(part.standardMaterial&&part.transparent&&!part.depthWrite)b.cutoff=0;
    b.blend=part.transparent;
    b.twoSided=part.twoSided;b.depthWrite=part.depthWrite;
    if(b.blend&&b.lit&&!b.twoSided){
        // Compute once at upload. A volume has opposing normals on every
        // axis. Flat panels and ordinary opaque debris retain their coverage.
        V3 low{},high{};
        for(const auto& v:part.vertices){low=simd_min(low,v.normal);high=simd_max(high,v.normal);}
        b.volume=simd::all(low<V3{-.5f,-.5f,-.5f})&&simd::all(high>V3{.5f,.5f,.5f});
    }
    b.count=GLsizei(part.indices.size());
    return b;
}
Renderer::Batch Renderer::upload(const MeshPart& part,bool dynamic,GLuint tex){
    Batch b=meshMaterial(part,tex);
    if(!b.count)return b;
    packVertices(part);
    packIndices(part);
    if(vehiclePass&&vehicleArrays&&!dynamic)glGenVertexArrays(1,&b.vao);
    bindVehicleArray(b.vao);
    if(dynamic){b.v=streamV;b.i=streamI;}
    else{glGenBuffers(1,&b.v);glGenBuffers(1,&b.i);}
    glBindBuffer(GL_ARRAY_BUFFER,b.v);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,b.i);
    lastV=lastI=0;
    auto usage=dynamic?GL_STREAM_DRAW:GL_STATIC_DRAW;
    glBufferData(GL_ARRAY_BUFFER,stream.size()*4,stream.data(),usage);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,indices.size()*2,indices.data(),usage);
    if(b.vao){
        for(int i=0;i<4;++i)glEnableVertexAttribArray(i);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,40,nullptr);
        glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,40,(void*)12);
        glVertexAttribPointer(2,2,GL_FLOAT,GL_FALSE,40,(void*)24);
        glVertexAttribPointer(3,2,GL_FLOAT,GL_FALSE,40,(void*)32);
    }
    return b;
}
static void matrix(GLint loc,const M4& mat){
    glUniformMatrix4fv(loc,1,GL_FALSE,reinterpret_cast<const float*>(&mat));
}
static void vec(GLint loc,V3 v){glUniform3f(loc,v.x,v.y,v.z);}
void Renderer::raster(bool cull,bool blend,bool noDepth,bool add){
    if(culling!=cull){if(cull)glEnable(GL_CULL_FACE);else glDisable(GL_CULL_FACE);culling=cull;}
    if(blending!=blend){if(blend)glEnable(GL_BLEND);else glDisable(GL_BLEND);blending=blend;}
    if(depthOff!=noDepth){glDepthMask(noDepth?GL_FALSE:GL_TRUE);depthOff=noDepth;}
    if(adding!=add){glBlendFunc(GL_SRC_ALPHA,add?GL_ONE:GL_ONE_MINUS_SRC_ALPHA);adding=add;}
}
void Renderer::flushVehicleRun(){
    auto& r=vehicleRun;
    if(!r.count)return;
    drawSingle(r.batch,r.poses.front(),0,0,noLightRect,r.poses.data(),r.count);
    if(r.count>1){vehicleInstances+=r.count;++vehicleCalls;}
    r.count=0;
}
void Renderer::draw(const Batch& b,const M4& pose,int kind,float fadeInverseSquared,const LightRect& rect){
    if(!b.count)return;
    ++submittedParts;
    // Each private mesh part owns a unique VAO. Never combine separate
    // belts, dynamic streams or a different near plane/eye. No reordering.
    auto& r=vehicleRun;
    if(r.collecting&&kind==0&&b.vao&&!eyeSpace&&currentNear==sceneNear){
        if(r.count&&(r.batch.vao!=b.vao||size_t(r.count)==r.poses.size()))flushVehicleRun();
        if(!r.count)r.batch=b;
        r.poses[r.count++]=pose;return;
    }
    if(r.collecting)flushVehicleRun();
    drawSingle(b,pose,kind,fadeInverseSquared,rect);
}
void Renderer::drawSingle(const Batch& b,const M4& pose,int kind,float fadeInverseSquared,const LightRect& rect,const M4* instances,GLsizei count,
                          unsigned firstVertex,unsigned poseVertices){
    if(count>1){
        glUniformMatrix4fv(model,count,GL_FALSE,reinterpret_cast<const float*>(instances));
        previousModel=pose;
    }else if(!uniformsValid||std::memcmp(&previousModel,&pose,sizeof(M4))){
        matrix(model,pose);previousModel=pose;
    }
    const auto& lightRect=b.uv2?rect:noLightRect;
    if(previousLightRect!=lightRect){
        glUniform4fv(lightRectUniform,1,lightRect.data());previousLightRect=lightRect;
    }
    const bool tracer=kind==7||kind==9;
    bool blend=tracer||kind==8||kind==3||kind==12||kind==13||(kind==0&&b.blend);
    // Reject transparent texels before writing depth, even on a blended
    // hull. Otherwise a cutout can hide wheels drawn later in the pass.
    // Trails retain continuous coverage, including legacy alpha 170/255.
    const bool shell=particleMeshPass&&b.volume&&!b.additive;
    std::array<float,4> params{shell?11.f:kind==0&&b.blend?4.f:float(kind),b.lit&&!tracer?1.f:0.f,
        kind==0?b.cutoff:-1.f,kind==8?fadeInverseSquared:m.terrain.worldSize/16.f};
    if(!uniformsValid||params!=previousMode){glUniform4fv(mode,1,params.data());previousMode=params;}
    uniformsValid=true;
    const bool material=vehiclePass||sceneryPass||particleMeshPass;
    // A skybox is a background. Its far-plane triangles must not write
    // rounded depths that occlude a second sky mesh at the same distance.
    raster(material&&!b.twoSided&&!tracer,blend,tracer||kind==2||kind==8||(material?!b.depthWrite:blend),tracer?kind==7:(kind==13||b.additive));
    if(b.tex!=lastTex)bindMaterialTexture(b.tex);
    const GLuint vao=vehiclePass?b.vao:0;
    bindVehicleArray(vao);
    if(!vao&&b.v!=lastV){
        glBindBuffer(GL_ARRAY_BUFFER,b.v);lastV=b.v;
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,40,nullptr);
        glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,40,(void*)12);
        glVertexAttribPointer(2,2,GL_FLOAT,GL_FALSE,40,(void*)24);
        glVertexAttribPointer(3,2,GL_FLOAT,GL_FALSE,40,(void*)32);
    }
    if(!vao&&b.i!=lastI){glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,b.i);lastI=b.i;}
    const auto offset=reinterpret_cast<void*>(uintptr_t(b.start)*(b.wide?4:2));
    const GLenum type=b.wide?GL_UNSIGNED_INT:GL_UNSIGNED_SHORT;
    if(poseVertices){
        glUniform2i(poseRange,GLint(firstVertex),GLint(poseVertices));
        glDrawElements(GL_TRIANGLES,b.count,type,offset);
        glUniform2i(poseRange,0,0);
    }else if(count>1)glDrawElementsInstanced(GL_TRIANGLES,b.count,type,offset,count);
    else glDrawElements(GL_TRIANGLES,b.count,type,offset);
}
// All bodies in this pass use the same camera. Stream the deformed parts in
// one buffer pair, keeping rigid gear draws interleaved in their original order.
void Renderer::collectActor(const MeshPart& part,const M4& pose){
    if(part.indices.empty()||part.vertices.empty())return;
    if(actorVertices.size()/10+part.vertices.size()>65535)flushActors();
    const size_t base=actorVertices.size()/10;
    demand(part.vertices.size()<=65535,"Actor part exceeds mobile index range");
    Batch batch;
    batch.v=streamV;batch.i=streamI;
    batch.tex=texture(part.texture);batch.lit=part.lighting;
    batch.cutoff=part.alphaTest?part.alphaTestRef:-1.f;
    batch.blend=part.transparent;batch.twoSided=part.twoSided;batch.depthWrite=part.depthWrite;
    batch.start=unsigned(actorIndices.size());batch.count=GLsizei(part.indices.size());
    actorVertices.resize((base+part.vertices.size())*10);
    float* dest=actorVertices.data()+base*10;
    for(const auto& v:part.vertices){
        const auto p=v.position,n=v.normal;
        dest[0]=p.x;dest[1]=p.y;dest[2]=p.z;dest[3]=n.x;dest[4]=n.y;dest[5]=n.z;
        dest[6]=v.uv.x;dest[7]=v.uv.y;dest[8]=v.spriteOffset.x;dest[9]=v.spriteOffset.y;
        dest+=10;
    }
    actorIndices.resize(batch.start+part.indices.size());
    auto* indicesOut=actorIndices.data()+batch.start;
    for(auto index:part.indices){
        demand(index<part.vertices.size(),"Bad actor mesh index");
        *indicesOut++=uint16_t(base+index);
    }
    if(!actorDraws.empty()){
        auto& prev=actorDraws.back();
        if(prev.batch.v==streamV&&prev.batch.tex==batch.tex&&prev.batch.lit==batch.lit&&
           prev.batch.cutoff==batch.cutoff&&prev.batch.blend==batch.blend&&
           !std::memcmp(&prev.pose,&pose,sizeof(pose))){
            prev.batch.count+=batch.count;
            return;
        }
    }
    actorDraws.push_back({batch,pose});
}
void Renderer::flushActors(){
    if(!actorIndices.empty()){
        glBindBuffer(GL_ARRAY_BUFFER,streamV);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,streamI);
        glBufferData(GL_ARRAY_BUFFER,actorVertices.size()*sizeof(float),actorVertices.data(),GL_STREAM_DRAW);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,actorIndices.size()*sizeof(uint16_t),actorIndices.data(),GL_STREAM_DRAW);
        lastV=lastI=0;
    }
    for(auto& call:actorDraws)draw(call.batch,call.pose);
    actorVertices.clear();actorIndices.clear();actorDraws.clear();
}
void Renderer::mesh(const Mesh& mesh,M4 pose,V3 scale,bool dynamic,int kind,const std::vector<Batch>* prepared){
    for(int i=0;i<3;i++)pose.columns[i]*=scale[i];
    size_t partNumber=0;
    for(auto& part:mesh.parts){
        const auto* ready=prepared?&prepared->at(partNumber++):nullptr;
        if(vehiclePass&&kind==0&&part.transparent){
            if(part.vertices.empty()||part.indices.empty())continue;
            // The mesh and the per-instance belt both outlive this render
            // pass. Stream changing geometry only when it is actually drawn.
            const V3 center=(mesh.bounds.minimum+mesh.bounds.maximum)*.5f;
            const auto point=originalTransformPoint(pose,center);
            const float z=eyeSpace?originalTransformPoint(eyeMotion,point).z:simd_dot(point-eye,camera.columns[2].xyz);
            vehicleLayers.push_back({&part,pose,std::isfinite(z)?z:0.f,dynamic,currentNear,eyeSpace,ready});
            ++submittedParts;
        }else if(ready)draw(*ready,pose,kind);
        else if(collectingActors&&dynamic)collectActor(part,pose);
        else if(dynamic)draw(upload(part,true),pose,kind);
        else{
            auto [it,added]=cached.try_emplace(&part);
            if(added)it->second=upload(part,false);
            if(collectingActors)actorDraws.push_back({it->second,pose});
            else draw(it->second,pose,kind);
        }
    }
}
FrameWorkers::Batch Renderer::prepareLayers(){
    // The order key is eight bytes. Avoid moving the transforms themselves
    // during sorting. Depth is finite and ties use original submission order.
    const auto n=vehicleLayers.size();
    layerOrder.resize(n);
    if(!n)return {};
    layerBlock=n>=384?192:n;
    const auto chunks=(n+layerBlock-1)/layerBlock;
    return m.workers.start(FrameWorkers::Stage::Layers,chunks,1,
        chunks>=2?unsigned(1+n/768):0,[this,n](size_t a,size_t b){
            for(;a<b;++a){
                const auto first=a*layerBlock,end=std::min(n,first+layerBlock);
                for(size_t i=first;i<end;++i)layerOrder[i]={vehicleLayers[i].depth,uint32_t(i)};
                std::sort(layerOrder.begin()+first,layerOrder.begin()+end);
            }
        });
}
void Renderer::drawVehicleLayers(){
    if(vehicleLayers.empty())return;
    // Merge adjacent ranges only after every writer has finished. Keep
    // glass, spokes and wheel shadows in their exact original depth order.
    const auto count=layerOrder.size();
    for(size_t width=layerBlock;width<count;width*=2)
        for(size_t i=0;i+width<count;i+=2*width)
            std::inplace_merge(layerOrder.begin()+i,layerOrder.begin()+i+width,
                               layerOrder.begin()+std::min(i+2*width,count));
    vehiclePass=true;
    vehicleRun.collecting=vehicleInstancing&&instanceMatrices;
    for(const auto& entry:layerOrder){
        const auto& layer=vehicleLayers[entry.ordinal];
        setVehicleNear(layer.nearPlane);
        setVehicleEyeSpace(layer.eyeSpace);
        if(layer.prepared)draw(*layer.prepared,layer.pose);
        else if(layer.dynamic)draw(upload(*layer.part,true),layer.pose);
        else{
            auto [it,fresh]=cached.try_emplace(layer.part);
            if(fresh)it->second=upload(*layer.part,false);
            draw(it->second,layer.pose);
        }
    }
    setVehicleEyeSpace(false);
    setVehicleNear(sceneNear);
    flushVehicleRun();vehicleRun.collecting=false;
    bindVehicleArray(0);vehiclePass=false;
    vehicleLayers.clear();
}
bool Renderer::visible(V3 pos,float r) const {
    return volume.intersects(pos,r);
}
void Renderer::buildGround(){
    const auto& t=m.terrain;
    auto atlas=pixels(t.textureAtlas(m.assets),true,4096);
    detail=texture(t.detailTextureAsset(m.assets));
    float step=t.worldSize/t.side;
    constexpr unsigned n=32;
    // Keep the 32x32 culling cells but share each page of 7x7 cells.
    // Even a full page fits in 16-bit indices, including boundary vertices.
    constexpr unsigned page=7*n;
    for(unsigned oz=0;oz<t.side;oz+=page)for(unsigned ox=0;ox<t.side;ox+=page){
        MeshPart p;
        const auto first=patches.size();
        for(unsigned bz=oz;bz<std::min(oz+page,t.side);bz+=n)
        for(unsigned bx=ox;bx<std::min(ox+page,t.side);bx+=n){
            Batch b;b.start=unsigned(p.indices.size());
            unsigned base=unsigned(p.vertices.size());
            float lo=1e6f,hi=-1e6f;
            for(unsigned z=0;z<=n;z++)for(unsigned x=0;x<=n;x++){
                int ix=bx+x,iz=bz+z;
                float h=t.renderHeight(ix,iz);
                V3 normal=simd_normalize(V3{t.renderHeight(ix-1,iz)-t.renderHeight(ix+1,iz),
                    2*step,t.renderHeight(ix,iz-1)-t.renderHeight(ix,iz+1)});
                p.vertices.push_back({{ix*step,h,iz*step},normal,{float(ix)/t.side,float(iz)/t.side}});
                lo=std::min(lo,h);hi=std::max(hi,h);
                if(x<n&&z<n){
                    unsigned a=base+z*(n+1)+x,b=a+1,c=a+n+1,d=c+1;
                    if((x+z)%2)p.indices.insert(p.indices.end(),{a,c,b,b,c,d});
                    else p.indices.insert(p.indices.end(),{a,c,d,a,d,b});
                }
            }
            b.count=GLsizei(p.indices.size()-b.start);
            b.center={(bx+n/2)*step,(hi+lo)/2,(bz+n/2)*step};
            b.radius=simd_length(V3{n*.5f*step,(hi-lo)*.5f,n*.5f*step});
            patches.push_back(b);
        }
        auto buffers=upload(p,false,atlas);
        for(size_t i=first;i<patches.size();++i){
            auto& b=patches[i];b.v=buffers.v;b.i=buffers.i;b.tex=atlas;
        }
    }
    if(t.waterLevel>*std::min_element(t.heights.begin(),t.heights.end())){
        const auto& script=m.levelRender.waterScript;
        // Some dry or frozen levels define a physical water plane below
        // the ground without creating a rendered surface.
        if(script.empty())return;
        water=WaterAppearance::load(script);
        if(water.layer1.empty())return;
        water.resolveTextures(m.assets,t.prefix);
        MeshPart p;p.lighting=false;
        for(float z:{-1.f,2.f})for(float x:{-1.f,2.f}){
            float u=x*t.worldSize,v=z*t.worldSize;
            p.vertices.push_back({{u,t.waterLevel,v},{0,1,0},{u/24,v/24}});
        }
        p.indices={0,2,3,0,3,1};
        sea=upload(p,false,texture(water.layer1));
    }
}
Renderer::Renderer(Match& state,const Progress& progress):m(state){
    // Bound speculative uploads per graphics context, including mipmaps.
    const long memoryPages=sysconf(_SC_PHYS_PAGES),pageBytes=sysconf(_SC_PAGESIZE);
    if(memoryPages>0&&pageBytes>0)
        warmBudget=std::min<uint64_t>(96ull<<20,uint64_t(memoryPages)*pageBytes/96u);
    progress(7);
    auto version=reinterpret_cast<const char*>(glGetString(GL_VERSION));
    vehicleArrays=version&&std::strstr(version,"OpenGL ES 3.");
    auto link=[&](bool arrays){
        const std::string prefix=arrays?"#version 300 es\n":"";
        GLuint id=glCreateProgram();
        try{
            for(auto type:{GL_VERTEX_SHADER,GL_FRAGMENT_SHADER}){
                auto sh=shader(type,(prefix+(type==GL_VERTEX_SHADER?vs:fs)).c_str());
                glAttachShader(id,sh);glDeleteShader(sh);
            }
            int idx=0;
            for(auto a:{"aPos","aNormal","aUv","aOffset","aColor"}){
                glEnableVertexAttribArray(idx);glBindAttribLocation(id,idx++,a);
            }
            glLinkProgram(id);
            GLint linked=0;glGetProgramiv(id,GL_LINK_STATUS,&linked);
            if(!linked){char msg[1024]{};glGetProgramInfoLog(id,sizeof(msg),nullptr,msg);throw std::runtime_error(msg);}
        }catch(...){glDeleteProgram(id);throw;}
        return id;
    };
    // The same material shader handles one instance or an ordered run,
    // including alpha, fog, coverage, lighting and depth. Keep the scalar
    // path on ES 2 devices and drivers rejecting the uniform array.
    if(vehicleArrays)try{program=link(true);instanceMatrices=true;}
    catch(const std::exception& e){LOGI("Vehicle instance matrices unavailable: %s",e.what());}
    if(!instanceMatrices)program=link(false);
    glUseProgram(program);
    auto loc=[&](auto name){return glGetUniformLocation(program,name);};
    if(instanceMatrices)poseRange=loc("uPoseRange");
    model=loc(instanceMatrices?"uModels[0]":"uModel");view=loc("uView");projection=loc("uProj");mode=loc("uMode");
    fogRange=loc("uFog");fogColor=loc("uFogColor");light=loc("uSun");
    right=loc("uRight");up=loc("uUp");clock=loc("uTime");waterTint=loc("uWater");
    cloudUV=loc("uCloudUV");
    glUniform1i(loc("uDiffuse"),0);glUniform1i(loc("uDetail"),1);
    glUniform1i(loc("uObjectLightmaps"),3);
    lightRectUniform=loc("uLightRect");
    glUniform4fv(lightRectUniform,1,noLightRect.data());
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glDisableVertexAttribArray(4);
    glVertexAttrib4f(4,1,1,1,1);
    glGenBuffers(1,&streamV);glGenBuffers(1,&streamI);
    spriteQuads=quadIndices();
    glActiveTexture(GL_TEXTURE0);
    white=pixels({1,1,{255,255,255,255}},false,1);
    auto& t=m.terrain;
    fog=m.levelRender.fog;
    lighting=m.levelRender.lighting;
    sky=SkyAppearance::load(m.assets,t.prefix);
    buildGround();
    if(vehicleArrays)openActors();
    auto extensions=reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    wideIndices=(version&&std::strstr(version,"OpenGL ES 3."))||
        (extensions&&std::strstr(extensions,"GL_OES_element_index_uint"));
    buildScenery();
    if(m.bots&&m.bots->botCount()>=128){
        // Only preload selectable kits. Optional mod items still take the
        // ordinary lazy path if their definitions are unavailable here.
        for(const auto& [team,kits]:m.kits.teams)for(const auto& [slot,entry]:kits){
            auto it=m.inventory.kits.find(canonical(entry.objectTemplate));
            if(it==m.inventory.kits.end())continue;
            auto& kit=it->second;
            try{
                auto& visual=worn[kit.name];
                if(!visual)visual=std::make_unique<SoldierKitVisualModel>(m.assets,kit);
                for(auto& part:visual->parts)for(auto& section:part.geometry.parts)texture(section.texture);
                for(auto& [id,key]:kit.items){
                    auto item=m.items.find(key);
                    if(item==m.items.end())continue;
                    auto& model=botItems[key];
                    if(!model)model=std::make_unique<HandheldModel>(m.assets,item->second->definition,m.animations.definitions);
                    for(auto& [node,mesh]:model->geometry)for(auto& part:mesh.parts)texture(part.texture);
                }
            }catch(const std::exception& e){LOGI("Optional kit preload: %s",e.what());}
        }
    }
    progress(8);
    for(auto& point:m.conquest.points)
        flags.push_back(std::make_unique<ConquestFlagModel>(m.assets,m.vehicles,point.name,m.animations.definitions));
    for(const auto& d:m.conquest.bases)captureModels.push_back({
        std::make_unique<ConquestFlagModel>(m.assets,m.vehicles,d.base,m.animations.definitions),
        std::make_unique<ConquestFlagModel>(m.assets,m.vehicles,d.flag,m.animations.definitions)});
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,detail);glActiveTexture(GL_TEXTURE0);
    glEnable(GL_DEPTH_TEST);glDepthFunc(GL_LEQUAL);
    vec(light,simd_normalize(lighting.sunDirection));
    vec(fogColor,fog.color);
    vec(waterTint,water.deep);
    glClearColor(fog.color.x,fog.color.y,fog.color.z,1);
    demand(glGetError()==GL_NO_ERROR,"OpenGL initialization failed");
}

// The occupied branch can contain a real three-dimensional cockpit, an
// inset window, or neither. Only the framed near surfaces receive their own
// depth buffer. The outer cab, distant view and other seats stay in the world.
bool Renderer::queuePanel(const Mesh& geo,M4 pose,V3 scale,bool instrument){
    if(panelChecks==panels.size())panels.emplace_back();
    auto& panel=panels[panelChecks++];
    for(size_t i=0;i<3;++i)pose.columns[i]*=scale[i];
    const auto& local=pose;
    bool sample=panel.mesh!=&geo||panel.x!=tanX||panel.y!=tanY;
    for(int i=0;!sample&&i<4;++i){
        const V3 d=local.columns[i].xyz-panel.sample.columns[i].xyz;
        sample=simd_dot(d,d)>.000009f;
    }
    if(sample){
        panel.mesh=&geo;panel.sample=local;panel.x=tanX;panel.y=tanY;
        const auto binding=m.vehicles.componentBinding;
        panel.frame=vehicleViewFrame(geo,local,tanY,tanX,binding&&binding("","","eyepiece"));
    }
    // A distance selector with an empty far branch explicitly selects
    // this instrument at the current eye. Its ring, scale or needle may be
    // a separate mesh. Only extend the edges of an actual enclosing frame.
    panel.queued=panel.frame||instrument;
    if(!panel.queued)return false;
    panel.pose=pose;
    ++panelDraws;
    submittedParts+=geo.parts.size();
    return true;
}
const Renderer::PanelSurface& Renderer::panelBatch(const MeshPart& part){
    auto [it,added]=panelBatches.try_emplace(&part);
    if(!added)return it->second;
    auto& batch=it->second.batch;
    auto [where,fresh]=panelTextures.try_emplace(part.texture);
    auto& material=where->second;
    if(fresh&&!part.texture.empty()){
        try{
            FrameWorkers::Scope decode(m.workers);
            auto bytes=m.assets.read(part.texture);
            bool dds=bytes.size()>=4&&!std::memcmp(bytes.data(),"DDS ",4);
            auto image=dds?decodeDDS(bytes):decodeMenuTGA(bytes);
            // Thin markings are often an opaque material with a binary
            // cutout. The filtered alpha is actual subpixel coverage. Treating
            // every nonzero mip texel as solid closes up text and fine lines.
            size_t empty=0;
            for(size_t i=3;i<image.rgba.size();i+=4)empty+=image.rgba[i]==0;
            material.coverage=empty>image.rgba.size()/8;
            auto existing=textures.find(part.texture);
            if(existing!=textures.end()&&image.width<=512&&image.height<=512)
                material.id=existing->second;
            else{
                lastTex=0;
                material.id=pixels(std::move(image),true,2048);
            }
        }catch(const std::exception& e){LOGI("View texture %s - %s",part.texture.c_str(),e.what());}
    }
    batch=upload(part,false,material.id?material.id:white);
    if(material.coverage&&part.alphaTest&&part.alphaTestRef==0)batch.blend=true;
    if(batch.blend&&!part.vertices.empty()){
        auto lo=part.vertices.front().position,hi=lo;
        for(auto& v:part.vertices){lo=simd_min(lo,v.position);hi=simd_max(hi,v.position);}
        it->second.center=(lo+hi)*.5f;
    }
    return it->second;
}
void Renderer::drawPanels(){
    if(!panelDraws)return;
    // As for first person hands, finish all world, glass and particle passes
    // first. Keep the actual scene projection and the panel's own depth test.
    raster();
    glClear(GL_DEPTH_BUFFER_BIT);
    glFrontFace(GL_CW);glCullFace(GL_BACK);
    setVehicleEyeSpace(true);
    vehiclePass=true;
    auto surface=[&](const Panel& panel,const MeshPart& part,const Batch& batch){
        if(batch.blend&&!part.transparent)++panelMasks;
        draw(batch,panel.pose);
        if(&part==panel.frame.material&&!panel.frame.sides.indices.empty()){
            auto sides=upload(panel.frame.sides,true,batch.tex);
            sides.blend=batch.blend;
            draw(sides,panel.pose);
            ++panelSides;
        }
    };
    // A gauge's glass may be on the dashboard while its indicator is a
    // separate moving object. Order the translucent parts of the entire
    // station in eye space. Retain the authored depth flags and tie order.
    panelLayers.clear();panelOrder.clear();
    for(size_t k=0;k<panelChecks;++k){
        auto& panel=panels[k];
        if(!panel.queued)continue;
        for(auto& part:panel.mesh->parts){
            const auto& item=panelBatch(part);
            if(!item.batch.blend){surface(panel,part,item.batch);continue;}
            const auto p=originalTransformPoint(panel.pose,item.center);
            const float z=originalTransformPoint(eyeMotion,p).z;
            panelOrder.push_back({std::isfinite(z)?z:0.f,uint32_t(panelLayers.size())});
            panelLayers.push_back({&panel,&part,&item.batch});
        }
    }
    std::sort(panelOrder.begin(),panelOrder.end());
    for(const auto& idx:panelOrder){
        auto& item=panelLayers[idx.ordinal];
        surface(*item.panel,*item.part,*item.batch);
    }
    bindVehicleArray(0);vehiclePass=false;
    setVehicleEyeSpace(false);
    raster();
}

void Renderer::setVehicleEyeSpace(bool local){
    if(eyeSpace==local)return;
    if(vehicleRun.collecting)flushVehicleRun();
    eyeSpace=local;
    // Rigid near geometry shares the panel's unshaken eye coordinates.
    // Only the current camera motion remains in the view matrix.
    if(local){
        eyeMotion=originalRigidInverse(m.world->vehicleFrameShake());
        const auto base=originalMatrixMultiply(eyeMotion,camera);
        matrix(view,eyeMotion);
        vec(right,V3{1,0,0});vec(up,V3{0,1,0});
        vec(light,originalTransformDirection(originalRigidInverse(base),simd_normalize(lighting.sunDirection)));
    }else{
        matrix(view,originalRigidInverse(camera));
        vec(right,camera.columns[0].xyz);vec(up,camera.columns[1].xyz);
        vec(light,simd_normalize(lighting.sunDirection));
    }
}

void Renderer::setVehicleNear(float z){
    if(z==currentNear)return;
    if(vehicleRun.collecting)flushVehicleRun();
    currentNear=z;
    // Map the new endpoint back to its existing scene depth. Preserve the
    // depth order against terrain and deferred transparent geometry.
    const float end=far+120.f;
    const float depth=end/(end-sceneNear)*(1.f-sceneNear/z);
    glDepthRangef(depth,1.f);
    matrix(projection,projectionMatrix(tanX/tanY,2*std::atan(tanY),z,end));
}
void Renderer::drawOwnParts(){
    // The observation eye of a two-position sight can be just behind
    // the gun shield even when no cockpit panel is attached. Use the
    // render-view plane for the carrier here. A close sight or a single
    // eye can rely on the rim and weapon geometry in the near pass.
    const auto& world=*m.world;
    const bool observation=world.offsetSeatView()&&!world.usesOutsideHud()&&
                           simd_length_squared(world.seatViewOffset())>
                               originalRenderViewNearPlane*originalRenderViewNearPlane;
    const float bodyNear=panelDraws||observation?originalRenderViewNearPlane:sceneNear;
    for(auto& part:ownParts){
        // Exterior billboards can face into the window. Map vegetation,
        // other vehicles, open cabs and external views stay in world space.
        if(panelDraws&&part.foliage)continue;
        setVehicleNear(part.cabin?sceneNear:bodyNear);
        bool local=false;
        if(panelDraws&&part.node!=SIZE_MAX){
            // Use the oriented mesh bounds to avoid walking the whole
            // hierarchy for wheels or distant subassemblies.
            const auto& box=part.mesh->bounds;
            const auto a=box.minimum*part.scale,b=box.maximum*part.scale;
            const V3 delta=eye-part.pose.columns[3].xyz;
            V3 p{};
            for(int i=0;i<3;++i)p[i]=simd_dot(delta,part.pose.columns[i].xyz);
            const auto gap=p-simd_min(simd_max(a,b),simd_max(simd_min(a,b),p));
            local=simd_dot(gap,gap)<=1.f;
        }
        setVehicleEyeSpace(local);
        auto pose=local?m.world->vehicleEyeSpace(part.node,matrix_identity_float4x4):part.pose;
        mesh(*part.mesh,pose,part.scale,part.dynamic,0,part.prepared);
    }
    setVehicleEyeSpace(false);
    setVehicleNear(sceneNear);
    ownParts.clear();
}
const Mesh* Renderer::findVehicleMesh(const std::string& name)const{
    if(name.empty())return nullptr;
    if(auto i=m.vehicles.meshes.find(name);i!=m.vehicles.meshes.end())return &i->second;
    if(auto i=m.weapons.meshes.find(name);i!=m.weapons.meshes.end())return &i->second;
    return nullptr;
}
void Renderer::releaseVehiclePlan(VehiclePlan& plan){
    // A newly spawned instance gets fresh animated geometry, even when its
    // template and the address of a recycled vertex array are unchanged.
    for(auto& belt:plan.belts)for(auto& b:belt.parts){
        if(b.vao)glDeleteVertexArrays(1,&b.vao);
        if(b.i)glDeleteBuffers(1,&b.i);
        if(b.v)glDeleteBuffers(1,&b.v);
    }
    plan={};
}
void Renderer::buildVehiclePlan(VehiclePlan& plan,size_t id){
    if(plan.source)releaseVehiclePlan(plan);
    auto& w=*m.world;
    const auto& model=w.modelDefinition(id);
    const auto& index=w.dynamics(id).graph.modelIndex;
    const auto* rig=id<m.rigs.size()&&m.rigs[id].model==&model?&m.rigs[id]:nullptr;
    plan.source=&model;plan.rig=rig?rig->model:nullptr;plan.firstTick=w.frames();
    // Only resolve immutable branches here. The actual transforms, live
    // flags, animations, occupancy, damage and selected LOD stay per frame.
    for(size_t n=0;n<model.nodes.size();++n){
        const auto& node=model.nodes[n];
        if(node.mesh.empty()&&node.seatedMesh.empty()&&node.seatedParts.empty())continue;
        bool hidden=false;
        for(auto& a:model.engineRender)if(index.contains(a.lodNode,n))hidden=true;
        for(auto& a:model.distanceRender)if(!a.levels.empty()&&!a.retainNearTree&&index.contains(a.lodNode,n))hidden=true;
        if(hidden)continue;
        if(rig&&std::find(rig->contactVisuals.begin(),rig->contactVisuals.end(),n)!=rig->contactVisuals.end())continue;
        const auto* geo=findVehicleMesh(node.mesh);
        const auto* bounds=geo?&geometryBoxes.try_emplace(geo,*geo).first->second:nullptr;
        size_t belt=SIZE_MAX;
        if(rig)if(auto t=rig->tracks.find(n);t!=rig->tracks.end()){
            belt=plan.belts.size();
            plan.belts.emplace_back().source=t->second.get();
        }
        const bool dummy=node.authoredChildIndex<0&&node.parent>=0&&model.nodes[node.parent].type=="firearms";
        plan.nodes.push_back({n,index.controlOwner(n).value_or(SIZE_MAX),geo,bounds,belt,dummy,index.hasSeatedAncestor(n,true)});
    }
}
void Renderer::prepareBelt(BeltCache& cache){
    const auto& track=*cache.source;
    if(cache.parts.empty()){
        cache.parts.reserve(track.mesh.parts.size());
        for(const auto& part:track.mesh.parts)cache.parts.push_back(upload(part,false));
    }else if(cache.vertices!=track.vertexRevision){
        // Topology stays fixed throughout the track lifetime. A moving belt
        // changes only vertex data, and a hidden belt needs no GPU transfer.
        for(size_t i=0;i<cache.parts.size();++i){
            const auto& b=cache.parts[i];
            if(!b.count)continue;
            packVertices(track.mesh.parts[i]);
            glBindBuffer(GL_ARRAY_BUFFER,b.v);lastV=0;
            glBufferData(GL_ARRAY_BUFFER,stream.size()*sizeof(float),stream.data(),GL_STREAM_DRAW);
        }
    }
    cache.vertices=track.vertexRevision;
}
size_t Renderer::distanceLevel(size_t i,const VehicleDistanceRender& lod)const{
    auto& graph=m.world->dynamics(i).graph;
    // Some inset instruments select an empty far branch by distance to
    // the viewing station. Their optical shell encloses a much larger
    // sphere than the switching distance. Never use that sphere to pull
    // the scope into a different viewing position.
    const auto binding=graph.model.componentBinding;
    if(!lod.nearInstrument&&binding&&vehicleDistanceInteriorLeaf(lod,0)&&!lod.squaredDistances.empty()&&
       lod.squaredDistances.back()<=1.f&&binding(graph.model.name.c_str(),
           graph.model.nodes[lod.lodNode].name.c_str(),"eyepiece")){
        const auto position=graph.nodes[lod.lodNode]->object.worldPosition();
        const float f=m.world->driving()?m.vehicleFov:m.fov;
        const float v=simd_length_squared(eye-position)*(f*f);
        return size_t(std::lower_bound(lod.squaredDistances.begin(),lod.squaredDistances.end(),v)-lod.squaredDistances.begin());
    }
    ObjectDistanceLodServices services;
    services.cameraPosition=[&]{return eye;};
    services.distanceFactor=[]{return 1.f;};
    services.renderView=[&]{return std::function<float()>{[&]{return m.world->driving()?m.vehicleFov:m.fov;}};};
    if(lod.nearInstrument){
        // The draw pass enables distance comparison. Do not mutate the
        // forced-high-detail graph shared with collision queries.
        CollisionTraversalContext view;
        view.comparisonLodValue=1;
        return originalDistCompare2LodLevel(graph.nodes[lod.lodNode]->object,lod.squaredDistances,
                                            services,view,false,false);
    }
    return originalDistanceLodLevel(graph.nodes[lod.lodNode]->object,lod.squaredDistances,services,graph.context);
}

FrameWorkers::Batch Renderer::prepareVehicleFrame(){
    auto& w=*m.world;
    if(vehiclePlans.size()<w.modelCount())vehiclePlans.resize(w.modelCount());
    // Split only expensive views. While these tests run the owner can
    // resolve vehicle materials, lifetime and LOD independently.
    const bool largeScene=scenery.size()>=3072&&m.workers.allows(FrameWorkers::Stage::Scenery);
    sceneVisibility.resize(largeScene?scenery.size():0);
    auto sceneCheck=m.workers.start(FrameWorkers::Stage::Scenery,sceneVisibility.size(),128,
        unsigned(1+scenery.size()/8192),[this](size_t first,size_t last){
            for(size_t i=first;i<last;++i)
                sceneVisibility[i]=m.scene.instances[i].moving||visible(scenery[i].center,scenery[i].radius);
        });
    const auto driven=w.drivenModel();
    vehicleRanges.clear();
    size_t begin=0,weight=0,items=0;
    // Finish catalogue lookups, LOD selection and cache lifetime changes
    // on the GL owner before publishing any pointers to the workers.
    for(size_t i=0;i<w.modelCount();++i){
        auto& plan=vehiclePlans[i];
        plan.prepared=false;
        if(w.modelRemoved(i)){
            if(plan.source)releaseVehiclePlan(plan);
            continue;
        }
        const auto& v=w.modelDefinition(i);
        if(v.nodes.empty())continue;
        const auto* rig=i<m.rigs.size()&&m.rigs[i].model==&v?&v:nullptr;
        if(plan.source!=&v||plan.rig!=rig)buildVehiclePlan(plan,i);
        plan.wrecks.clear();plan.omitted.clear();
        const auto& index=w.dynamics(i).graph.modelIndex;
        for(const auto& a:v.destroyedRender)if(w.modelDestroyed(i,a.armorNode))plan.wrecks.push_back(a.lodNode);
        for(const auto& lod:v.distanceRender){
            if(!lod.levels.empty()&&!lod.retainNearTree)continue;
            if(std::any_of(plan.wrecks.begin(),plan.wrecks.end(),
                    [&](size_t root){return index.contains(root,lod.lodNode);}))continue;
            if(distanceLevel(i,lod)!=0)plan.omitted.push_back(lod.lodNode);
        }
        if(driven!=i)weight+=plan.nodes.size();
        if(weight>=96){
            vehicleRanges.push_back({begin,i+1});begin=i+1;items+=weight;weight=0;
        }
    }
    if(weight)vehicleRanges.push_back({begin,w.modelCount()});
    items+=weight;
    sceneCheck.join();
    if(items<384||vehicleRanges.size()<2||!m.workers.allows(FrameWorkers::Stage::Vehicle)||!m.workers.capacity())return {};
    return m.workers.start(FrameWorkers::Stage::Vehicle,vehicleRanges.size(),1,
        unsigned(std::min<size_t>(FrameWorkers::maxHelpers,1+items/1280)),[this,driven](size_t a,size_t b){
            for(size_t k=a;k<b;++k){
                const auto range=vehicleRanges[k];
                for(size_t i=range.first;i<range.last;++i)
                    if(i!=driven&&vehiclePlans[i].source)prepareExterior(i);
            }
        });
}

void Renderer::prepareExterior(size_t i){
    auto& plan=vehiclePlans[i];
    auto& graph=m.world->dynamics(i).graph;
    const auto& model=*plan.source;
    const auto& index=graph.modelIndex;
    plan.visible.clear();
    // worldTransform lazily updates pose caches. Each task owns complete
    // graphs, never individual siblings. A non-local parent chain must be
    // evaluated by the original ordered path after the join.
    auto local=[&](size_t n){
        for(;;){
            const auto& object=graph.nodes[n]->object;
            if((object.flags&(ObjectNode::poseDirty|ObjectNode::absoluteMode))!=ObjectNode::poseDirty)return true;
            const auto parent=model.nodes[n].parent;
            if(parent<0||size_t(parent)>=n||object.parent!=&graph.nodes[parent]->object)return false;
            n=size_t(parent);
        }
    };
    for(const auto& part:plan.nodes){
        const size_t n=part.index;
        const auto flags=graph.nodes[n]->object.flags;
        if(!(flags&2)||(part.hiddenDummy&&(flags&1)))continue;
        auto covers=[&](size_t root){return index.contains(root,n);};
        if(std::any_of(plan.wrecks.begin(),plan.wrecks.end(),covers)||
           std::any_of(plan.omitted.begin(),plan.omitted.end(),covers))continue;
        if(!local(n))return;
        const auto& node=model.nodes[n];
        if(part.belt!=SIZE_MAX){
            auto& cache=plan.belts[part.belt];
            const auto& track=*cache.source;
            const auto pose=graph.nodes[n]->object.worldTransform();
            if(!cache.bounds||cache.pose!=track.poseRevision){
                cache.bounds.emplace(track.mesh);
                cache.pose=track.poseRevision;
            }
            if(volume.intersects(*cache.bounds,pose,node.meshScale))plan.visible.push_back({&part,pose});
        }else{
            if(i<m.rigs.size()){
                const auto& rig=m.rigs[i];
                const auto source=rig.wheelSource(n);
                if(source!=n&&!local(source))return;
                if(source<rig.lift.size()&&rig.lift[source]>0&&
                   (node.parent<0||!local(size_t(node.parent))))return;
            }
            const auto pose=m.vehicleVisualWorld(i,n);
            if(part.mesh&&volume.intersects(*part.bounds,pose,node.meshScale))plan.visible.push_back({&part,pose});
        }
    }
    plan.prepared=true;
}

const Mesh* Renderer::scriptPose(unsigned channel,uint64_t owner,const void* source,
        const Mesh& base,const std::string& skin,const ScriptedBundlePlayer::Properties* binding,
        uint32_t activation,std::optional<uint32_t> age,SceneryAnimation* group,size_t placement){
    if(!binding)return nullptr;
    auto& slot=group&&placement<group->prepared.size()?group->prepared[placement]:
        scripted[{channel,owner,source}];
    const bool restart=slot.lastFrame&&slot.lastFrame+1<visualFrame;
    const bool start=!slot.lastFrame||restart||slot.activation!=activation;
    slot.lastFrame=visualFrame;
    try{
        if(start){
            slot.firstTick=m.world->frames();slot.activation=activation;
            const auto seed=uint32_t(owner^activation);
            auto create=[&]{return std::make_unique<ScriptedBundlePlayer>(
                m.assets,m.animations.definitions,base,skin,*binding,seed);};
            if(slot.player&&group){
                if(restart)slot.player->restart(*group->prototype);
            }else if(group&&group->instances>1){
                // Share only the decoded binding and clip cache. Every placement
                // has its own skeleton, vertices, transition clock and RNG.
                if(!group->prototype)group->prototype=create();
                slot.player=std::make_unique<ScriptedBundlePlayer>(*group->prototype,seed);
            }else slot.player=create();
        }
        if(slot.player)return &slot.player->sample(age.value_or(m.world->frames()-slot.firstTick));
    }catch(const std::bad_alloc&){throw;}
    catch(const std::exception& e){
        LOGI("Template animation %s: %s",skin.c_str(),e.what());
        slot.player.reset();
    }
    return nullptr;
}
void Renderer::vehicles(int height){
    auto& w=*m.world;
    vehiclePass=true;engineOrigins.clear();vehicleLayers.clear();
    vehicleInstances=vehicleCalls=0;
    vehicleRun.collecting=vehicleInstancing&&instanceMatrices;
    vehicleDraws.assign(w.modelCount(),0);
    submittedParts=0;panelChecks=panelDraws=panelSides=panelMasks=0;
    glFrontFace(GL_CW);glCullFace(GL_BACK);
    bool ownView=false,offsetView=false;
    ownParts.clear();
    auto drawRigid=[this](const Mesh& geo,const M4& pose,V3 scale,int pass,const VisualBox* bounds){
        const auto& box=bounds?*bounds:geometryBoxes.try_emplace(&geo,geo).first->second;
        if(volume.intersects(box,pose,scale))mesh(geo,pose,scale,false,pass);
    };
    // Death and swaps leave independent roots in the shared pickup grid.
    // Only the immutable mesh belongs to the match catalogue. Re-read the
    // live transform each frame, even after the original soldier despawns.
    w.visitDroppedSoldierKits([&](const SoldierDroppedKitVisual& drop){
        const auto& geo=drop.definition->worldGeometry;
        if(geo&&!geo->geometry.parts.empty())drawRigid(geo->geometry,drop.world,geo->scale,0,nullptr);
    });
    auto drawNode=[&](const std::string& name,const M4& pose,V3 scale,int pass=0,const M4* cabin=nullptr,
                      size_t node=SIZE_MAX,const VehicleDrawNode* item=nullptr,bool instrument=false){
        const Mesh* geo=item?item->mesh:findVehicleMesh(name);
        if(!geo)return;
        if(cabin){
            if(queuePanel(*geo,*cabin,scale,instrument))return;
            // A clean outside-HUD view may share a model with the ordinary
            // cab. Only a real second viewing frame belongs at the new eye.
            if(offsetView)return;
        }
        if(ownView){
            const bool foliage=!cabin&&name.size()>=3&&name.compare(name.size()-3,3,".tm")==0;
            ownParts.push_back({geo,pose,scale,cabin!=nullptr,foliage,false,node});return;
        }
        drawRigid(*geo,pose,scale,pass,item?item->bounds:nullptr);
    };
    auto drawAnimated=[&](const std::vector<VehicleNode>& nodes,size_t n,const M4& pose,
                          unsigned channel,uint64_t owner,uint32_t activation,std::optional<uint32_t> age,int pass=0){
        const auto& node=nodes[n];
        if(node.animatedSkin.empty())return false;
        const auto* base=findVehicleMesh(node.mesh);
        if(!base)return false;
        const auto* geo=scriptPose(channel,owner,&node,*base,node.animatedSkin,
            ScriptedBundlePlayer::binding(nodes,n),activation,age);
        if(!geo)return false;
        if(ownView)ownParts.push_back({geo,pose,node.meshScale,false,false,true,SIZE_MAX});
        else mesh(*geo,pose,node.meshScale,true,pass);
        return true;
    };
    const auto driven=w.drivenModel();
    const auto occupiedNode=w.occupiedControlNode().value_or(SIZE_MAX);
    for(size_t i=0;i<w.modelCount();i++){
        auto& plan=vehiclePlans[i];
        if(w.modelRemoved(i))continue;
        const auto& v=w.modelDefinition(i);
        const bool aboard=driven==i&&!w.modelDestroyed(i);
        const bool own=aboard&&w.firstPersonVehicleCamera();
        ownView=own;
        offsetView=own&&w.usesOutsideHud();
        // A small eye movement on an open weapon can lift the eye off
        // the iron sights without moving it outside the weapon. Retain
        // the original moving gun from this eye, including its depth test.
        if(offsetView&&w.offsetSeatView()&&occupiedNode<v.nodes.size()&&
           simd_length_squared(w.seatViewOffset())<=.01f&&v.componentBinding&&
           v.componentBinding(v.name.c_str(),v.nodes[occupiedNode].name.c_str(),"eyepiece")){
            auto& tree=w.dynamics(i).graph.modelIndex;
            for(size_t n=occupiedNode;n<v.nodes.size()&&tree.contains(occupiedNode,n);++n){
                if(v.nodes[n].type=="firearms"&&tree.controlOwner(n)==occupiedNode){
                    offsetView=false;break;
                }
            }
        }
        auto drawCabin=[&](const std::string& name,size_t anchor,const M4& relative,V3 scale,bool instrument=false){
            if(name.empty())return;
            const auto local=w.vehicleEyeSpace(anchor,relative);
            drawNode(name,w.modelWorld(i,anchor)*relative,scale,0,&local,SIZE_MAX,nullptr,instrument);
        };
        if(offsetView&&!w.offsetSeatView())continue;
        // Large decks and remote child nodes can be visible with the root
        // behind the camera. Each actual draw is tested in its own live pose.
        if(v.nodes.empty())continue;
        size_t firstPart=submittedParts;
        auto& graph=w.dynamics(i).graph;
        auto& index=graph.modelIndex;
        auto wreck=[&](size_t n){
            for(auto root:plan.wrecks)if(index.contains(root,n))return true;
            return false;
        };
        const auto& omittedTrees=plan.omitted;
        auto clipped=[&](size_t n){
            for(auto root:omittedTrees)if(index.contains(root,n))return true;
            return false;
        };
        // A held instrument can have its own PCO and an absolute (gravity
        // aligned) spawn offset. Its glass, bubble, and housing must share
        // the selected station's depth test. Never pull a detached object
        // or a deck load into that pass.
        bool instrumentRoot=false;
        const auto& mount=v.spawnPlacement;
        if(!own&&driven&&w.firstPersonVehicleCamera()&&mount&&v.componentBinding&&
           !v.nodes.front().mesh.empty()&&w.dynamics(i).heldBy==&w.dynamics(*driven)&&
           (graph.nodes.front()->object.flags&3)==2&&!wreck(0)&&!clipped(0)&&
           v.componentBinding(v.name.c_str(),v.nodes.front().mesh.c_str(),"viewinstrument")&&
           w.dynamics(*driven).graph.modelIndex.controlOwner(mount->parentNode)==occupiedNode){
            auto relative=mount->relative;
            auto parent=w.modelWorld(*driven,mount->parentNode);
            relative.columns[3].xyz+=originalTransformDirection(originalRigidInverse(parent),mount->spawnOffset);
            const auto local=w.vehicleEyeSpace(mount->parentNode,relative);
            if(local.columns[3].z>0&&simd_length_squared(local.columns[3].xyz)<1.f){
                if(auto* geo=findVehicleMesh(v.nodes.front().mesh))
                    instrumentRoot=queuePanel(*geo,local,v.nodes.front().meshScale,true);
            }
        }
        if(plan.prepared){
            // Preserve the existing draw order, counters and transparent queue.
            for(const auto& visible:plan.visible){
                const auto& part=*visible.part;
                if(instrumentRoot&&part.index==0)continue;
                const auto scale=v.nodes[part.index].meshScale;
                if(part.belt!=SIZE_MAX){
                    auto& cache=plan.belts[part.belt];
                    prepareBelt(cache);
                    mesh(cache.source->mesh,visible.pose,scale,true,0,&cache.parts);
                }else if(!drawAnimated(v.nodes,part.index,visible.pose,1,i,plan.firstTick,w.frames()-plan.firstTick))
                    mesh(*part.mesh,visible.pose,scale);
            }
        }else for(const auto& part:plan.nodes){
            const size_t n=part.index;
            if(instrumentRoot&&n==0)continue;
            auto& node=v.nodes[n];
            const auto flags=graph.nodes[n]->object.flags;
            if(!(flags&2)||wreck(n)||clipped(n)||(part.hiddenDummy&&(flags&1)))continue;
            const bool inside=own&&part.owner!=SIZE_MAX&&part.owner==occupiedNode;
            if(inside&&part.seatedAncestor&&w.vehicleInteriorHidesChild(n,m.vehicleFov))continue;
            if(inside&&(node.seatedAlternative||!node.seatedMesh.empty())&&node.parent>=0&&
               w.vehicleInteriorSelected(n,m.vehicleFov)){
                drawCabin(node.seatedMesh,node.parent,node.seatedRelative,node.seatedScale);
                for(auto& attached:node.seatedParts)drawCabin(attached.mesh,node.parent,attached.relative,attached.scale);
            }
            else if(offsetView)continue;
            else if(part.belt!=SIZE_MAX){
                auto& cache=plan.belts[part.belt];
                const auto& track=*cache.source;
                const auto pose=w.modelWorld(i,n);
                if(!own){
                    if(!cache.bounds||cache.pose!=track.poseRevision){
                        cache.bounds.emplace(track.mesh);
                        cache.pose=track.poseRevision;
                    }
                    if(!volume.intersects(*cache.bounds,pose,node.meshScale))continue;
                }
                prepareBelt(cache);
                if(own)ownParts.push_back({&track.mesh,pose,node.meshScale,false,false,true,SIZE_MAX,&cache.parts});
                else mesh(track.mesh,pose,node.meshScale,true,0,&cache.parts);
            }
            else{
                // Preserve the visual suspension correction and independently
                // simulated absolute transforms. All other live local nodes
                // can be composed directly from their common camera ancestor.
                const bool rigid=own&&node.type!="spring"&&!(flags&ObjectNode::absoluteMode)&&
                    !(i<m.rigs.size()&&n<m.rigs[i].lift.size()&&m.rigs[i].lift[n]>0);
                const auto pose=m.vehicleVisualWorld(i,n);
                if(!drawAnimated(v.nodes,n,pose,1,i,plan.firstTick,w.frames()-plan.firstTick))
                    drawNode(node.mesh,pose,node.meshScale,0,nullptr,rigid?n:SIZE_MAX,&part);
            }
        }
        for(auto& a:v.distanceRender){
            if(a.levels.empty()||wreck(a.lodNode))continue;
            if(std::any_of(omittedTrees.begin(),omittedTrees.end(),[&](size_t root){
                return a.lodNode!=root&&index.contains(root,a.lodNode);
            }))continue;
            size_t n=distanceLevel(i,a);
            if(a.retainNearTree&&n==0)continue;
            auto& node=a.levels.at(n);
            const bool cabin=own&&index.controlOwner(a.lodNode)==w.occupiedControlNode()&&vehicleDistanceInteriorLeaf(a,n);
            if(offsetView&&!cabin)continue;
            if(!node.initiallyVisible())continue;
            if(cabin){
                const bool instrument=!a.squaredDistances.empty()&&a.squaredDistances.back()<=1.f&&
                    v.componentBinding&&v.componentBinding(v.name.c_str(),node.name.c_str(),"eyepiece");
                drawCabin(node.mesh,a.lodNode,node.relative,node.meshScale,instrument);
                for(auto& extra:node.seatedParts)drawCabin(extra.mesh,a.lodNode,extra.relative,extra.scale,instrument);
            }else{
                auto parent=w.modelWorld(i,a.lodNode);
                const auto pose=parent*node.relative;
                if(!drawAnimated(a.levels,n,pose,1,i,plan.firstTick,w.frames()-plan.firstTick))
                    drawNode(node.mesh,pose,node.meshScale);
                for(auto& extra:node.seatedParts)drawNode(extra.mesh,parent*extra.relative,extra.scale);
            }
        }
        if(offsetView){
            vehicleDraws[i]=unsigned(submittedParts-firstPart);
            continue;
        }
        for(size_t e=0;e<v.engineRender.size();e++){
            auto& a=v.engineRender[e];
            if(wreck(a.lodNode)||clipped(a.lodNode))continue;
            auto& state=w.dynamics(i).engineVisuals.engines.at(e);
            auto poses=vehicleEngineLevelWorld(a,state,state.selected,w.modelWorld(i,a.lodNode));
            auto& nodes=a.levels.at(state.selected);
            for(size_t j=0;j<nodes.size();j++)if(nodes[j].initiallyVisible()){
                if(nodes[j].type=="effectbundle")for(const auto& effect:m.engineEffects)
                    if(effect.running&&effect.model==i&&effect.visual==e&&effect.level==state.selected&&effect.node==j)
                        engineOrigins[effect.owner]=poses.at(j).columns[3].xyz;
                if(!drawAnimated(nodes,j,poses.at(j),1,i,plan.firstTick,std::nullopt))
                    drawNode(nodes[j].mesh,poses.at(j),nodes[j].meshScale);
            }
        }
        for(auto& a:v.destroyedRender)if(w.modelDestroyed(i,a.armorNode)){
            std::vector<M4> poses;
            for(auto& node:a.nodes){
                auto parent=node.parent<0?w.modelWorld(i,a.lodNode):poses.at(node.parent);
                poses.push_back(parent*node.relative);
                if(node.initiallyVisible()&&!drawAnimated(a.nodes,poses.size()-1,poses.back(),2,i,plan.firstTick,std::nullopt))
                    drawNode(node.mesh,poses.back(),node.meshScale);
            }
        }
        if(own){
            flushVehicleRun();vehicleRun.collecting=false;
            drawOwnParts();
            vehicleRun.collecting=vehicleInstancing&&instanceMatrices;
        }
        vehicleDraws[i]=unsigned(submittedParts-firstPart);
    }
    flushVehicleRun();vehicleRun.collecting=false;
    ownView=false;
    for(const auto& visual:w.weaponDummyVisuals()){
        if(!visual.model)continue;
        auto basis=visual.world;
        auto& offsets=m.overlay.visualOffsets();
        if(visual.mount&&!offsets.empty()){
            auto it=offsets.find(visual.mount->name);
            if(it==offsets.end()&&visual.parent)it=offsets.find(visual.parent->name+"/"+visual.mount->name);
            if(it!=offsets.end()&&visual.node<it->second.size())
                basis.columns[3].xyz=originalTransformPoint(basis,it->second[visual.node]);
        }
        for(const auto& node:visual.model->nodes){
            if(node.mesh.empty())continue;
            auto before=submittedParts;
            drawNode(node.mesh,originalMatrixMultiply(node.model,basis),node.meshScale);
            if(submittedParts>before)++attachmentDraws[3];
        }
    }
    auto shots=[&](const auto& list,bool bot){
        for(auto& s:list){
            auto owner=bot?AiHostedRound::presentationId(s.owner):s.owner;
            if(m.tracers.enabled()&&m.tracers.contains(owner))continue;
            const auto it=m.weapons.projectiles.find(s.projectile);
            if(it==m.weapons.projectiles.end()||it->second.invisible)continue;
            auto root=s.world;
            for(int i=0;i<3;i++)root.columns[i]*=s.scale[i];
            // The optional mod uses a sequence of individual mesh instances
            // as its sight markers. Keep each authored point, depth test,
            // position and material. A subpixel cross section can vanish
            // entirely on mobile or at reduced render resolution.
            if(auto marker=m.previewObjects.find(s.projectile);marker!=m.previewObjects.end()){
                float z=simd_dot(root.columns[3].xyz-eye,camera.columns[2].xyz);
                float minWidth=2.f*z*tanY*std::max(1.65f/540.f,1.5f/float(height));
                float factor=std::clamp(minWidth/marker->second,1.f,48.f);
                root.columns[0]*=factor;root.columns[1]*=factor;
            }
            const auto* trail=m.tracers.material(s.projectile);
            const auto& model=s.variant?*s.variant:it->second.model;
            for(size_t n=0;n<model.nodes.size();++n){
                const auto& node=model.nodes[n];
                const auto pose=root*s.localPose(n,model);
                const int pass=trail&&node.parent<0?(trail->additive?7:9):0;
                if(!drawAnimated(model.nodes,n,pose,3,owner,s.activation,s.ageTicks,pass))
                    drawNode(node.mesh,pose,node.meshScale,pass);
            }
        }
    };
    shots(w.projectileVisuals(),false);
    if(m.bots)shots(m.bots->projectileVisuals(),true);
    if(m.tracers.enabled()){
        m.tracers.collect(tracerDraws,camera,tanY,height,w.frames(),
            [this](int player,const std::string& name,V3 offset){return m.handPoint(player,name,offset,tanY);});
        for(const auto& t:tracerDraws){
            if(visible(.5f*(t.from+t.to),.5f*simd_length(t.to-t.from)+.5f))
                mesh(*t.material->mesh,t.transform,{1,1,1},false,t.material->additive?7:9);
        }
    }
    bindVehicleArray(0);vehiclePass=false;
}

void Renderer::attachments(const VehicleWeaponState& state,const M4& parent,unsigned pass){
    visitVisibleAttachments(state,parent,[&](size_t,const VehicleModel& visual,const M4& root){
        for(const auto& node:visual.nodes){
            if(node.mesh.empty())continue;
            auto it=m.weapons.meshes.find(node.mesh);
            if(it==m.weapons.meshes.end()||it->second.parts.empty())continue;
            const auto pose=originalMatrixMultiply(node.model,root);
            if(pass!=2||!queueActor(it->second,pose,node.meshScale))
                mesh(it->second,pose,node.meshScale);
            ++attachmentDraws[pass];
        }
    });
}
void Renderer::parachute(const SoldierPreview& actor,const SoldierBodyVisualModel& body,bool firstPerson){
    const auto* animation=actor.parachuteAnimation();
    if(!animation||actor.removed()||(actor.state().object.flags&1))return;
    const auto root=actor.state().object.worldTransform();
    for(const auto& child:body.definition.rig->parachute){
        const auto& p=child.part;
        // A child of a Bundle is an independent world model. Only parts
        // directly on the soldier are filtered by its first-person view.
        if(!child.nested&&!soldierVisualPartVisible(p,firstPerson,actor.seated(),0))continue;
        const auto world=originalMatrixMultiply(p.relative,root);
        if(!firstPerson&&!visible(world.columns[3].xyz,14.f))continue;
        if(p.skin.empty()){
            auto it=canopyAttachments.find(p.mesh);
            if(it==canopyAttachments.end())it=canopyAttachments.emplace(p.mesh,loadVehicleMesh(m.assets,p.mesh)).first;
            if(!queueActor(it->second,world,p.scale))mesh(it->second,world,p.scale);
            continue;
        }
        auto& model=canopies[p.name];
        if(!model){
            model=std::make_unique<AnimatedBundleModel>(m.assets,p);
            model->deferSkinUntilDraw=true;
        }
        // Animation clocks belong to each soldier. The renderer immediately
        // copies the sampled bones (or CPU vertices) into this frame's batch.
        model->restoreLocalBindPose();
        model->update(*animation);
        const auto& sk=model->skeleton();
        if(lastSkeleton==&sk)lastSkeleton=nullptr;
        auto& geo=model->geometry;
        if(!queueActor(geo.mesh,world,p.scale,&geo,&sk)){
            geo.update(sk);
            mesh(geo.mesh,world,p.scale,true);
        }
    }
}
void Renderer::occupant(SoldierPreview& actor,const SoldierBodyVisualModel& body,const SoldierInventory* inv,bool local){
    if(actor.removed()||(actor.state().object.flags&1))return;
    auto root=actor.state().object.worldTransform();
    if(!local&&!visible(root.columns[3].xyz,4))return;
    for(const auto& p:body.rigidParts){
        if(!soldierVisualPartVisible(p.definition,false,actor.seated(),0))continue;
        auto pose=root;
        if(!p.definition.boundBone.empty()){
            auto& sk=body.body.skeleton();
            auto index=sk.find(p.definition.boundBone);
            if(index>=0)pose=originalMatrixMultiply(pose,sk.world.at(size_t(index)));
        }
        pose=originalMatrixMultiply(pose,p.definition.relative);
        if(local||!queueActor(*p.mesh,pose,p.definition.scale))mesh(*p.mesh,pose,p.definition.scale);
    }
    for(const auto& p:body.parts){
        if(!soldierVisualPartVisible(p.definition,false,actor.seated(),0))continue;
        if(!local&&queueActor(p.geometry.mesh,root,p.definition.scale,&p.geometry,&body.body.skeleton()))continue;
        if(!local)p.geometry.update(body.body.skeleton());
        mesh(p.geometry.mesh,root,p.definition.scale,true);
    }
    if(body.face&&soldierVisualPartVisible(body.face->definition,false,actor.seated(),0)){
        auto& p=*body.face;
        if(local||!queueActor(p.geometry.mesh,root,p.definition.scale,&p.geometry,&p.skeleton())){
            if(p.deferSkinUntilDraw)p.geometry.update(p.skeleton());
            mesh(p.geometry.mesh,root,p.definition.scale,true);
        }
    }
    if(!inv)return;
    const auto& pose=body.body.skeleton();
    if(auto kit=inv->kit()){
        auto& model=worn[kit->name];
        if(!model)model=std::make_unique<SoldierKitVisualModel>(m.assets,*kit);
        model->update(pose,inv);
        for(auto& p:model->parts)if(p.visible){
            auto pose=root*p.relative;
            if(local||!queueActor(p.geometry,pose,p.scale))mesh(p.geometry,pose,p.scale);
        }
    }
    auto held=inv->selectedItem();
    auto lower=actor.lowerAnimation();
    if(!held||!held->enabled()||held->firearms().hideRemaining()>0||actor.seated()||
       !lower||(lower->flags()&2))return;
    const auto key=canonical(held->definition().name);
    auto it=m.items.find(key);
    if(it==m.items.end())return;
    // A bot's attachment must not sample the local first-person animation
    // or reuse the previous actor's pose when the two carry the same item.
    auto* weapon=it->second.get();
    if(!local){
        if(!actor.worldGridObjectId())return;
        // Render calls consume each pose immediately. Share the immutable
        // meshes by model, then rebind every actor's exact variants and hand.
        const int hand=pose.find("Bip01 R Hand");
        if(hand<0)return;
        auto& visual=botItems[key];
        if(!visual)visual=std::make_unique<HandheldModel>(m.assets,weapon->definition,m.animations.definitions);
        weapon=visual.get();
        weapon->selectChildVariants(held->childVariantNames());
        weapon->update(pose.world.at(hand));
    }
    for(auto& [n,geo]:weapon->geometry){
        if(!weapon->nodeVisible(n,root,eye,m.fov))continue;
        // The item and all its variants have stable mesh indices. A different
        // actor can select another branch without rewriting queued geometry.
        auto ref=it->second->geometry.find(n);
        const auto& def=weapon->definition.nodes[n];
        const bool shared=ref!=it->second->geometry.end()&&it->second->definition.nodes[n].mesh==def.mesh;
        const auto world=root*weapon->transforms[n];
        if(!local&&shared&&queueActor(ref->second,world,def.scale))continue;
        mesh(shared?ref->second:geo,world,def.scale,!shared);
    }
    attachments(held->firearms(),root*weapon->root(),local?1:2);
}
void Renderer::people(){
    if(m.soldier->parachuteOpen()&&m.body)
        parachute(*m.soldier,*m.body,m.soldier->firstPersonAnimation());
    if(!m.soldier->firstPersonAnimation()&&m.world->playerState().alive)
        occupant(*m.soldier,*m.body,m.world->soldierInventory(),true);
    if(!m.bots)return;
    for(auto& life:m.bots->soldierLives()){
        if(!life.body||life.actor->removed())continue;
        if(life.actor->parachuteOpen())parachute(*life.actor,*life.body,false);
        occupant(*life.actor,*life.body,life.owner?life.owner->hand.inventory.get():nullptr,false);
    }
}
// A 30 Hz simulation can move an engine several sprite diameters between
// emissions. Bridge only visible, additive streams from the selected branch.
// Keep detached particles, the animation clocks and random sequence intact.
void Renderer::fillEngineStreams(std::vector<ParticleSprite>& sprites){
    if(engineOrigins.empty()||sprites.empty())return;
    const size_t emitted=sprites.size();
    std::map<uint64_t,std::vector<size_t>> streams;
    for(size_t i=0;i<emitted;++i){
        auto id=sprites[i].streamOwner;
        if(id&&engineOrigins.count(id))streams[id].push_back(i);
    }
    for(auto& [owner,points]:streams){
        const auto start=engineOrigins.at(owner);
        if(!visible(start,12.f))continue;
        std::sort(points.begin(),points.end(),[&](size_t a,size_t b){
            return simd_distance_squared(start,sprites[a].center)<simd_distance_squared(start,sprites[b].center);
        });
        V3 previous=start;
        bool first=true;
        for(size_t index:points){
            const auto sample=sprites[index];
            const float step=.48f*simd_length(sample.offsets[1]-sample.offsets[0]);
            const float gap=simd_distance(previous,sample.center);
            if(!std::isfinite(gap)||!(step>.001f)||gap>32*step)break;
            const unsigned count=unsigned(std::min(16.f,std::ceil(gap/step)));
            for(unsigned k=first?0u:1u;k<count;++k){
                auto copy=sample;copy.center=previous+(sample.center-previous)*(float(k)/count);
                copy.viewDepth=simd_dot(copy.center-eye,camera.columns[2].xyz);
                if(copy.viewDepth>0)sprites.push_back(std::move(copy));
            }
            first=false;previous=sample.center;
        }
    }
    if(sprites.size()!=emitted)std::stable_sort(sprites.begin(),sprites.end(),
        [](const auto& a,const auto& b){return a.viewDepth>b.viewDepth;});
}
float Renderer::muzzleScale(const ParticleMeshVisual& v,const GeometryBounds& bounds,float lensScale){
    // A flat flash drawn before the hands can disappear inside a recessed
    // barrel. Only limit the reduction for a centred disc on a held weapon.
    if(bounds.minimum.z!=bounds.maximum.z)return lensScale;
    auto* weapon=m.selected();
    if(!weapon)return lensScale;
    const auto span=(bounds.maximum-bounds.minimum)*v.scale;
    const float radius=.5f*std::min(float(span.x),float(span.y));
    if(!(radius>0))return lensScale;
    const auto root=m.soldier->state().object.worldTransform();
    for(auto& [node,mesh]:weapon->geometry){
        const auto scale=weapon->definition.nodes[node].scale;
        const auto inverse=originalRigidInverse(root*weapon->transforms[node]);
        const auto point=originalTransformPoint(inverse,v.world.columns[3].xyz);
        const auto a=mesh.bounds.minimum*scale,b=mesh.bounds.maximum*scale;
        const auto axis=originalTransformDirection(inverse,v.world.columns[2].xyz);
        const auto inside=[&](V3 p){return simd::all(p>=simd_min(a,b))&&simd::all(p<=simd_max(a,b));};
        // A sight or sliding bolt near the tip is not a recessed muzzle.
        // Require the mesh to enclose the origin and a full radius ahead.
        if(!inside(point)||!inside(point+axis*(radius*lensScale))||
           !weapon->nodeVisible(node,root,eye,m.fov))continue;
        auto& profile=muzzleProfile;
        // World-to-model conversion varies slightly with map coordinates.
        // Reuse the profile during recoil, but refit for a different barrel.
        if(profile.mesh!=&mesh||simd_length_squared(point-profile.point)>1e-6f||
           simd_length_squared(axis-profile.axis)>1e-6f){
            float extent2=0;
            for(const auto& part:mesh.parts)for(const auto& vertex:part.vertices){
                const auto delta=vertex.position*scale-point;
                const float depth=simd::dot(delta,axis);
                if(depth<0)continue;
                const auto radial=delta-axis*depth;
                extent2=std::max(extent2,simd::dot(radial,radial));
            }
            profile={&mesh,point,axis,std::sqrt(extent2)};
        }
        return std::clamp(profile.radius/radius,lensScale,1.f);
    }
    return lensScale;
}
void Renderer::particlePass(float aspect,int viewportHeight){
    distantSprites=0;
    if(!m.particles)return;
    if(m.particles->hasAttachment()){
        m.world->refreshWeaponVisualPoses();
        m.refreshBotEffects();
    }
    // Effects may be pinned at the far plane by the shader. Reject only
    // complete footprints outside the screen, after all presentation updates.
    ViewVolume effectVolume;
    effectVolume.set(camera,tanX,tanY,std::numeric_limits<float>::max());
    particleMeshPass=true;
    for(auto& v:m.particles->meshes()){
        if(!v.alpha)continue;
        auto it=m.particleData.meshes.find(v.mesh);
        if(it==m.particleData.meshes.end())continue;
        if(v.firstPersonFov<=0){
            const auto& box=geometryBoxes.try_emplace(&it->second,it->second).first->second;
            if(!effectVolume.intersects(box,v.world,v.scale))continue;
        }
        if(v.firstPersonFov>0)matrix(projection,projectionMatrix(aspect,v.firstPersonFov,.05f,far+120));
        auto transform=v.world;
        auto material=m.particleData.meshMaterials.find(v.mesh);
        // Match emissive geometry to the world lens about the effect root.
        // A child emitter can offset a mesh with an off-centre origin. Its
        // offset and vertices must scale together to stay on the muzzle.
        float size=1;
        if(v.firstPersonFov>0&&material!=m.particleData.meshMaterials.end()&&
           std::any_of(material->second.begin(),material->second.end(),[](auto p){return p.additive;}))
            size=std::min(1.f,std::tan(v.firstPersonFov*.5f)/tanY);
        if(size<1.f&&v.attachmentOffset){
            if(simd::all(*v.attachmentOffset==V3{}))size=muzzleScale(v,it->second.bounds,size);
            else transform.columns[3].xyz+=*v.attachmentOffset*(size-1.f);
        }
        for(unsigned a=0;a<3;++a)transform.columns[a]*=v.scale[a]*size;
        glVertexAttrib4f(4,1+v.ambient.x,1+v.ambient.y,1+v.ambient.z,float(v.alpha)/255.f);
        for(size_t i=0;i<it->second.parts.size();++i){
            auto& part=it->second.parts[i];if(part.indices.empty())continue;
            auto [found,added]=cached.try_emplace(&part);
            if(added)found->second=upload(part,false);
            Batch drawPart=found->second;
            if(material!=m.particleData.meshMaterials.end()&&i<material->second.size()){
                auto& state=material->second[i];
                drawPart.additive=part.transparent&&state.additive;
                drawPart.cutoff=state.alphaTestRef;
            }
            drawPart.blend=part.transparent||v.alpha<255;
            // Mesh particles precede sprites. Keep the opaque world's depth
            // test, but translucent particles must not cut a hole in smoke,
            // fire, or other effects drawn later in the same pass.
            if(drawPart.blend)drawPart.depthWrite=false;
            draw(drawPart,transform);
        }
        if(v.firstPersonFov>0)matrix(projection,projectionMatrix(aspect,2*std::atan(tanY),sceneNear,far+120));
    }
    glVertexAttrib4f(4,1,1,1,1);particleMeshPass=false;raster();
    FrameWorkers::Scope projectionJobs(m.workers);
    auto sprites=m.particles->sprites(camera);
    fillEngineStreams(sprites);
    m.world->appendImportedBlastSprites(sprites,camera);
    m.weather.append(sprites,camera,tanX,tanY,viewportHeight);
    if(sprites.empty())return;
    struct Run {GLuint id;GLenum src,dst;GLint first,count;bool distant,soft;float cutoff;};
    constexpr int spriteStride=12;
    std::vector<Run> runs;
    stream.clear();
    const float axisScale=std::max(simd_length(camera.columns[0].xyz),simd_length(camera.columns[1].xyz));
    for(auto& s:sprites){
        // The four corners can be asymmetric or rotated. Leave distant
        // sprites to their own range and minimum-screen-size rule below.
        if(s.distantRange<=0){
            float extent=0;
            for(const auto& v:s.offsets)extent=std::max(extent,std::abs(v.x)+std::abs(v.y));
            if(!effectVolume.intersects(s.center,extent*axisScale))continue;
        }
        auto key="sprite:"+s.texture;
        auto [it,added]=textures.try_emplace(key,0);
        if(added){
            auto src=m.particleData.textures.find(s.texture);
            if(src!=m.particleData.textures.end())it->second=pixels(src->second,false,512);
        }
        if(!it->second)continue;
        GLenum src=s.sourceBlend==ParticleSprite::SourceBlend::One?GL_ONE:
            s.sourceBlend==ParticleSprite::SourceBlend::Color?GL_SRC_COLOR:
            s.inverseSourceAlpha?GL_ONE_MINUS_SRC_ALPHA:GL_SRC_ALPHA;
        GLenum dst=s.additive?GL_ONE:s.destinationAlpha?GL_DST_ALPHA:GL_ONE_MINUS_SRC_ALPHA;
        const bool distant=s.distantRange>0;
        if(distant&&s.viewDepth>=s.distantRange)continue;
        if(distant)++distantSprites;
        // Large, full-image light sprites can intersect the ground well
        // inside their bright centre. Interpolate height above the terrain
        // along the actual billboard. No depth readback or new render pass.
        // Leave small glints, distant sprites and animated atlas UVs alone.
        const bool fullGlow=!distant&&s.additive&&!s.inverseSourceAlpha&&
            s.uv[1].x-s.uv[0].x==1.f&&s.uv[3].y-s.uv[0].y==1.f;
        const float radius=(fullGlow||distant)?.5f*simd_length(s.offsets[1]-s.offsets[0]):0.f;
        const bool soft=fullGlow&&radius>=1.f&&s.viewDepth<radius*12.f;
        if(runs.empty()||runs.back().id!=it->second||runs.back().src!=src||runs.back().dst!=dst||
           runs.back().distant!=distant||runs.back().soft!=soft||runs.back().cutoff!=s.alphaTestRef)
            runs.push_back({it->second,src,dst,GLint(stream.size()/spriteStride),0,distant,soft,s.alphaTestRef});
        auto c=s.color;auto p=s.center;
        float spriteScale=1;
        if(distant){
            c.w*=std::min(1.f,4.f*(1-s.viewDepth/s.distantRange));
            // A distant burst can project below a single texel. Preserve the
            // direction and aspect of each sprite at a small screen footprint.
            const auto minimum=2*std::max(2.5f/float(std::max(1,viewportHeight)),.003f)*tanY*s.viewDepth;
            if(radius>0)spriteScale=std::clamp(minimum/radius,1.f,10.f);
        }
        for(int i=0;i<4;i++){
            auto uv=s.uv[i],off=s.offsets[i]*spriteScale;
            float clearance=1;
            if(soft){
                const V3 point=p+camera.columns[0].xyz*off.x+camera.columns[1].xyz*off.y;
                if(simd::all(simd::isfinite(point))){
                    const float ground=m.terrain.heightAt(point.x,point.z);
                    clearance=std::clamp((point.y-ground)/std::min(3.f,.35f*radius),-100.f,100.f);
                }
            }
            stream.insert(stream.end(),{p.x,p.y,p.z,uv.x,uv.y,off.x,off.y,c.x,c.y,c.z,c.w,clearance});
        }
        runs.back().count+=4;
    }
    if(runs.empty())return;
    uniformsValid=false;
    matrix(model,matrix_identity_float4x4);
    glEnable(GL_BLEND);glDepthMask(GL_FALSE);
    glEnableVertexAttribArray(1);glEnableVertexAttribArray(4);
    glBindBuffer(GL_ARRAY_BUFFER,streamV);
    glBufferData(GL_ARRAY_BUFFER,stream.size()*4,stream.data(),GL_STREAM_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,spriteQuads);
    int page=-1;
    auto bindPage=[&](int base){
        page=base;
        constexpr int bytes=spriteStride*sizeof(float);
        auto offset=[&](int n){return reinterpret_cast<void*>(uintptr_t(base)*bytes+n);};
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,bytes,offset(0));
        glVertexAttribPointer(1,1,GL_FLOAT,GL_FALSE,bytes,offset(44));
        glVertexAttribPointer(2,2,GL_FLOAT,GL_FALSE,bytes,offset(12));
        glVertexAttribPointer(3,2,GL_FLOAT,GL_FALSE,bytes,offset(20));
        glVertexAttribPointer(4,4,GL_FLOAT,GL_FALSE,bytes,offset(28));
    };
    int previous=-1;
    float cutoff=-1.f;
    for(auto& r:runs){
        const bool glint=r.src==GL_ONE_MINUS_SRC_ALPHA&&r.dst==GL_ONE_MINUS_SRC_ALPHA;
        const int pass=glint?5:r.distant?6:r.soft?10:4;
        if(pass!=previous||cutoff!=r.cutoff){
            glUniform4f(mode,pass,0,r.cutoff,0);previous=pass;cutoff=r.cutoff;
        }
        if(glint)glBlendFunc(GL_SRC_ALPHA,GL_ONE);
        else glBlendFunc(r.src,r.dst);
        glBindTexture(GL_TEXTURE_2D,r.id);
        for(int pos=r.first,end=pos+r.count;pos<end;){
            constexpr int span=int(4*quadCapacity);
            if(page<0||pos>=page+span)bindPage(pos);
            const int count=std::min(page+span,end)-pos;
            glDrawElements(GL_TRIANGLES,count/4*6,GL_UNSIGNED_SHORT,
                reinterpret_cast<void*>(uintptr_t(pos-page)/4*6*sizeof(uint16_t)));
            pos+=count;
        }
    }
    glEnableVertexAttribArray(1);glDisableVertexAttribArray(4);glVertexAttrib4f(4,1,1,1,1);
    glDepthMask(GL_TRUE);glDisable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
}
void Renderer::firstPerson(){
    auto& s=*m.soldier;
    auto& hands=*m.hands;
    auto zoom=m.world->soldierZoomView();
    if(!m.world->playerState().alive||s.removed()||s.seated()||!m.handsVisible||!s.firstPersonAnimation()||!hands.hasSampledPose()||
       (s.state().object.flags&1)||(zoom&&zoom->scopeVisible))return;
    if(!s.lowerAnimation()||(s.lowerAnimation()->flags()&2))return;
    auto root=s.state().object.worldTransform();
    glClear(GL_DEPTH_BUFFER_BIT);
    matrix(projection,projectionMatrix(tanX/tanY,hands.currentFieldOfView(),.05f,far+120));
    const auto& skeleton=hands.skeleton();
    handPass=extraGpu&&handTexture&&actorProgram&&instancing&&skeleton.world.size()<1024;
    for(auto& p:hands.parts)if(soldierVisualPartVisible(p.definition,true,s.seated(),0)){
        if(handPass){
            auto tag=handBindings.emplace(hands.definition.skeleton,p.definition.mesh,p.definition.skin).first;
            if(queueActor(p.geometry.mesh,root,p.definition.scale,&p.geometry,&skeleton,&*tag)){
                handVertices+=p.geometry.matchedVertices;
                continue;
            }
        }
        p.geometry.update(skeleton);
        mesh(p.geometry.mesh,root,p.definition.scale,true);
    }
    if(handPass)drawActors(tanX/tanY,hands.currentFieldOfView());
    handPass=false;
    if(auto w=m.selected()){
        auto item=m.world->soldierInventory()->selectedItem();
        if(!item->enabled()||item->firearms().hideRemaining()>0)return;
        for(auto& [n,geometry]:w->geometry)if(w->nodeVisible(n,root,eye,m.fov))
            mesh(geometry,root*w->transforms[n],w->definition.nodes[n].scale);
        attachments(item->firearms(),root*w->root(),0);
    }
}

void Renderer::render(int width,int height,float dt,FrameWorkers::Batch animation){
    ++visualFrame;
    // The prior frame's transparent queue has already been submitted.
    for(auto it=scripted.begin();it!=scripted.end();){
        if(it->second.lastFrame+1<visualFrame)it=scripted.erase(it);
        else ++it;
    }
    attachmentDraws={};handVertices=savedMatrices=0;
    bool scaled=prepareTarget(width,height,dt);
    uniformsValid=false;
    lastV=lastI=lastTex=0;
    glUseProgram(program);
    glEnable(GL_DEPTH_TEST);
    for(int i=0;i<4;i++)glEnableVertexAttribArray(i);
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,detail);glActiveTexture(GL_TEXTURE0);
    glActiveTexture(GL_TEXTURE3);glBindTexture(GL_TEXTURE_2D,objectLightmaps?objectLightmaps:white);glActiveTexture(GL_TEXTURE0);
    if(videos)videos->advance(dt);
    glClearColor(fog.color.x,fog.color.y,fog.color.z,1);
    seconds+=dt;
    camera=m.camera;eye=camera.columns[3].xyz;
    const float aspect=float(width)/height;
    auto zoom=m.world->soldierZoomView();
    float fov=m.world->driving()?m.vehicleFov:zoom?zoom->fieldOfView:m.fov;
    tanY=std::tan(fov*.5f);tanX=tanY*aspect;
    // Keep the map's ground-level atmosphere. At altitude allow for the
    // slant distance to the surface, including passenger and chase views.
    float altitude=0;
    const auto& t=m.terrain;
    if(auto id=m.world->drivenModel()){
        const auto& root=m.world->modelDefinition(*id).nodes.front();
        if(m.world->occupiedControlMap()==VehicleControlMap::Air||
           (root.type=="playercontrolobject"&&vehicleCategory(root)==2)){
            const float ground=std::max(t.heightAt(eye.x,eye.z),t.waterLevelAt(eye));
            altitude=std::max(0.f,eye.y-ground-10.f);
        }
    }
    const float reach=2.25f*altitude;
    far=std::max(fog.viewDistance,200.f)+reach;
    float end=std::min(far,fog.end+reach);
    frameFog=fog.enabled?V2{std::min(end-1,fog.start+1.3f*altitude),end}:V2{far+120,far+121};
    volume.set(camera,tanX,tanY,far+120);
    // When no deformation is pending, give the exterior workers the
    // terrain pass as well. Otherwise finish deformation after terrain.
    const bool late=bool(animation);
    auto earlyExterior=late?FrameWorkers::Batch{}:prepareVehicleFrame();
    glViewport(0,0,scaled?fboWidth:width,scaled?fboHeight:height);
    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    glUniform2f(fogRange,frameFog.x,frameFog.y);
    matrix(view,originalRigidInverse(camera));
    vec(right,camera.columns[0].xyz);vec(up,camera.columns[1].xyz);
    glUniform1f(clock,seconds);
    matrix(projection,projectionMatrix(aspect,fov,sceneNear,far+120));
    terrainCalls=terrainCells=0;
    auto groundTile=[&](V3 offset){
        auto world=matrix_identity_float4x4;world.columns[3].xyz=offset;
        Batch run;
        for(const auto& b:patches)if(visible(b.center+offset,b.radius)){
            ++terrainCells;
            if(run.i==b.i&&run.start+run.count==b.start)run.count+=b.count;
            else{
                if(run.count)draw(run,world,1);
                run=b;++terrainCalls;
            }
        }
        if(run.count)draw(run,world,1);
    };
    groundTile({});
    if(altitude>0&&!t.landscape){
        // Repeat the terrain beyond the authored playfield. Its eight
        // neighbours cover the same area as the water mesh.
        const float radius=WaterSurface::visibleRadius(fov,aspect,far);
        float size=t.worldSize;
        for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)if(x||z){
            V3 offset{x*size,0,z*size};
            float dx=eye.x-std::clamp(eye.x,offset.x,offset.x+size);
            float dz=eye.z-std::clamp(eye.z,offset.z,offset.z+size);
            if(dx*dx+dz*dz<=radius*radius)groundTile(offset);
        }
    }
    animation.join();
    auto lateExterior=late?prepareVehicleFrame():FrameWorkers::Batch{};
    glFrontFace(GL_CW);glCullFace(GL_BACK);
    sceneryPass=true;drawScenery(aspect,fov);sceneryPass=false;
    // Fill only uncovered pixels before the transparent passes.
    matrix(projection,projectionMatrix(aspect,fov,.1f,30000));
    mesh(sky.mesh,transform(eye+V3{0,sky.heightOffset,0},V3{sky.rotationDegrees,0,0}),{1,1,1},false,2);
    // Sky::addCloud prepends layers. Win 0x5be210 flattens the mesh in Y,
    // scales X/Z by 20, then offsets it by the camera and the layer height.
    for(auto it=sky.clouds.rbegin();it!=sky.clouds.rend();++it){
        auto phase=it->offset+it->speed*seconds;
        glUniform4f(cloudUV,phase.x-std::floor(phase.x),phase.y-std::floor(phase.y),it->scale,sky.cloudFog?1.f:0.f);
        mesh(it->mesh,transform(eye+V3{0,it->height,0},V3{}),{20,0,20},false,it->additive?13:12);
    }
    matrix(projection,projectionMatrix(aspect,fov,sceneNear,far+120));
    sceneryPass=true;
    for(size_t i=0;i<scenery.size();i++){
        auto& s=scenery[i];if(!s.visible||!s.alpha)continue;
        const auto& parts=(s.animated?s.animated:s.mesh)->parts;
        for(size_t j=0;j<parts.size();++j){
            const auto& p=parts[j];
            if(!p.transparent&&!p.textureFade)continue;
            const auto batch=[&](){
                if(s.animated)return sceneryParts[s.firstPart+j];
                auto [it,added]=cached.try_emplace(&p);
                if(added)it->second=upload(p,false);
                return it->second;
            }();
            auto& instance=m.scene.instances[i];
            if(p.textureFade){
                // Unspecified ranges occur on imported scenery. Use the
                // standard barracks range only when a material opts in.
                const float end=instance.textureFadeMaxDistance>0?instance.textureFadeMaxDistance:70.f;
                draw(batch,instance.matrix,8,1.f/(end*end),s.lightRect);
            }else draw(batch,instance.matrix,0,0,s.lightRect);
        }
    }
    sceneryPass=false;
    for(size_t i=0;i<flags.size();i++){
        const auto& p=m.conquest.points[i];
        if(!visible(p.position,20))continue;
        flags[i]->updateVisual(dt,m.world->conquestState()->points()[i].team,[&]{return m.random.next();});
        auto root=matrix_identity_float4x4;root.columns[3].xyz=p.position;
        for(auto& piece:flags[i]->draws())if(piece.mesh)mesh(*piece.mesh,root*piece.relative,piece.scale,true);
    }
    for(size_t i=0;i<captureModels.size();++i){
        const auto& d=m.conquest.bases[i];
        const auto& f=m.world->conquestState()->flags().at(i);
        const auto base=placementTransform(d.position,d.rotation);
        auto paint=[&](ConquestFlagModel& model,const M4& pose){
            if(!visible(pose.columns[3].xyz,20))return;
            model.updateVisual(dt,d.team,[&]{return m.random.next();});
            for(const auto& piece:model.draws())if(piece.mesh)mesh(*piece.mesh,pose*piece.relative,piece.scale,piece.animated);
        };
        paint(*captureModels[i].base,base);
        if(f.location==CaptureFlagState::Location::Carried&&f.carrier==m.world->playerState().id&&
           (!m.world->driving()||m.world->firstPersonVehicleCamera()))continue;
        auto pose=f.location==CaptureFlagState::Location::Home?base*placementTransform(d.flagOffset,d.flagRotation):
            placementTransform(f.position,d.flagRotation);
        paint(*captureModels[i].flag,pose);
    }
    earlyExterior.join();lateExterior.join();
    vehicles(scaled?fboHeight:height);
    auto layers=prepareLayers();
    actorInstances=actorCalls=0;
    collectingActors=true;people();collectingActors=false;flushActors();
    drawActors(aspect,fov);
    draw(sea,matrix_identity_float4x4,3);
    layers.join();
    drawVehicleLayers();
    particlePass(aspect,scaled?fboHeight:height);
    raster();
    lastV=lastI=lastTex=0;
    collectingActors=true;firstPerson();collectingActors=false;flushActors();
    raster();
    if(scaled)presentTarget(width,height);
    if(panelDraws){
        // Thin artwork needs display resolution even at a reduced 3D scale.
        if(scaled){
            glUseProgram(program);glEnable(GL_DEPTH_TEST);
            for(int i=1;i<4;++i)glEnableVertexAttribArray(i);
            lastV=lastI=lastTex=0;
        }
        drawPanels();
    }
    GLenum err=glGetError();
    if(err!=GL_NO_ERROR)throw std::runtime_error("OpenGL error "+std::to_string(err));
}
}

namespace mobile {
// Build one bounded atlas for level-local baked lighting. A separate sampler
// avoids replacing the terrain detail sampler or the actor bone texture.
std::map<std::string,Renderer::LightRect> Renderer::buildLightmaps(){
    std::map<std::string,LightRect> rects;
    for(const auto& instance:m.scene.instances)if(!instance.lightmap.empty())
        rects.try_emplace(instance.lightmap);
    if(rects.empty())return rects;
    const auto root=m.terrain.prefix+"/objectlightmaps/palette";
    Bytes palette;
    size_t header=0,stride=0;
    for(auto extension:{".pal",".act"}){
        const auto file=root+extension;
        if(!m.assets.contains(file))continue;
        try{
            palette=m.assets.read(file);
            header=std::filesystem::path(file).extension()==".pal"?24:0;stride=header?4:3;
            if(palette.size()>=header+stride*256)break;
            palette.clear();
        }catch(const std::exception& e){LOGI("Lightmap palette %s: %s",file.c_str(),e.what());}
    }
    GLint limit=0;glGetIntegerv(GL_MAX_TEXTURE_SIZE,&limit);
    const unsigned grid=unsigned(std::ceil(std::sqrt(double(rects.size()))));
    // A 4096-square RGB565 atlas is at most 32 MiB, independent of the
    // number or original resolution of lightmaps in a mod.
    const unsigned tile=std::min(256u,(unsigned(std::min(limit,4096))/grid)&~1u);
    if(tile<4)return {};
    const unsigned edge=grid*tile;
    std::vector<uint16_t> rgb(size_t(edge)*edge);
    unsigned uploaded=0;
    for(auto& [file,rect]:rects){
        try{
            auto bytes=m.assets.read(file);
            const bool tga=std::filesystem::path(file).extension()==".tga";
            // Retail indexed TGAs can contain a dummy grayscale table.
            // ObjectLightmaps/Palette.pal or Palette.act supplies the colors.
            if(tga&&!palette.empty()&&bytes.size()>=18&&bytes[1]==1&&bytes[2]==1&&bytes[7]==24&&
               bytes.size()>=size_t(18+bytes[0]+768)){
                uint8_t* entry=bytes.data()+18+bytes[0];
                for(size_t n=0;n<256;++n){
                    const auto* c=palette.data()+header+stride*n;
                    entry[3*n]=c[2];entry[3*n+1]=c[1];entry[3*n+2]=c[0];
                }
            }
            const auto inner=tile-2;
            auto image=tga?decodeMenuTGA(bytes):decodeDDSForTile(bytes,inner);
            demand(image.width&&image.height,"Empty lightmap");
            const unsigned x0=uploaded%grid*tile,y0=uploaded/grid*tile;
            // Resample at texel centers and duplicate the outer row/column.
            // A half-texel shift here is visible on thin, tightly packed UV islands.
            struct Sample{unsigned a,b,f;};
            auto axis=[&](unsigned size){
                std::vector<Sample> samples(tile);
                for(unsigned n=0;n<tile;++n){
                    const float coord=std::clamp((float(std::clamp(n,1u,inner))-.5f)*size/inner-.5f,0.f,float(size-1));
                    const auto first=unsigned(coord);
                    samples[n]={first,std::min(first+1,size-1),unsigned((coord-first)*256+.5f)};
                }
                return samples;
            };
            const auto cols=axis(image.width),rows=axis(image.height);
            for(unsigned y=0;y<tile;++y){
                auto* dest=rgb.data()+size_t(y0+y)*edge+x0;
                const auto row=rows[y];
                const auto* a=image.rgba.data()+size_t(row.a)*image.width*4;
                const auto* b=image.rgba.data()+size_t(row.b)*image.width*4;
                for(unsigned x=0;x<tile;++x){
                    const auto col=cols[x];
                    auto channel=[&](unsigned c,unsigned maxValue){
                        const auto i=4*col.a+c,j=4*col.b+c;
                        const unsigned top=a[i]*(256-col.f)+a[j]*col.f;
                        const unsigned bottom=b[i]*(256-col.f)+b[j]*col.f;
                        const unsigned v=top*(256-row.f)+bottom*row.f;
                        return (v*maxValue+8355840u)/16711680u;
                    };
                    dest[x]=uint16_t((channel(0,31)<<11)|(channel(1,63)<<5)|channel(2,31));
                }
            }
            const float span=float(inner)/edge;
            rect={(x0+1.f)/edge,(y0+1.f)/edge,span,span};
            ++uploaded;
        }catch(const std::exception& e){LOGI("Object lightmap %s: %s",file.c_str(),e.what());}
    }
    if(!uploaded)return {};
    glGenTextures(1,&objectLightmaps);
    glBindTexture(GL_TEXTURE_2D,objectLightmaps);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGB,edge,edge,0,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,rgb.data());
    LOGI("Static lighting %u/%zu maps, %u px per tile, %ux%u RGB565",uploaded,rects.size(),tile,edge,edge);
    return rects;
}
void Renderer::buildScenery(){
    // Bake only immutable opaque objects. Poses for moving parts and alpha
    // surfaces still come from their original instance at draw time.
    constexpr size_t maxVertices=1200000;
    const size_t pageSize=wideIndices?300000:65535;
    auto lightRects=buildLightmaps();
    using Key=std::tuple<std::string,bool,float,bool,bool,bool>;
    std::map<Key,size_t> materials;
    // The scene owns the strings for the duration of this grouping pass.
    using AnimationKey=std::tuple<const Mesh*,std::string_view,std::string_view,std::string_view>;
    std::map<AnimationKey,size_t> animationGroups;
    size_t total=0;
    stream.clear();
    auto commit=[&](){
        if(stream.empty())return;
        auto& page=pages.back();
        glGenBuffers(1,&page.v);glGenBuffers(1,&page.i);
        glBindBuffer(GL_ARRAY_BUFFER,page.v);
        glBufferData(GL_ARRAY_BUFFER,stream.size()*sizeof(float),stream.data(),GL_STATIC_DRAW);
        for(auto& material:page.materials){
            material.batch.v=page.v;material.batch.i=page.i;
            material.batch.wide=wideIndices;
        }
        stream.clear();materials.clear();
    };
    for(const auto& object:m.scene.instances){
        // Visibility is indexed by the full scene, including collision-only
        // instances. A separate count of drawn objects drifts on hidden nodes.
        const auto sceneIndex=unsigned(scenery.size());
        const auto& geo=m.scene.meshes.at(object.mesh);
        scenery.emplace_back();
        auto& s=scenery.back();s.mesh=&geo;
        if(!object.animatedSkin.empty()&&object.sceneObject<m.scene.objects.size()){
            if(const auto* p=ScriptedBundlePlayer::binding(m.scene.objects,object.sceneObject)){
                AnimationKey key{&geo,object.animatedSkin,p->at("createskeleton"),p->at("setanimationstate")};
                auto [it,added]=animationGroups.try_emplace(key,sceneryAnimations.size()+1);
                if(added)sceneryAnimations.push_back({p,0,{},{}});
                s.animation=it->second;
                s.placement=sceneryAnimations[s.animation-1].instances++;
            }
        }
        if(!object.visible)continue;
        if(auto it=lightRects.find(object.lightmap);it!=lightRects.end())s.lightRect=it->second;
        const auto& mat=object.matrix;
        V3 lo={1e10f,1e10f,1e10f},hi=-lo;
        size_t count=0;
        for(auto& part:geo.parts){
            if(part.transparent||part.textureFade)s.alpha=true;
            else count+=part.vertices.size();
            for(auto& v:part.vertices){
                auto pos=(mat*simd_make_float4(v.position,1)).xyz;
                auto extent=simd_length(v.spriteOffset);
                lo=simd_min(lo,V3(pos-extent));hi=simd_max(hi,V3(pos+extent));
            }
        }
        s.center=(lo+hi)*.5f;s.radius=simd_length(hi-lo)*.5f+.1f;
        if(!object.moving&&object.animatedSkin.empty()&&count>0&&count<65536&&total+count<=maxVertices){
            s.merged=true;
            total+=count;
            if(stream.size()/10+count>pageSize)commit();
            if(stream.empty())pages.emplace_back();
            s.page=pages.size()-1;
            auto& page=pages.back();
            for(const auto& part:geo.parts){
                if(part.transparent||part.textureFade||part.indices.empty())continue;
                const float cutoff=part.alphaTest?part.alphaTestRef:-1.f;
                const bool mapped=s.lightRect[3]>0&&part.lightmapUV.size()==part.vertices.size();
                auto [it,add]=materials.emplace(Key{part.texture,part.lighting,cutoff,part.twoSided,part.depthWrite,mapped},page.materials.size());
                if(add){
                    page.materials.emplace_back();
                    auto& material=page.materials.back();
                    material.batch.uv2=mapped;
                    material.texture=part.texture;material.batch.lit=part.lighting;material.batch.cutoff=cutoff;
                    material.batch.twoSided=part.twoSided;material.batch.depthWrite=part.depthWrite;
                }
                auto& material=page.materials[it->second];
                unsigned base=stream.size()/10;
                material.slices.push_back({sceneIndex,unsigned(page.source.size()),unsigned(part.indices.size())});
                size_t vertexIndex=0;
                for(auto& v:part.vertices){
                    auto p=mat*simd_make_float4(v.position,1);
                    auto n=mat*simd_make_float4(v.normal,0);
                    V2 secondary=v.spriteOffset;
                    if(mapped){
                        const auto& rect=s.lightRect;const auto& uv=part.lightmapUV[vertexIndex];
                        secondary={rect[0]+uv.x*rect[2],rect[1]+uv.y*rect[3]};
                    }
                    ++vertexIndex;
                    stream.insert(stream.end(),{p.x,p.y,p.z,n.x,n.y,n.z,v.uv.x,v.uv.y,secondary.x,secondary.y});
                }
                for(auto idx:part.indices){
                    demand(idx<part.vertices.size(),"Bad static index");
                    page.source.push_back(base+idx);
                }
            }
        }
    }
    commit();
    // Repeated animated scenery can enter the view by the thousands on a
    // turn or deployment. Keep a bounded set of private poses for this map.
    // Large meshes and the rest of the scene still use the lazy path.
    size_t remaining=24u*1024*1024;
    for(size_t i=0;i<scenery.size();++i){
        const auto& s=scenery[i];
        if(!s.animation)continue;
        auto& group=sceneryAnimations[s.animation-1];
        if(group.instances<2)continue;
        const auto& object=m.scene.instances[i];
        if(!s.placement&&remaining&&s.mesh->collision.empty()&&s.mesh->collisionLods.empty()){
            try{
                group.prototype=std::make_unique<ScriptedBundlePlayer>(m.assets,m.animations.definitions,
                    *s.mesh,object.animatedSkin,*group.binding,0);
                const auto bytes=group.prototype->estimatedInstanceBytes();
                const auto count=std::min(group.instances,remaining/bytes);
                group.prepared.resize(count);
                remaining-=count*bytes;
            }catch(const std::bad_alloc&){throw;}
            catch(const std::exception&){continue;} // Preserve normal per-object diagnostics on first use.
        }
        if(s.placement<group.prepared.size())
            group.prepared[s.placement].player=std::make_unique<ScriptedBundlePlayer>(
                *group.prototype,uint32_t(object.objectId));
    }
    if(sceneProgram){
        // Beyond the baked vertex budget, reuse one GPU mesh for repeated
        // static scenery. Transparent parts keep the original ordered pass.
        std::unordered_map<const Mesh*,size_t> counts,groupIds;
        for(const auto& item:scenery)if(!item.merged)++counts[item.mesh];
        for(size_t n=0;n<scenery.size();++n){
            auto& item=scenery[n];
            if(item.merged||!m.scene.instances[n].visible||m.scene.instances[n].moving||!m.scene.instances[n].animatedSkin.empty()||counts[item.mesh]<3)continue;
            auto [it,added]=groupIds.try_emplace(item.mesh,0);
            if(added){
                bool opaque=false,safe=true;
                for(auto& part:item.mesh->parts)if(!part.transparent&&!part.textureFade&&!part.indices.empty()){
                    opaque=true;safe&=part.depthWrite;
                }
                if(opaque&&safe){
                    auto& group=repeated.emplace_back();
                    group.mesh=item.mesh;group.poses.reserve(counts[item.mesh]);group.lightRects.reserve(counts[item.mesh]);
                    it->second=repeated.size();
                }
            }
            item.group=it->second;
        }
        LOGI("GPU scenery groups %zu",repeated.size());
    }
    LOGI("Scenery %zu instances, %zu vertices in %zu pages",scenery.size(),total,pages.size());
}
// A scripted bundle copies its source mesh, then SkinnedMesh::update only
// moves vertices. Compare the resulting positions, not the clock or state
// name: identical templates can follow different random animation branches.
static bool sameSkinPositions(const Mesh& a,const Mesh& b){
    if(a.parts.size()!=b.parts.size())return false;
    for(size_t i=0;i<a.parts.size();++i){
        const auto& x=a.parts[i].vertices;
        const auto& y=b.parts[i].vertices;
        if(x.size()!=y.size())return false;
        for(size_t j=0;j<x.size();++j)
            if(std::memcmp(&x[j].position,&y[j].position,3*sizeof(float)))return false;
    }
    return true;
}
void Renderer::drawScenery(float aspect,float fov){
    sceneCalls=sceneInstances=0;
    // Replacing the same two GPU buffers between many tiny draws (e.g.
    // animated undergrowth) serializes the renderer on some GLES drivers.
    // Pack each page before drawing. Never overwrite a page needed by alpha.
    stream.clear();indices.clear();sceneryParts.clear();individualScenery.clear();
    size_t page=0;
    auto commit=[&]{
        if(stream.empty())return;
        bindVehicleArray(0);
        auto& dst=sceneryStreams[page++];
        glBindBuffer(GL_ARRAY_BUFFER,dst.vertices);
        glBufferData(GL_ARRAY_BUFFER,stream.size()*sizeof(float),stream.data(),GL_STREAM_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,dst.indices);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,indices.size()*sizeof(uint16_t),indices.data(),GL_STREAM_DRAW);
        lastV=lastI=0;
        stream.clear();indices.clear();
    };
    for(size_t i=0;i<scenery.size();i++){
        auto& s=scenery[i];const auto& instance=m.scene.instances[i];
        if(!instance.visible)continue;
        bool vis=sceneVisibility.empty()?instance.moving||visible(s.center,s.radius):sceneVisibility[i]!=0;
        if(s.merged&&vis!=s.visible)pages[s.page].changed=true;
        s.visible=vis;
        if(!vis||s.merged)continue;
        if(sceneInstancing&&s.group){
            repeated[s.group-1].poses.push_back(instance.matrix);
            repeated[s.group-1].lightRects.push_back(s.lightRect);
            continue;
        }
        s.animated=nullptr;
        if(s.animation){
            auto& group=sceneryAnimations[s.animation-1];
            s.animated=scriptPose(0,instance.objectId,&instance,*s.mesh,instance.animatedSkin,
                group.binding,0,m.world->frames(),&group,s.placement);
        }
        individualScenery.push_back(i);
    }
    // Consecutive solid copies use one material and one ordered array of
    // transforms. When the poses diverge, keep each set of skinned positions
    // in the page and let the vertex index select the corresponding matrix.
    constexpr size_t maxPoses=48;
    for(size_t n=0;n<individualScenery.size();){
        auto& s=scenery[individualScenery[n]];
        if(!s.animated){++n;continue;}
        const auto& parts=s.animated->parts;
        s.firstPart=sceneryParts.size();
        s.run=1;s.poseVertices=0;s.firstVertex=0;
        bool identical=true;
        if(sceneInstancing&&instanceMatrices&&!s.alpha&&parts.size()==1){
            const auto& part=parts.front();
            const size_t vertices=part.vertices.size();
            if(vertices&&!part.indices.empty()){
                const bool mapped=part.lightmapUV.size()==vertices;
                const size_t limit=std::min({maxPoses,individualScenery.size()-n,65536/vertices});
                while(s.run<limit){
                    const auto& next=scenery[individualScenery[n+s.run]];
                    if(!next.animated||next.mesh!=s.mesh||(mapped&&next.lightRect!=s.lightRect))break;
                    if(identical&&!sameSkinPositions(*s.animated,*next.animated))identical=false;
                    ++s.run;
                }
                if(!identical)s.poseVertices=unsigned(vertices);
            }
        }
        for(const auto& part:parts){
            auto& b=sceneryParts.emplace_back(meshMaterial(part));
            if(!b.count)continue;
            const unsigned copies=identical?1:s.run;
            if(stream.size()/10+part.vertices.size()*copies>65536)commit();
            if(page==sceneryStreams.size()){
                auto& dst=sceneryStreams.emplace_back();
                glGenBuffers(1,&dst.vertices);glGenBuffers(1,&dst.indices);
            }
            b.v=sceneryStreams[page].vertices;b.i=sceneryStreams[page].indices;
            b.start=unsigned(indices.size());
            s.firstVertex=unsigned(stream.size()/10);
            packVertices(part,s.firstVertex);
            packIndices(part,s.firstVertex);
            for(unsigned j=1;j<copies;++j){
                const auto& next=scenery[individualScenery[n+j]].animated->parts.front();
                const size_t base=stream.size()/10;
                packVertices(next,base);
                packIndices(next,base);
            }
            b.count=GLsizei(indices.size()-b.start);
        }
        n+=s.run;
    }
    commit();
    // Interleave animated and rigid draws in the original instance order.
    std::array<M4,maxPoses> poses;
    for(size_t n=0;n<individualScenery.size();++n){
        const auto i=individualScenery[n];
        const auto& s=scenery[i];
        const auto& instance=m.scene.instances[i];
        if(s.animated&&s.run>1){
            for(unsigned j=0;j<s.run;++j)poses[j]=m.scene.instances[individualScenery[n+j]].matrix;
            drawSingle(sceneryParts[s.firstPart],instance.matrix,0,0,s.lightRect,poses.data(),GLsizei(s.run),
                s.firstVertex,s.poseVertices);
            submittedParts+=s.run;
            sceneInstances+=s.run;++sceneCalls;
            n+=s.run-1;
            continue;
        }
        const auto& parts=(s.animated?s.animated:s.mesh)->parts;
        for(size_t j=0;j<parts.size();++j){
            const auto& part=parts[j];
            if(part.transparent||part.textureFade)continue;
            if(s.animated){draw(sceneryParts[s.firstPart+j],instance.matrix,0,0,s.lightRect);continue;}
            auto [it,added]=cached.try_emplace(&part);
            if(added)it->second=upload(part,false);
            draw(it->second,instance.matrix,0,0,s.lightRect);
        }
    }
    if(sceneInstancing&&!repeated.empty())drawSceneGroups(aspect,fov);
    for(auto& page:pages){
        if(page.changed){
            page.changed=false;
            auto& list=page.visibleIndices;list.clear();
            for(auto& material:page.materials){
                auto& b=material.batch;b.start=list.size();
                for(auto& slice:material.slices)if(scenery[slice.object].visible){
                    auto ptr=page.source.data()+slice.first;
                    list.insert(list.end(),ptr,ptr+slice.count);
                }
                b.count=list.size()-b.start;
            }
            if(!list.empty()){
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,page.i);lastI=page.i;
                if(wideIndices)glBufferData(GL_ELEMENT_ARRAY_BUFFER,list.size()*4,list.data(),GL_DYNAMIC_DRAW);
                else{
                    indices.assign(list.begin(),list.end());
                    glBufferData(GL_ELEMENT_ARRAY_BUFFER,indices.size()*2,indices.data(),GL_DYNAMIC_DRAW);
                }
            }
        }
        for(auto& material:page.materials){
            auto& b=material.batch;if(!b.count)continue;
            if(!b.tex)b.tex=texture(material.texture);
            draw(b,matrix_identity_float4x4);
        }
    }
}

// The 3D pass can use fewer pixels on a fill-limited GPU. Draw the original
// menu, map, crosshair, fonts and touch controls at the display resolution.
bool Renderer::prepareTarget(int w,int h,float dt){
    if(!quality||scaleFailed)return false;
    float scale=1.f;
    if(quality==1){
        // Count slow frames too. A single long pause should not change the
        // scale, but sustained frames above 120 ms still need a lower target.
        if(dt>0){sampleSeconds+=std::min(dt,.1f);frameSamples++;}
        if(sampleSeconds>1.5f){
            float mean=sampleSeconds/frameSamples;
            // Hysteresis keeps a stable resolution when near the target.
            if(mean>1.25f/targetFps&&qualityStep<3)qualityStep++;
            else if(mean<1.055f/targetFps&&qualityStep>0)qualityStep--;
            sampleSeconds=0;frameSamples=0;
        }
        scale=std::min(1.f,1080.f/h)*(1.f-.12f*qualityStep);
    }else scale=std::min(.70f,720.f/h);
    if(scale>=.998f)return false;
    int sw=std::max(2,int(w*scale+.5f)&~1),sh=std::max(2,int(h*scale+.5f)&~1);
    if(!fbo){
        glGenFramebuffers(1,&fbo);glGenRenderbuffers(1,&scaledDepth);glGenTextures(1,&scaledColor);
        glGenBuffers(1,&screenV);
        const float triangle[]={-1,-1,3,-1,-1,3};
        glBindBuffer(GL_ARRAY_BUFFER,screenV);
        glBufferData(GL_ARRAY_BUFFER,sizeof(triangle),triangle,GL_STATIC_DRAW);
        copyProgram=glCreateProgram();
        auto v=shader(GL_VERTEX_SHADER,"attribute vec2 pos;varying highp vec2 tc;void main(){tc=pos*.5+.5;gl_Position=vec4(pos,0.,1.);}");
        auto f=shader(GL_FRAGMENT_SHADER,"precision mediump float; varying highp vec2 tc;uniform sampler2D src;void main(){gl_FragColor=texture2D(src,tc);}");
        glAttachShader(copyProgram,v);glAttachShader(copyProgram,f);
        glBindAttribLocation(copyProgram,0,"pos");glLinkProgram(copyProgram);glDeleteShader(v);glDeleteShader(f);
        GLint linked=0;glGetProgramiv(copyProgram,GL_LINK_STATUS,&linked);
        if(!linked){scaleFailed=true;return false;}
    }
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    if(sw!=fboWidth||sh!=fboHeight){
        glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,scaledColor);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,sw,sh,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,scaledColor,0);
        glBindRenderbuffer(GL_RENDERBUFFER,scaledDepth);
        const auto extensions=reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
        bool depth24=extensions&&std::strstr(extensions,"GL_OES_depth24");
        glRenderbufferStorage(GL_RENDERBUFFER,depth24?0x81A6:GL_DEPTH_COMPONENT16,sw,sh);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,GL_RENDERBUFFER,scaledDepth);
        if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||glGetError()!=GL_NO_ERROR){
            glBindFramebuffer(GL_FRAMEBUFFER,0);scaleFailed=true;
            for(int n=0;n<8&&glGetError()!=GL_NO_ERROR;n++){}
            LOGI("Using display size, offscreen buffer unavailable");return false;
        }
        fboWidth=sw;fboHeight=sh;
        LOGI("3D %dx%d, HUD %dx%d",sw,sh,w,h);
    }
    return true;
}
void Renderer::presentTarget(int w,int h){
    glBindFramebuffer(GL_FRAMEBUFFER,0);glViewport(0,0,w,h);
    glDisable(GL_DEPTH_TEST);glUseProgram(copyProgram);
    for(int i=1;i<=3;i++)glDisableVertexAttribArray(i);
    glBindBuffer(GL_ARRAY_BUFFER,screenV);
    glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,0,nullptr);
    glBindTexture(GL_TEXTURE_2D,scaledColor);glDrawArrays(GL_TRIANGLES,0,3);
}
}
