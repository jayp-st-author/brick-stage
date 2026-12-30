#include "geometry.h"
#include <cmath>

namespace video {
struct Vec {
    float x=0,y=0,z=0,w=0;
};
static float dot(Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static Vec rgb(u32 v){return {(v&31)/31.f,((v>>5)&31)/31.f,((v>>10)&31)/31.f};}
static Vec unpack(u32 v) {
    auto fixed=[](u32 x){return (int(x&1023)-int((x&512)<<1))/512.f;};
    return {fixed(v),fixed(v>>10),fixed(v>>20)};
}
struct Matrix {
    float f[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    Vec operator*(Vec v) const {
        auto row=[&](int i){return f[i]*v.x+f[i+4]*v.y+f[i+8]*v.z+f[i+12]*v.w;};
        return {row(0),row(1),row(2),row(3)};
    }
    Matrix operator*(const Matrix& right) const {
        Matrix out;
        for(int i=0;i<16;i+=4){
            auto v=(*this)*Vec{right.f[i],right.f[i+1],right.f[i+2],right.f[i+3]};
            out.f[i]=v.x;out.f[i+1]=v.y;out.f[i+2]=v.z;out.f[i+3]=v.w;
        }
        return out;
    }
};

struct Geometry {
    Scene scene;
    Matrix projection,model,normal,texture,projStack,texStack,models[32],normals[32];
    unsigned mode=0,depth=0,projDepth=0;
    u32 pending=0,words[32],received=0;
    int active=0;
    u32 attr=0,next=0,param=0,palette=0;
    Vec input,coord,uv,color{1,1,1},light[4],tint[4],diffuse,ambient,specular,emission;
    int kind=0,index=0;
    Point last[4];
    bool stage=false;
    bool useShine=false;
    u8 shine[128]{};
    void transform(GameData& g,int id) {
        if(id==0x10) {mode=words[0]&3;return;}
        auto& m=mode==0?projection:mode==3?texture:model;
        if(id<=0x14) {
            int n=words[0]&31;
            bool save=id==0x11 || id==0x13;
            if(!mode) {
                if(save){projStack=projection;projDepth=1;}
                else {projection=projStack;projDepth=0;}
            } else if(mode==3) {
                if(save)texStack=texture;else texture=texStack;
            } else {
                if(id==0x11){n=depth;depth=(depth+1)&31;}
                if(id==0x12)n=depth=(depth-words[0])&31;
                if(save){models[n]=model;normals[n]=normal;}
                else {model=models[n];normal=normals[n];}
            }
            auto& p=g.ports[0];
            p.set(0x600,(p.read(0x600)&~0x3f00u)|(depth<<8)|(projDepth<<13));
            return;
        }
        Matrix mat;
        if(id>=0x16 && id<=0x1a) {
            int rows=id==0x16 || id==0x18?4:3;
            int cols=id==0x1a?3:4;
            for(int i=0;i<rows*cols;i++)mat.f[i/rows*4+i%rows]=s32(words[i])/4096.f;
        }
        if(id==0x1b || id==0x1c)
            for(int i=0;i<3;i++)mat.f[id==0x1b?5*i:12+i]=s32(words[i])/4096.f;
        m=id>=0x18?m*mat:mat;
        if(mode==2 && id!=0x1b && id!=0x1c)normal=id>=0x18?normal*mat:mat;
    }
    void shade(Vec n) {
        if(param>>30==2) {
            auto p=texture*n;
            uv={coord.x+p.x/16,coord.y+p.y/16};
        }
        n=normal*n;
        color=emission;
        for(int i=0;i<4;i++) if(attr&(1<<i)) {
            auto dir=light[i];
            float li=std::max(0.f,-dot(n,dir));
            dir.z-=1;
            float h=std::max(0.f,-dot(n,dir)*.5f);
            float gloss=std::max(0.f,2*h*h-1);
            if(stage) {
                // DS specular uses the squared half-vector projection, normalized by the light angle.
                gloss=li>0 && dir.z<0?std::clamp(-4*h*h/dir.z-1,0.f,1.f):0.f;
                if(useShine)gloss=shine[std::min(127,int(gloss*128))]/256.f;
            }
            color.x+=tint[i].x*(ambient.x+li*diffuse.x+gloss*specular.x);
            color.y+=tint[i].y*(ambient.y+li*diffuse.y+gloss*specular.y);
            color.z+=tint[i].z*(ambient.z+li*diffuse.z+gloss*specular.z);
        }
    }
    void vertex() {
        input.w=1;
        auto p=projection*(model*input);
        if(stage && projection.f[11]!=0 && p.w>0) {
            // DS viewport coordinates truncate to pixels. GLES samples at their centers.
            p.x=(std::floor(128*p.x/p.w)+.5f)*p.w/128;
            p.y=-(std::floor(-96*p.y/p.w)+.5f)*p.w/96;
        }
        if(param>>30==3) {
            auto t=texture*Vec{input.x,input.y,input.z,0};
            uv={coord.x+t.x/16,coord.y+t.y/16};
        }
        float alpha=((attr>>16)&31)/31.f;
        last[index&3]={p.x,-p.y,p.z,p.w,std::min(1.f,color.x),std::min(1.f,color.y),std::min(1.f,color.z),
            alpha?alpha:1.f,uv.x/(8<<(param>>20&7)),uv.y/(8<<(param>>23&7)),
            (param>>26&7)?1.f:-1.f,float(attr>>4&3)};
        ++index;
        int size=3+(kind&1);
        if(index<size || (kind<2?index%size:kind==3 && index&1))return;
        if(!(attr&192) || scene.vertices.size()>65536)return;
        if(scene.draws.empty() || scene.draws.back().attr!=attr || scene.draws.back().param!=param ||
            scene.draws.back().palette!=palette)
            scene.draws.push_back({attr,param,palette,int(scene.vertices.size()),0});
        int order[]={0,1,2,3};
        if(kind==2 && !(index&1))std::swap(order[0],order[1]);
        if(kind==3)std::swap(order[2],order[3]);
        auto emit=[&](int i){
            scene.vertices.push_back(last[(index-size+order[i])&3]);
            ++scene.draws.back().count;
        };
        if(!alpha) for(int i=0;i<size;i++){emit(i);emit((i+1)%size);}
        else {
            emit(0);emit(1);emit(2);
            if(size==4){emit(0);emit(2);emit(3);}
        }
    }
    void execute(GameData& g,int id) {
        u32 v=words[0];
        auto x=s16(v)/4096.f,y=s16(v>>16)/4096.f;
        if(id>=16 && id<=28){transform(g,id);return;}
        switch(id) {
        case 0x20:color=rgb(v);break;
        case 0x21:shade(unpack(v));break;
        case 0x22:
            coord={x*256,y*256,1.f/16,1.f/16};
            uv=param>>30==1?texture*coord:coord;
            break;
        case 0x23:input={x,y,s16(words[1])/4096.f};vertex();break;
        case 0x24:{auto q=unpack(v);input={q.x*8,q.y*8,q.z*8};vertex();break;}
        case 0x25:input.x=x;input.y=y;vertex();break;
        case 0x26:input.x=x;input.z=y;vertex();break;
        case 0x27:input.y=x;input.z=y;vertex();break;
        case 0x28:{
            auto d=unpack(v);
            input.x+=d.x/8;input.y+=d.y/8;input.z+=d.z/8;
            vertex();break;
        }
        case 0x29:next=v;break;
        case 0x2a:param=v;break;
        case 0x2b:palette=v&8191;break;
        case 0x30:diffuse=rgb(v);ambient=rgb(v>>16);if(v&32768)color=diffuse;break;
        case 0x31:specular=rgb(v);emission=rgb(v>>16);useShine=v&32768;break;
        case 0x32:light[v>>30]=normal*unpack(v);break;
        case 0x33:tint[v>>30]=rgb(v);break;
        case 0x34:memcpy(shine,words,sizeof shine);break;
        case 0x40:stage=stageCapture(g);attr=next;kind=v&3;index=0;break;
        case 0x50:g.swap=true;break;
        case 0x70:{
            auto& p=g.ports[0];
            auto clip=projection*model;
            unsigned mask=63;
            for(int i=0;i<8;i++) {
                Vec corner{x+(i&1?s16(words[1]>>16)/4096.f:0),y+(i&2?s16(words[2])/4096.f:0),
                           s16(words[1])/4096.f+(i&4?s16(words[2]>>16)/4096.f:0),1};
                auto v=clip*corner;
                mask&=(v.x>v.w)|((v.x< -v.w)<<1)|((v.y>v.w)<<2)|((v.y< -v.w)<<3)|((v.z>v.w)<<4)|((v.z< -v.w)<<5);
            }
            p.set(0x600,(p.read(0x600)&~2u)|(!mask<<1));break;
        }
        case 0x71:{
            Vec v=projection*(model*Vec{x,y,s16(words[1])/4096.f,1});
            int offset=0x620;
            for(float t:{v.x,v.y,v.z,v.w}){g.ports[0].set(offset,std::lround(t*4096));offset+=4;}
            break;
        }
        }
    }
};
static Geometry gx,paused;
Scene& geometry(){return gx.scene;}
void reset(){gx=Geometry{};}
void beginPreview(){paused=std::move(gx);reset();}
void endPreview(){gx=std::move(paused);}
void matrix(GameData& g) {
    auto& p=g.ports[0];
    Matrix clip=gx.projection*gx.model;
    for(int i=0;i<16;i++)p.set(0x640+i*4,std::lround(clip.f[i]*4096));
    for(int i=0;i<9;i++)p.set(0x680+i*4,std::lround(gx.normal.f[i/3*4+i%3]*4096));
}
static unsigned length(int id) {
    switch(id) {
    case 0:case 0x11:case 0x15:case 0x41:return 0;
    case 0x16:case 0x18:return 16;
    case 0x17:case 0x19:return 12;
    case 0x1a:return 9;
    case 0x1b:case 0x1c:case 0x70:return 3;
    case 0x23:case 0x71:return 2;
    case 0x34:return 32;
    default:return 1;
    }
}
void command(GameData& g,int port,u32 v) {
    if(port<0x440 && !gx.active)gx.pending=v;
    else {
        if(!gx.active)gx.active=(port-0x400)/4;
        gx.words[gx.received++]=v;
        if(gx.received<length(gx.active))return;
        gx.execute(g,gx.active);
        gx.active=gx.received=0;
    }
    while(gx.pending) {
        int id=gx.pending&255;
        gx.pending>>=8;
        if(length(id)){gx.active=id;break;}
        if(id)gx.execute(g,id);
    }
}
}

