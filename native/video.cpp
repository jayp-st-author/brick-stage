#include "video.h"
#include "geometry.h"
#include <unordered_map>
#include <chrono>
#include "gl.h"
#include <algorithm>
#include <vector>
#include <mutex>
#include <atomic>

namespace video {
static u64 micros() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}
static unsigned scenes, triangles, readbacks, batchesDrawn;
static u64 drawTime, readTime;

static GLuint program(const char* vert, const char* frag) {
    GLuint id = glCreateProgram();
    for (auto kind : {GL_VERTEX_SHADER,GL_FRAGMENT_SHADER}) {
        GLuint s = glCreateShader(kind);
        auto text = kind==GL_VERTEX_SHADER ? vert : frag;
        glShaderSource(s,1,&text,nullptr);
        glCompileShader(s);
        GLint ok;
        glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
        if (!ok) {
            char why[1024]{};
            glGetShaderInfoLog(s,sizeof(why),nullptr,why);
            INFO("GLES shader %s",why);
        }
        glAttachShader(id,s);
        glDeleteShader(s);
    }
    glLinkProgram(id);
    GLint ok;
    glGetProgramiv(id,GL_LINK_STATUS,&ok);
    if (!ok) { glDeleteProgram(id); return 0; }
    return id;
}

struct Renderer {
    GLuint shader=0, buffer=0, empty=0, samplers[16]{};
    GLint alpha, toon, highlight, xScale, zBias;
    std::unordered_map<u64,GLuint> cache;
    unsigned stamp=0;
    void clear(){
        for(auto& t:cache) glDeleteTextures(1,&t.second);
        cache.clear();
    }
    GLuint texture(GameData& g,u32 param,u32 palette);
    bool init() {
        shader=program(R"(#version 300 es
layout(location=0) in vec4 pos;
layout(location=1) in vec4 tint;
layout(location=2) in vec4 st;
uniform float xScale;
uniform float zBias;
out vec4 col;
out vec3 uv;
flat out int mode;
void main() {
    gl_Position=pos;
    gl_Position.x*=xScale;
    gl_Position.z+=zBias*pos.w;
    col=tint; uv=st.xyz; mode=int(st.w);
})", R"(#version 300 es
precision highp float;
uniform highp sampler2D atlas;
uniform float cutoff;
uniform vec3 toon[32];
uniform bool highlight;
in vec4 col;
in vec3 uv;
flat in int mode;
out vec4 pixel;
void main() {
    vec4 c=col;
    vec3 ramp=toon[clamp(int(c.r*32.),0,31)];
    if(mode==2) c.rgb=highlight ? c.rrr : ramp;
    if(uv.z>=0.) {
        vec4 tex=texture(atlas,uv.xy);
        if((mode&1)==1) c.rgb=mix(c.rgb,tex.rgb,tex.a);
        else c*=tex;
    }
    if(mode==2 && highlight) c.rgb+=ramp;
    if(c.a<=cutoff) discard;
    pixel=c;
})");
        if (!shader) return false;
        xScale=glGetUniformLocation(shader,"xScale");
        zBias=glGetUniformLocation(shader,"zBias");
        alpha=glGetUniformLocation(shader,"cutoff");
        toon=glGetUniformLocation(shader,"toon[0]");
        highlight=glGetUniformLocation(shader,"highlight");
        glGenBuffers(1,&buffer);
        glGenSamplers(16,samplers);
        for (int flags=0;flags<16;flags++) {
            auto wrap=[&](int axis) {
                return (flags&axis) ? ((flags&(4*axis)) ? GL_MIRRORED_REPEAT : GL_REPEAT) : GL_CLAMP_TO_EDGE;
            };
            GLuint s=samplers[flags];
            glSamplerParameteri(s,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glSamplerParameteri(s,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
            glSamplerParameteri(s,GL_TEXTURE_WRAP_S,wrap(1));
            glSamplerParameteri(s,GL_TEXTURE_WRAP_T,wrap(2));
        }
        glGenTextures(1,&empty);
        glBindTexture(GL_TEXTURE_2D,empty);
        glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,1,1);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDisable(GL_DITHER);
        glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ONE,GL_ONE);
        glBlendEquationSeparate(GL_FUNC_ADD,GL_MAX);
        glBindBuffer(GL_ARRAY_BUFFER,buffer);
        for (int i=0;i<3;++i) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i,4,GL_FLOAT,GL_FALSE,sizeof(Point),(void*)(i*4*sizeof(float)));
        }
        return !glGetError();
    }

};
static Renderer renderer;
static u32 rgba(u16 v,u32 alpha=255) {
    u32 c=((v&31)<<3)|((v&992)<<6)|((v&31744)<<9);
    return c|((c>>5)&0x070707)|(alpha<<24);
}
GLuint Renderer::texture(GameData& g,u32 param,u32 palette) {
    unsigned kind=param>>26&7;
    if(!kind)return empty;
    u64 key=join(param&0x3ff0ffff,palette);
    if(auto it=cache.find(key);it!=cache.end())return it->second;
    auto tex=[&](u32 i)->u32{
        auto p=g.textures[(i>>14)&31];
        return p?p[i&16383]:0;
    };
    int w=8<<(param>>20&7),h=8<<(param>>23&7);
    u32 base=(param&65535)*8;
    auto color=[&](int i,int a=255){
        u32 address=palette*(kind==2?8:16)+2*i;
        auto p=g.colors[(address>>14)&7];
        return p?rgba(fetch<u16>(p+(address&16383)),a):0u;
    };
    std::vector<u32> data(w*h);
    for(int i=0;i<w*h;i++) {
        if(kind==7) {
            u16 rgb=tex(base+i*2)|(tex(base+i*2+1)<<8);
            data[i]=rgba(rgb,(rgb&32768)?255:0);
        } else if(kind==5) {
            int x=i%w,y=i/w;
            u32 at=base+((y/4)*w+(x&~3));
            u32 aux=0x20000+((at>>1)&0xffff)+((at&0x40000)>>2);
            int code=tex(aux)|(tex(aux+1)<<8);
            int off=(code&16383)*2,k=code>>14;
            int idx=tex(at+(y&3))>>((x&3)*2)&3;
            if(idx==3 && k<2)data[i]=0;
            else if(!(k&1) || idx<2)data[i]=color(off+idx);
            else {
                u32 a=color(off),b=color(off+1);
                u32 ratio=k==1?4:idx==2?5:3;
                u32 c=0xff000000;
                for(int s:{0,8,16})c|=((((a>>s)&255)*ratio+((b>>s)&255)*(8-ratio))/8)<<s;
                data[i]=c;
            }
        } else if(kind==1 || kind==6) {
            int v=tex(base+i);
            data[i]=kind==1?color(v&31,(v>>5)*255/7):color(v&7,(v>>3)*255/31);
        } else {
            int bits=1<<(kind-1);
            int idx=tex(base+i*bits/8)>>((i*bits)&7)&((1<<bits)-1);
            data[i]=!idx && (param&(1<<29))?0:color(idx);
        }
    }
    GLuint id;
    glGenTextures(1,&id);
    glBindTexture(GL_TEXTURE_2D,id);
    glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,w,h);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,GL_RGBA,GL_UNSIGNED_BYTE,data.data());
    cache.emplace(key,id);
    return id;
}

static void placeHud(Scene& list,Size size,bool menu) {
    if(size.w==256)return;
    for(auto& draw:list.draws) {
        auto v=list.vertices.data()+draw.first;
        if(v->w!=1.f)continue;
        unsigned id=(draw.attr>>24)&63;
        // Centered messages reuse meter and score IDs. Anchor only the corner groups.
        int side=0;
        if(menu) {
            // Club select is a wall of 64 px tiles with separate badges and text.
            if(id==6 && (draw.param>>16)==0x31bf) {
                float scale=size.w/256.f;
                for(int i=0;i<draw.count;i++) {v[i].x*=scale;v[i].y*=scale;}
                continue;
            }
            if(id==8 || id==42 || id==46 || id==50 || id==20)side=1;
            else if(id==44 || id==48 || (id>=52 && v->x<0))side=-1;
            else if((id==10 || id==14 || id==16) && v->y<0)side=-1;
            else if(id==2 && v->y<-.35f) {
                float x=0;
                for(int i=0;i<draw.count;i++)x+=v[i].x;
                if(x>draw.count*.1f)side=1;
                else if(x<-draw.count*.1f)side=-1;
            }
        }
        else if(id>=42 && id<=54 && v->x<-.5f)side=-1;
        else if(((id>=33 && id<=41) || id>=58) && v->y<-.4f)side=1;
        else continue;
        for(int i=0;i<draw.count;i++)v[i].x+=side*((size.w-256)/256.f);
    }
}

void scene(GameData& g,u32* pixels,Size size) {
    auto start=micros();
    auto& p=g.ports[0];
    auto& gl=renderer;
    auto& list=geometry();
    if(gl.stamp!=g.writes || gl.cache.size()>512) {gl.clear();gl.stamp=g.writes;}
    ++scenes;
    glUseProgram(gl.shader);
    glViewport(0,0,size.w,size.h);
    glUniform1f(gl.xScale,256.f/size.w);
    placeHud(list,size,!(p.read(0)&0x20000));
    glDepthMask(GL_TRUE);
    u32 c=p.read(0x350);
    int flags=p.half(0x60);
    glClearColor((c&31)/31.f,((c>>5)&31)/31.f,((c>>10)&31)/31.f,((c>>16)&31)/31.f);
    glClearDepthf(((p.half(0x354)&32767)*512+511)/16777215.f);
    bool stage=stageCapture(g);
    int mark=0;
    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT|(stage?GL_STENCIL_BUFFER_BIT:0));
    glUniform1f(gl.alpha,(flags&4)?(p.data[0x340]&31)/31.f:0.f);
    glUniform1i(gl.highlight,!!(flags&2));
    float colors[96];
    for(int i=0;i<96;++i)colors[i]=((p.half(0x380+2*(i/3))>>(5*(i%3)))&31)/31.f;
    glUniform3fv(gl.toon,32,colors);
    glBufferData(GL_ARRAY_BUFFER,list.vertices.size()*sizeof(Point),list.vertices.data(),GL_STREAM_DRAW);
    for(int pass=0;pass<2;pass++) for(auto& d:list.draws) {
        int opacity=d.attr>>16&31;
        int format=d.param>>26&7;
        bool alpha=(opacity && opacity!=31) || ((format==1 || format==6) && !(d.attr&16));
        if(alpha!=pass)continue;
        if((d.attr&48)==48 && !(d.attr&0x3f000000))continue;
        GLuint tex=gl.texture(g,d.param,d.palette);
        glBindTexture(GL_TEXTURE_2D,tex);
        glBindSampler(0,gl.samplers[(d.param>>16)&15]);
        if(alpha && (flags&8))glEnable(GL_BLEND);else glDisable(GL_BLEND);
        glDepthMask(!alpha || (d.attr&2048));
        if((d.attr&192)==192)glDisable(GL_CULL_FACE);
        else {glEnable(GL_CULL_FACE);glCullFace((d.attr&128)?GL_FRONT:GL_BACK);}
        auto draw=[&]{glDrawArrays(opacity?GL_TRIANGLES:GL_LINES,d.first,d.count);};
        if(stage && (d.attr&0x4000)) {
            // Face decals pass within +/-512 units of the head's 24-bit depth.
            constexpr float bias=512.f/8388608;
            if(mark==255){glClear(GL_STENCIL_BUFFER_BIT);mark=0;}
            glEnable(GL_STENCIL_TEST);
            glStencilFunc(GL_ALWAYS,++mark,255);
            glStencilOp(GL_KEEP,GL_KEEP,GL_REPLACE);
            glColorMask(false,false,false,false);
            glDepthMask(false);
            glDepthFunc(GL_GEQUAL);
            glUniform1f(gl.zBias,bias);
            draw();
            glStencilFunc(GL_EQUAL,mark,255);
            glColorMask(true,true,true,true);
            glDepthFunc(GL_LEQUAL);
            glUniform1f(gl.zBias,-bias);
            draw();
            glUniform1f(gl.zBias,0);
            glDisable(GL_STENCIL_TEST);
        } else draw();
        if(opacity)triangles+=d.count/3;
        ++batchesDrawn;
    }
    list.draws.clear();
    list.vertices.clear();
    auto before=micros();
    drawTime+=before-start;
    glReadPixels(0,0,size.w,size.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    readTime+=micros()-before;
    for(int i=0;i<size.count();i++){
        auto p=pixels[i];
        pixels[i]=(p&0xff00ff00)|((p&255)<<16)|((p>>16)&255);
    }
    ++readbacks;
}


#ifdef __ANDROID__
static EGLDisplay egl;
static EGLContext context;
static EGLSurface surface;

static bool openStage() {
    egl=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLConfig config;
    EGLint count;
    const EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_DEPTH_SIZE,24,
        EGL_STENCIL_SIZE,8,EGL_SAMPLE_BUFFERS,0,EGL_NONE};
    if (!eglInitialize(egl,nullptr,nullptr) || !eglChooseConfig(egl,attrs,&config,1,&count) || !count) return false;
    const EGLint pbuf[]={EGL_WIDTH,maxWidth,EGL_HEIGHT,maxHeight,EGL_NONE};
    surface=eglCreatePbufferSurface(egl,config,pbuf);
    const EGLint es[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    context=eglCreateContext(egl,config,EGL_NO_CONTEXT,es);
    return context && surface && eglMakeCurrent(egl,surface,surface,context);
}

void shutdown() {
    if (!egl) return;
    eglMakeCurrent(egl,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    if (surface) eglDestroySurface(egl,surface);
    if (context) eglDestroyContext(egl,context);
    eglTerminate(egl);
    egl=nullptr;
    surface=nullptr;
    context=nullptr;
}
#else
#define X(type,name) type name;
GL_CALLS(X)
#undef X

// Give the calling thread its own GLES 3 context on a window.
HDC attach(HWND window) {
    static std::mutex lock;
    std::lock_guard<std::mutex> guard(lock);
    HDC dc=GetDC(window);
    PIXELFORMATDESCRIPTOR format{sizeof format,1,PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER,PFD_TYPE_RGBA,32};
    if (!GetPixelFormat(dc) && !SetPixelFormat(dc,ChoosePixelFormat(dc,&format),&format)) return nullptr;
    HGLRC basic=wglCreateContext(dc);
    if (!basic || !wglMakeCurrent(dc,basic)) return nullptr;
    const auto create=reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARBPROC>(wglGetProcAddress("wglCreateContextAttribsARB"));
    const int es[]={WGL_CONTEXT_MAJOR_VERSION_ARB,3,WGL_CONTEXT_MINOR_VERSION_ARB,0,
        WGL_CONTEXT_PROFILE_MASK_ARB,WGL_CONTEXT_ES2_PROFILE_BIT_EXT,0};
    // Without the ES profile the desktop context still takes these shaders from OpenGL 4.3 on.
    if (HGLRC context=create?create(dc,nullptr,es):nullptr) {
        wglMakeCurrent(dc,context);
        wglDeleteContext(basic);
    }
#define X(type,name) if (!(name=reinterpret_cast<type>(wglGetProcAddress(#name)))) return nullptr;
    GL_CALLS(X)
#undef X
    return dc;
}

void detach() {
    HGLRC context=wglGetCurrentContext();
    wglMakeCurrent(nullptr,nullptr);
    if (context) wglDeleteContext(context);
}

HWND stageWindow;
static bool openStage() {
    if (!attach(stageWindow)) return false;
    // A window can be covered or minimized, so its own pixels cannot be read back.
    GLuint frame, buffers[2];
    glGenFramebuffers(1,&frame);
    glBindFramebuffer(GL_FRAMEBUFFER,frame);
    glGenRenderbuffers(2,buffers);
    for (int i=0;i<2;++i) {
        glBindRenderbuffer(GL_RENDERBUFFER,buffers[i]);
        glRenderbufferStorage(GL_RENDERBUFFER,i?GL_DEPTH24_STENCIL8:GL_RGBA8,maxWidth,maxHeight);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER,i?GL_DEPTH_STENCIL_ATTACHMENT:GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,buffers[i]);
    }
    return glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE;
}

void shutdown() { detach(); }
#endif

bool init() {
    if (!openStage()) return false;
    reset();
    renderer=Renderer{};
    if(!renderer.init())return false;
    scenes=triangles=readbacks=batchesDrawn=0;
    readTime=drawTime=0;
    INFO("Stage GLES %s",glGetString(GL_RENDERER));
    return true;
}

void report() {
    INFO("GLES scenes %u triangles %u captures %u error %x batches %u submit %lld ms read %lld ms",
        scenes,triangles,readbacks,glGetError(),batchesDrawn,(long long)drawTime/1000,(long long)readTime/1000);
    drawTime=readTime=batchesDrawn=0;
}

// Publish the newest pair only. Neither Android display can block the game on swap.
static Picture latest[2];
static std::atomic<Size> requested[3]{Size{},Size{},Size{}};
static std::atomic<MenuRows> touchRows{MenuRows{}};
static std::mutex frameLock;
Size target(int panel) { return requested[panel].load(std::memory_order_relaxed); }
void Picture::copy(const Picture& from) {
    size=from.size;
    highway=from.highway;
    rows=from.rows;
    memcpy(pixels,from.pixels,size.count()*sizeof(u32));
}
int updated;
void present(const Picture& top,const Picture& bottom,int changed) {
    updated=changed;
    std::lock_guard<std::mutex> lock(frameLock);
    if(changed&1)latest[0].copy(top);
    if(changed&2)latest[1].copy(bottom);
}

// Each panel owns its own GL thread and context.
static thread_local GLint extent;
bool initPanel() {
    GLuint screen = program(R"(#version 300 es
out vec2 uv;
uniform vec4 extent;
void main() {
    vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
    uv=extent.zw+vec2(p.x,1.-p.y)*extent.xy;
    gl_Position=vec4(p*2.-1.,0.,1.);
})",R"(#version 300 es
precision highp float;
in vec2 uv;
uniform sampler2D panel;
out vec4 pixel;
void main() { pixel=texture(panel,uv).bgra; }
)");
    if (!screen) return false;
    glUseProgram(screen);
    extent=glGetUniformLocation(screen,"extent");
    GLuint tex;
    glGenTextures(1,&tex);
    glBindTexture(GL_TEXTURE_2D,tex);
    glTexStorage2D(GL_TEXTURE_2D,1,GL_RGBA8,maxWidth,maxHeight);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glClearColor(0,0,0,1);
    return !glGetError();
}

int drawPanel(int width,int height,int mode,int layout) {
    thread_local Picture snapshot[2];
    const bool both = mode==2;
    const int panels = both?2:1, area = width/panels;
    {
        std::lock_guard<std::mutex> lock(frameLock);
        for(int i=0;i<panels;i++) {
            int index=both?i:mode;
            Size fit=both?Size{}:Size::fit(width,height,index==1);
            requested[index].store(layout&1?fit:Size{},std::memory_order_relaxed);
            if(index==0)requested[Stage].store(layout&2?fit:Size{},std::memory_order_relaxed);
            snapshot[i].copy(latest[index]);
        }
    }
    glClear(GL_COLOR_BUFFER_BIT);
    int touchHeight=0;
    for(int i=0;i<panels;i++) {
        Size s=snapshot[i].size;
        int w=std::min(area,height*s.w/192), h=w*s.h/s.w;
        if(s.w!=256) {
            if(area-w<=height/192)w=area;
            if(height-h<=area/256)h=height;
        }
        if(mode==1) {
            touchHeight=h=snapshot[i].lowerHeight(w,height,layout&4);
            touchRows.store(snapshot[i].rows,std::memory_order_relaxed);
        }
        glViewport(i*area+(area-w)/2,(height-h+1)/2,w,h);
        // Trim only the fractional outer texels needed to keep menu pixels square.
        float cols=s.w,rows=s.h;
        if(w>0 && h>0) {
            if(s.w>256)cols=std::min(cols,192.f*w/h);
            if(s.h>192)rows=std::min(rows,256.f*h/w);
        }
        glUniform4f(extent,cols/maxWidth,rows/maxHeight,(s.w-cols)/(2*maxWidth),(s.h-rows)/(2*maxHeight));
        glTexSubImage2D(GL_TEXTURE_2D,0,0,0,s.w,s.h,GL_RGBA,GL_UNSIGNED_BYTE,snapshot[i].pixels);
        glDrawArrays(GL_TRIANGLES,0,3);
    }
    return touchHeight;
}
int touchRow(int y,int width,int height) {
    auto rows=touchRows.load(std::memory_order_relaxed);
    if(!rows.pad)return y*192/height;
    return rows.original(int(96+rows.pad+(y+.5f-height*.5f)*256.f/width));
}
}
