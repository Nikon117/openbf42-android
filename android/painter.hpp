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
    GLuint program=0,vbo=0,quads=0,bound=0,movie=0;
    GLint viewport=-1,origin=-1;
    std::ifstream video;
    FrontMovie clipMovie;
    std::string movieKey;
    bool binkMovie=false;
    int frameCount=0,lastFrame=-1;
    std::vector<uint8_t> yuv,rgb;
    std::chrono::steady_clock::time_point epoch=std::chrono::steady_clock::now();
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
    GLuint movieFrame(const std::string& stem,const GameModActivation* game){
        if(game){
            const auto key=game->mod().id+"/"+stem;
            if(movieKey!=key){
                flush();clipMovie.close();video.close();video.clear();
                if(movie){glDeleteTextures(1,&movie);movie=0;bound=0;}
                movieKey=key;frameCount=0;lastFrame=-1;
                auto path=modMedia(*game,stem,true);
                binkMovie=!path.empty()&&canonical(path.extension().string())==".bik";
                if(binkMovie){
                    if(!clipMovie.open(path))LOGI("Movie unavailable: %s",clipMovie.lastError().c_str());
                }else if(!path.empty()){
                    video.open(path,std::ios::binary|std::ios::ate);
                    if(video)frameCount=int(video.tellg()/(320*180*3/2));
                }
                LOGI("Movie %s -> %s",key.c_str(),path.c_str());
                epoch=std::chrono::steady_clock::now();
            }
        }
        if(binkMovie){
            double age=std::chrono::duration<double>(std::chrono::steady_clock::now()-epoch).count();
            if(auto img=clipMovie.frame(age)){
                if(!movie){
                    movie=upload(*img);
                    LOGI("Decoded movie %u x %u, %.2f s",img->width,img->height,clipMovie.duration());
                }else{
                    glBindTexture(GL_TEXTURE_2D,movie);
                    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,img->width,img->height,GL_RGBA,GL_UNSIGNED_BYTE,img->rgba.data());
                }
            }
            return movie;
        }
        if(!frameCount)return 0;
        auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-epoch).count();
        int frame=int(ms/40%frameCount);
        if(lastFrame==frame)return movie;
        lastFrame=frame;
        constexpr int size=320*180;
        yuv.resize(size*3/2);rgb.resize(size*4);
        video.seekg(frame*yuv.size());
        video.read(reinterpret_cast<char*>(yuv.data()),yuv.size());
        for(int y=0;y<180;y++)for(int x=0;x<320;x++){
            int p=320*y+x,k=160*(y/2)+x/2;
            int l=298*(yuv[p]-16),u=yuv[size+k]-128,v=yuv[size+size/4+k]-128;
            rgb[4*p]=std::clamp((l+409*v+128)>>8,0,255);
            rgb[4*p+1]=std::clamp((l-100*u-208*v+128)>>8,0,255);
            rgb[4*p+2]=std::clamp((l+516*u+128)>>8,0,255);
            rgb[4*p+3]=255;
        }
        if(!movie)movie=upload({320,180,rgb});
        else{glBindTexture(GL_TEXTURE_2D,movie);glTexSubImage2D(GL_TEXTURE_2D,0,0,0,320,180,GL_RGBA,GL_UNSIGNED_BYTE,rgb.data());}
        return movie;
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
        video(path,std::ios::binary|std::ios::ate),files(&assets),lex(lexicon),ui(d.w,d.h){
        if(video)frameCount=int(video.tellg()/(320*180*3/2));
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
    void end(){clip({});flush();glDisable(GL_BLEND);}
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
                auto id=front&&front->movies.count(i)?movieFrame(front->movies.at(i),game):0;
                quad(xy,d.rgba,uv(d.uv),id?id:image(d.texture));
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
