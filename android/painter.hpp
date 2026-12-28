// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "render.hpp"
#include "quad_indices.hpp"
#include "ui_viewport.hpp"
#include "menu_font.hpp"
#include "retail_front_menu.hpp"
#include "front_movie.hpp"
#include "mod_media.hpp"
#include "gameplay_map.hpp"
#include <fstream>

namespace mobile {
// Draw the engine's 800x600 PaintData. All text layout and hit rectangles
// stay in the menu graph's units, including the list and font metrics.
class Painter {
    using Box=std::array<float,4>;
    using Corners=std::array<V2,4>;
    struct Vertex {float x,y,u,v,r,g,b,a;};
    std::vector<Vertex> verts;
    struct Run {GLuint texture;GLint start,count;std::optional<Box> scissor;};
    std::vector<Run> runs;
    std::map<std::string,GLuint> images;
    std::map<std::string,MenuFont> fonts;
    GLuint program=0,vbo=0,quads=0,bound=0;
    GLint viewport=-1,origin=-1;
    // A menu can draw multiple videos at once, or draw one video in more
    // than one rectangle. Keep a playback clock and decoder per active clip.
    struct Movie {
        FrontMovie decoder;
        std::ifstream video;
        GLuint movie=0;
        float aspect=1;
        bool bink=false,drawn=false;
        int frameCount=0,lastFrame=-1;
        std::vector<uint8_t> yuv,rgb;
        std::chrono::steady_clock::time_point epoch;
    };
    std::map<std::string,Movie> movies;
    std::filesystem::path defaultVideo;
    std::optional<Box> lastClip;
    Vfs* files;
    std::string prefix;
    const MenuLexicon& lex;
    void flush(){
        if(verts.empty())return;
        // Keep painter's order and clip rectangles, but send the vertex
        // stream once instead of allocating a buffer for every HUD icon.
        glBufferData(GL_ARRAY_BUFFER,verts.size()*sizeof(Vertex),verts.data(),GL_STREAM_DRAW);
        std::optional<Box> active;
        GLuint texture=0;
        for(const auto& run:runs){
            if(active!=run.scissor){
                if(!run.scissor)glDisable(GL_SCISSOR_TEST);
                else{
                    if(!active)glEnable(GL_SCISSOR_TEST);
                    const auto& r=*run.scissor;
                    V2 a=ui.project(V2{r[0],r[1]}),b=ui.project(V2{r[0]+r[2],r[1]+r[3]});
                    glScissor(floorf(a.x),ui.height-ceilf(b.y),std::max(0.f,ceilf(b.x)-floorf(a.x)),std::max(0.f,ceilf(b.y)-floorf(a.y)));
                }
                active=run.scissor;
            }
            if(texture!=run.texture){glBindTexture(GL_TEXTURE_2D,run.texture);texture=run.texture;}
            glDrawElements(GL_TRIANGLES,run.count,GL_UNSIGNED_SHORT,
                reinterpret_cast<void*>(uintptr_t(run.start)*sizeof(uint16_t)));
        }
        if(active)glDisable(GL_SCISSOR_TEST);
        verts.clear();runs.clear();bound=0;
    }
    void clip(std::optional<Box> box){
        lastClip=box;
    }
    GLuint upload(const Image& i,bool repeat=false){
        GLuint id=0;glGenTextures(1,&id);glBindTexture(GL_TEXTURE_2D,id);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,i.width,i.height,0,GL_RGBA,GL_UNSIGNED_BYTE,i.rgba.data());
        auto filter=ui.scale==1?GL_NEAREST:GL_LINEAR;
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,filter);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,filter);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,repeat?GL_REPEAT:GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,repeat?GL_REPEAT:GL_CLAMP_TO_EDGE);
        return id;
    }
    GLuint image(const std::string& name,bool repeat=false){
        auto key=prefix+(repeat?"#":"@")+name;
        auto [it,added]=images.emplace(key,0);
        if(added)try{
            if(name.empty())it->second=upload({1,1,{255,255,255,255}});
            else{
                auto path=name.rfind("../",0)!=0&&files->contains(name)?name:
                    SpawnMenuProfile::textureAsset(*files,name,prefix);
                auto bytes=files->read(path);
                it->second=upload(bytes.size()>4&&bytes[0]=='D'&&bytes[1]=='D'?decodeDDS(bytes):decodeMenuTGA(bytes),repeat);
            }
        }catch(const std::exception& e){LOGI("Menu image %s: %s",name.c_str(),e.what());}
        return it->second;
    }
    GLuint binkFrame(Movie& clip,double age){
        if(auto img=clip.decoder.frame(age)){
            if(!clip.movie){
                clip.movie=upload(*img);
                clip.aspect=float(img->width)/img->height;
                LOGI("Decoded movie %u x %u, %.2f s",img->width,img->height,clip.decoder.duration());
            }else{
                glBindTexture(GL_TEXTURE_2D,clip.movie);
                glTexSubImage2D(GL_TEXTURE_2D,0,0,0,img->width,img->height,GL_RGBA,GL_UNSIGNED_BYTE,img->rgba.data());
            }
        }
        return clip.movie;
    }
    void openMovie(Movie& clip,const std::string& key,const std::filesystem::path& path){
        const auto extension=canonical(path.extension().string());
        clip.bink=extension==".bik";
        if(clip.bink){
            if(!clip.decoder.open(path))LOGI("Movie unavailable: %s",clip.decoder.lastError().c_str());
        }else if(extension==".tga"||extension==".dds"){
            try{
                std::ifstream input(path,std::ios::binary|std::ios::ate);
                const auto size=input.tellg();
                if(size<=0||size>128*1024*1024)throw std::runtime_error("Invalid menu still size");
                Bytes bytes(static_cast<size_t>(size));
                input.seekg(0);
                if(!input.read(reinterpret_cast<char*>(bytes.data()),size))
                    throw std::runtime_error("Incomplete menu still");
                clip.movie=upload(extension==".dds"?decodeDDS(bytes):decodeMenuTGA(bytes));
            }catch(const std::bad_alloc&){throw;}
            catch(const std::exception& error){LOGI("Menu still %s: %s",path.c_str(),error.what());}
        }else if(!path.empty()){
            clip.video.open(path,std::ios::binary|std::ios::ate);
            if(clip.video)clip.frameCount=int(clip.video.tellg()/(320*180*3/2));
        }
        LOGI("Movie %s -> %s",key.c_str(),path.c_str());
        clip.epoch=std::chrono::steady_clock::now();
    }
    GLuint movieFrame(const std::string& stem,const GameModActivation* game){
        auto key=(game?game->mod().id:"")+"/"+menuMovieStem(stem);
        auto [it,fresh]=movies.try_emplace(key);
        auto& clip=it->second;
        if(fresh)openMovie(clip,key,game?modMedia(*game,stem,MediaUse::MenuMovie):defaultVideo);
        if(clip.drawn)return clip.movie;
        clip.drawn=true;
        if(clip.bink)return binkFrame(clip,std::chrono::duration<double>(std::chrono::steady_clock::now()-clip.epoch).count());
        if(!clip.frameCount)return clip.movie;
        auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-clip.epoch).count();
        int frame=int(ms/40%clip.frameCount);
        if(clip.lastFrame==frame)return clip.movie;
        clip.lastFrame=frame;
        constexpr int size=320*180;
        clip.yuv.resize(size*3/2);clip.rgb.resize(size*4);
        clip.video.seekg(frame*clip.yuv.size());
        if(!clip.video.read(reinterpret_cast<char*>(clip.yuv.data()),clip.yuv.size()))return 0;
        for(int y=0;y<180;y++)for(int x=0;x<320;x++){
            int p=320*y+x,k=160*(y/2)+x/2;
            int l=298*(clip.yuv[p]-16),u=clip.yuv[size+k]-128,v=clip.yuv[size+size/4+k]-128;
            clip.rgb[4*p]=std::clamp((l+409*v+128)>>8,0,255);
            clip.rgb[4*p+1]=std::clamp((l-100*u-208*v+128)>>8,0,255);
            clip.rgb[4*p+2]=std::clamp((l+516*u+128)>>8,0,255);
            clip.rgb[4*p+3]=255;
        }
        if(!clip.movie)clip.movie=upload({320,180,clip.rgb});
        else{glBindTexture(GL_TEXTURE_2D,clip.movie);glTexSubImage2D(GL_TEXTURE_2D,0,0,0,320,180,GL_RGBA,GL_UNSIGNED_BYTE,clip.rgb.data());}
        return clip.movie;
    }
    static Corners uv(Box u){return {V2{u[0],u[1]},V2{u[2],u[1]},V2{u[2],u[3]},V2{u[0],u[3]}};}
    static Corners corners(Box r){return uv({r[0],r[1],r[0]+r[2],r[1]+r[3]});}
    void quad(Corners xy,Box c,Corners tex,GLuint id){
        if(!id)return;
        if(verts.size()==4*quadCapacity)flush();
        if(id!=bound||runs.empty()||lastClip!=runs.back().scissor){
            bound=id;runs.push_back({id,GLint(verts.size()/4*6),0,lastClip});
        }
        runs.back().count+=6;
        for(unsigned i=0;i<4;++i)
            verts.push_back({xy[i].x,xy[i].y,tex[i].x,tex[i].y,c[0],c[1],c[2],c[3]});
    }
public:
    UiViewport ui;
    Painter(Display& d,Vfs& assets,const MenuLexicon& lexicon,const std::filesystem::path& path):
        defaultVideo(path),files(&assets),lex(lexicon),ui(d.w,d.h){
        program=glCreateProgram();
        auto compile=[&](GLenum type,const char* source){
            auto s=glCreateShader(type);glShaderSource(s,1,&source,nullptr);glCompileShader(s);
            glAttachShader(program,s);glDeleteShader(s);
        };
        compile(GL_VERTEX_SHADER,R"(
            attribute vec4 a,b;
            uniform vec3 viewport;
            uniform vec2 origin;
            varying mediump vec2 t;
            varying lowp vec4 c;
            void main(){
                vec2 pixel=origin+a.xy*viewport.z;
                if(viewport.z==1.)pixel=sign(pixel)*floor(abs(pixel)+.5);
                gl_Position=vec4(2.*pixel.x/viewport.x-1.,1.-2.*pixel.y/viewport.y,0.,1.);
                t=a.zw;c=b;
            })");
        compile(GL_FRAGMENT_SHADER,"precision mediump float; varying mediump vec2 t; varying lowp vec4 c; uniform sampler2D s; void main(){gl_FragColor=texture2D(s,t)*c;}");
        glBindAttribLocation(program,0,"a");glBindAttribLocation(program,1,"b");glLinkProgram(program);
        GLint ok=0;glGetProgramiv(program,GL_LINK_STATUS,&ok);demand(ok,"Menu shader link failed");
        glGenBuffers(1,&vbo);
        quads=quadIndices();
        viewport=glGetUniformLocation(program,"viewport");origin=glGetUniformLocation(program,"origin");
    }
    void begin(Vfs& v,const std::string& level={},bool backdrop=false){
        files=&v;prefix=level;
        glViewport(0,0,ui.width,ui.height);glUseProgram(program);glActiveTexture(GL_TEXTURE0);
        glDisable(GL_DEPTH_TEST);glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
        glUniform3f(viewport,ui.width,ui.height,ui.scale);
        glUniform2f(origin,ui.origin.x,ui.origin.y);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,quads);
        glBindBuffer(GL_ARRAY_BUFFER,vbo);
        glEnableVertexAttribArray(0);glEnableVertexAttribArray(1);glDisableVertexAttribArray(2);glDisableVertexAttribArray(3);
        glVertexAttribPointer(0,4,GL_FLOAT,GL_FALSE,sizeof(Vertex),nullptr);
        glVertexAttribPointer(1,4,GL_FLOAT,GL_FALSE,sizeof(Vertex),(void*)16);
        if(level.empty()&&!backdrop){glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT);}
    }
    void end(){
        clip({});flush();glDisable(GL_BLEND);
        // All quads have been submitted. A clip absent from this frame can
        // now release both its GL texture and its CPU decoder.
        for(auto it=movies.begin();it!=movies.end();){
            auto& clip=it->second;
            if(clip.drawn){clip.drawn=false;++it;continue;}
            if(clip.movie)glDeleteTextures(1,&clip.movie);
            it=movies.erase(it);
        }
    }
    bool introHasAudio()const{
        auto it=movies.find(":intro");
        return it!=movies.end()&&it->second.decoder.hasAudio();
    }
    bool intro(Vfs& assets,const std::filesystem::path& path,double age){
        auto [it,fresh]=movies.try_emplace(":intro");
        auto& clip=it->second;
        if(fresh)openMovie(clip,":intro",path);
        if(age>=clip.decoder.duration())return false;
        begin(assets);
        clip.drawn=true;
        const GLuint texture=binkFrame(clip,age);
        if(texture&&clip.decoder.duration()>0){
            const float h=std::min(ui.height,ui.width/clip.aspect)/ui.scale;
            const float w=h*clip.aspect;
            quad(corners({400-w/2,300-h/2,w,h}),{1,1,1,1},uv({0,0,1,1}),texture);
        }
        end();
        return texture&&clip.decoder.duration()>0;
    }
    // Called between begin/end, with the same level, archive order and GL
    // context used by the upcoming HUD. No draw or movie playback is queued.
    void warmHudImage(const std::string& name){
        if(!name.empty()&&(name.size()<4||canonical(name.substr(name.size()-4))!=".bik"))image(name);
    }
    void map(const GameplayMapFrame& map){
        clip(map.clip);
        for(auto& d:map.draws)quad(d.corners,d.rgba,d.uv,image(d.texture,d.repeat));
        clip({});
    }
    void rect(Box r,Box c,const std::string& name={},Box u={0,0,1,1}){
        quad(corners(r),c,uv(u),image(name));
    }
    void paint(const SpawnMenuFrame& f,const RetailFrontFrame* front=nullptr,const GameModActivation* game=nullptr){
        for(size_t i=0;i<f.draws.size();i++){
            auto& d=f.draws[i];auto r=d.rectangle;
            clip(d.clip);
            if(d.kind==SpawnMenuDraw::Kind::Texture){
                auto xy=corners(r);
                if(d.corners)for(int n=0;n<4;n++)xy[n]=V2{(*d.corners)[n][0],(*d.corners)[n][1]};
                // Load/LoadPicture and other variable pictures can refer
                // directly to an animated Bink texture without a BfBinkNode.
                const bool direct=front&&d.texture.size()>=4&&canonical(d.texture.substr(d.texture.size()-4))==".bik";
                auto id=front&&front->movies.count(i)?movieFrame(front->movies.at(i),game):
                        direct?movieFrame(d.texture,game):0;
                if(id)quad(xy,d.rgba,uv(d.uv),id);
                else if(!direct&&(!d.texture.empty()||!front||!front->movies.count(i)))
                    quad(xy,d.rgba,uv(d.uv),image(d.texture));
            }else{
                auto [it,added]=fonts.try_emplace(d.font);
                auto& font=it->second;
                if(added){
                    font=MenuFont::load(*files,d.font);
                    if(font.luminanceAlpha)for(size_t j=0;j<font.atlas.rgba.size();j+=4)
                        font.atlas.rgba[j]=font.atlas.rgba[j+1]=font.atlas.rgba[j+2]=255;
                    images["font:"+d.font]=upload(font.atlas);
                }
                auto id=images.at("font:"+d.font);
                auto text=d.localized?lex.at(d.text):menuUTF32(d.text);
                auto glyphs=font.layout(text,{r[0],r[1],r[2],r[3]},menuTextAlignment(d.style));
                auto pass=[&](float x,float y,Box color){
                    for(auto& g:glyphs){auto& b=g.rectangle;quad(corners({b.x+x,b.y+y,b.width,b.height}),color,uv(g.uv),id);}
                };
                if(d.textOutline||d.style=="BfChatListBox")for(auto& offset:menuTextOutlineOffsets())pass(offset[0],offset[1],{0,0,0,1});
                pass(0,0,d.rgba);
            }
        }
        clip({});
    }
};
}
