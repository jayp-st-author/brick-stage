#include "runtime.h"
#include "video.h"
#include "geometry.h"
#include "menu.h"

namespace menu {
int option=-1;
void (*compose)(const video::Picture&,const video::Picture&,int);
}

namespace video {
constexpr int count=256*192;
struct Panels {
    u32 stage[count];
    Picture buffers[2],menuScene;
};
static Panels live;
static Panels* panels=&live;
void menuPanels(bool start) {
    static Panels trial;
    panels=start?&trial:&live;
}
bool optionsOpen;

static u32 expand(unsigned v) {
    u32 rgb=((v&31)<<19)|((v&992)<<6)|((v>>7)&248);
    return 0xff000000|rgb|((rgb>>5)&0x070707);
}
static u32 blend(u32 a,u32 b,int x,int y) {
    u32 out=0xff000000;
    for(int s:{0,8,16})
        out|=std::min(255u,(((a>>s)&255)*x+((b>>s)&255)*y)>>4)<<s;
    return out;
}
struct Layer {
    GameData& g;
    const u8* regs;
    const u8* palette;
    bool sub;
    u32 control;
    u32 *dst;
    u8 under[maxWidth*maxHeight];
    u16 effects,ratio;
    Size size;
    MenuRows rows;
    bool useScene=false;
    int ribbon=-1,firstBar=-1,frame=-1;
    bool results=false,keyboard=false;
    int inset() const {return (size.w-256)/2;}
    u32 read(int pos) const {return fetch<u32>(regs+pos);}
    u16 half(int pos) const {return fetch<u16>(regs+pos);}
    int byte(int base,int pos) const {
        auto p=g.pages[base+((pos>>14)&127)];
        return p?p[pos&16383]:0;
    }
    void layout() {
        bool options=sub && control==0xc0211850;
        if(!options && size.w==256 && size.h==192)return;
        // Recognize the game's tiled title bar, independently of its text and language.
        auto table=g.objects+(sub?1024:0);
        u64 upper=0;
        bool songList=false;
        int labels=0;
        if(control&4096)for(int i=0;i<128;++i) {
            auto obj=table+i*8;
            int a=fetch<u16>(obj),b=fetch<u16>(obj+2),c=fetch<u16>(obj+4);
            if((a&768)==512)continue;
            // The three Options rows and Back legend are the same in every language.
            if(options && (c&3072)==1024) {
                if((a&0xc0ff)==57)labels|=1;
                if((a&0xc0ff)==92)labels|=2;
                if((a&0xc0ff)==128)labels|=4;
                if((a&0xc0ff)==0x40b1)labels|=8;
            }
            // The two-row command legend distinguishes song lists from rolling credits.
            if((a&0xc0ff)==0x40a3 && (c&3072)==1024)songList=true;
            if((c&3072)<2048)continue;
            int group=c>>10;
            if((a&0xc0ff)==0x4000 && (b&511)==0 && ((b>>14)==1 || (b>>14)==3)) {
                ribbon=group;
                firstBar=i;
            }
            if((a&255)<16 || (a&255)>240)upper|=1ull<<group;
            // The framed lists have a tiled panel extending down to the footer.
            if((a&255)>=104 && (a&255)<=128 && (b>>14)==3 && (a>>14)==0 && (upper>>group&1))
                frame=group;
        }
        if(options)optionsOpen=labels==15;
        results=control==0x11830;
        keyboard=control==0x40211850 && ribbon<0;
        rows.pad=(size.h-192)/2;
        if(results) {rows.header=58;rows.footer=153;}
        else if(keyboard) {rows.header=34;rows.footer=159;}
        else if(ribbon>=0 || (control&1024 && !(control&512))) {
            rows.header=28;rows.footer=169;
        } else if(songList) {
            rows.header=20;rows.footer=157;
        }
    }
    void pixel(int i,u32 color,int layer,bool translucent=false) {
        int type=(effects>>6)&3;
        bool first=effects&(1<<layer),second=effects&(256<<under[i]);
        if(second && (translucent || (type==1 && first)))
            color=blend(color,dst[i],std::min(16,ratio&31),std::min(16,(ratio>>8)&31));
        else if(first && type>=2) {
            int k=std::min(16,regs[0x54]&31);
            color=blend(color,type==2?0xffffff:0,16-k,k);
        }
        dst[i]=color;
        under[i]=layer;
    }
    // Only continue the texture inside the panel. Titles, lists and icons are separate layers.
    void panelPixel(int x,int y,u32 color,int layer) {
        int pad=rows.pad;
        int a=results?74:56,b=136;
        int dest=y+(y>=a?pad:0)+(y>=b?pad:0);
        pixel(dest*256+x,color,layer);
        if(y>=a && y<a+pad)pixel((a+pad-1-(y-a))*256+x,color,layer);
        if(y<b && y>=b-pad)pixel((b+pad+(b-1-y))*256+x,color,layer);
    }
    void tilePixel(int x,int y,u32 color,int layer) {
        int dx=inset(),dy=rows.pad;
        if(dx) {
            int i=y*size.w;
            // Move the end caps of the three results bars, continuing their plain centers.
            int end=layer==3 && y>=58?32:0;
            pixel(i+x+(x<end?0:x>=256-end?2*dx:dx),color,layer);
            if(x>=end && x<end+dx)pixel(i+2*end+dx-1-x,color,layer);
            if(x<256-end && x>=256-end-dx)pixel(i+dx+511-2*end-x,color,layer);
        } else if(dy && keyboard && layer==3) {
            int row=y+rows.offset(y);
            pixel(row*256+x,color,layer);
            if(y==rows.header-1 || y==rows.footer-1)
                for(int j=1;j<=dy;++j)pixel((row+j)*256+x,color,layer);
        } else if(dy && (results || (layer==2 && rows.header==28))) {
            panelPixel(x,y,color,layer);
        } else {
            if(dy && (control&0x600)==0x600 && (layer==1 || layer==2))
                dy=y<96?0:2*dy;
            pixel((y+dy)*256+x,color,layer);
            if(layer==3 && dy) {
                if(y<dy)pixel((dy-1-y)*256+x,color,layer);
                if(y>=192-dy)pixel((383+dy-y)*256+x,color,layer);
            }
        }
    }
    void background(int layer) {
        int base=sub?128:0;
        int attr=half(8+layer*2);
        int x=half(16+layer*4),y=half(18+layer*4);
        if(!sub && !layer && (control&8)) {
            auto& menuScene=panels->menuScene;
            if(useScene && !x && menuScene.size.w==size.w) {
                for(int i=0;i<size.count();++i)
                    if(menuScene.pixels[i]>>24)pixel(i,menuScene.pixels[i],0);
                return;
            }
            for(int i=0;i<count;i++) {
                int xx=((i&255)+x)&511;
                if(xx>255)continue;
                u32 color=panels->stage[(i&~255)+xx];
                if(color>>24)pixel(size.dsRow(i>>8)+(i&255)+rows.pad*256,color,0);
            }
            return;
        }
        bool large=attr&128,ext=large && (control&(1<<30));
        int screen=((attr>>8)&31)*2048+((control>>27)&7)*65536;
        int tiles=((attr>>2)&15)*16384+((control>>24)&7)*65536;
        int slot=layer<2 && (attr&8192)?layer+2:layer;
        auto pal=g.vram+(sub?0x98000:((g.ports[0].data[0x240+4]&7)==4?0x80000:0x90000))+slot*8192;
        // Scale only the decorative wallpaper uniformly. Frame tiles and sprites stay 1:1.
        bool wallpaper=layer==3 && inset() && (control&0xffff)!=0x0958;
        for(int row=0;row<192;row++) {
            int py=wallpaper ? (96*size.w+(row-96)*256+128)/size.w : row;
            int sy=(py+y)&(attr&32768?511:255);
            for(int col=0;col<256;) {
                int sx=(col+x)&(attr&16384?511:255);
                int block=(sy>>8)*(attr&16384?2:1)+(sx>>8);
                int off=screen+2048*block+((sy&248)*8)+((sx&248)>>2);
                int tile=byte(base,off)+byte(base,off+1)*256;
                int line=(sy&7)^((tile&2048)?7:0);
                int start=tiles+((tile&1023)*8+line)*(large?8:4);
                for(int j=sx&7;j<8 && col<256;j++,col++) {
                    int px=j^((tile&1024)?7:0);
                    int idx=byte(base,start+(large?px:px/2));
                    if(!large)idx=idx>>((px&1)*4)&15;
                    if(!idx)continue;
                    if(ext || !large)idx+=(tile>>12)*(large?256:16);
                    auto color=expand(fetch<u16>((ext?pal:palette)+idx*2));
                    if(wallpaper) {
                        for(int k=col*size.w/256;k<(col+1)*size.w/256;++k)
                            pixel(row*size.w+k,color,layer);
                    } else tilePixel(col,row,color,layer);
                }
            }
        }
    }
    bool stockCover(const u8* colors) const {
        // Setlist commands use the same sprite as songs, with different palettes.
        if(!g.image)return false;
        const auto* glob=g.image+fetch<u32>(g.image+fetch<u32>(g.image+0x48));
        const auto* songs=glob+fetch<u32>(glob+2009*4);
        for(int i=0;i<25;++i) {
            const int id=fetch<u16>(songs+128*i+124);
            if(!memcmp(colors,glob+fetch<u32>(glob+4*id),512))return true;
        }
        return false;
    }
    void sourceBadge(int right,int y,int slot) {
        // Five-bit rows, at the same pixel scale as the cartridge's menu text.
        static constexpr char alphabet[]=" LEGORB3UNPD";
        static constexpr u8 glyph[][7]={
            {}, {16,16,16,16,16,16,31}, {31,16,16,30,16,16,31},
            {14,17,16,23,17,17,14}, {14,17,17,17,17,17,14},
            {30,17,17,30,20,18,17}, {30,17,17,30,17,17,30},
            {30,1,1,14,1,1,30}, {17,17,17,17,17,17,14},
            {17,25,25,21,19,19,17}, {30,17,17,30,16,16,16}, {30,17,17,17,17,17,30}
        };
        const bool psp=slot>=int(SongLibrary::addedSongs);
        const char* name=slot<0?"LEGO RB":psp?"UNPLUGGED":"RB 3";
        const u32 accent=slot<0?0xffffd548:psp?0xffff7764:0xff58e4ef;
        int x=right-6*int(strlen(name))-8;
        if(x<0 || right>size.w || y<0 || y+13>size.h)return;
        for(int row=0;row<13;++row)
            std::fill(dst+(y+row)*size.w+x,dst+(y+row)*size.w+right,row==12?accent:0xff101923);
        for(x+=4;*name;++name,x+=6) {
            const auto& letter=glyph[strchr(alphabet,*name)-alphabet];
            for(int row=0;row<7;++row)for(int bit=0;bit<5;++bit)
                if(letter[row]&(16>>bit))dst[(y+row+3)*size.w+x+bit]=accent;
        }
    }
    void sprites(int priority) {
        constexpr int widths[]={8,16,32,64,16,32,32,64,8,8,16,32};
        constexpr int heights[]={8,16,32,64,8,8,16,32,16,32,32,64};
        auto table=g.objects+(sub?1024:0);
        for(int index=127;index>=0;--index) {
            auto entry=table+index*8;
            int a=fetch<u16>(entry),b=fetch<u16>(entry+2),c=fetch<u16>(entry+4);
            if(((c>>10)&3)!=priority || (a&768)==512 || (a>>14)==3 || (a&3072)==2048)continue;
            int shape=(a>>14)*4+(b>>14);
            int w=widths[shape],h=heights[shape];
            bool affine=a&256,twice=affine && (a&512),large=a&8192;
            int width=twice?2*w:w,height=twice?2*h:h;
            int ox=(b&255)-(b&256),oy=a&255;
            if(oy+height>256)oy-=256;
            if(ox>=256 || ox+width<=0 || oy>=192 || oy+height<=0)continue;
            int group=c>>10,dx=inset(),dy=rows.offset(std::max(0,oy));
            bool bar=group==ribbon && oy<16;
            bool box=rows.pad && group==frame && group!=ribbon && ribbon>=0;
            if(dx && priority>=2 && ribbon>=0 && group!=ribbon && oy<32 && (ox<65 || ox>=160))
                dx=ox<65?0:2*dx;
            if(index<firstBar && priority>=2 && (ox<32 || ox>=180) && oy<96)dy=0;
            if(sub && optionsOpen && menu::compose && priority==1 && (oy==57 || oy==92 || oy==128)) {
                int row=oy==57?0:oy==92?1:2;
                if(menu::option<0 && (c>>12)==5)menu::option=row;
                dy+=50+27*row-oy;
                c=(c&4095)|((row==menu::option?5:6)<<12);
            }
            int addr=(c&1023)<<(5+((control&16)?((control>>20)&3):0));
            auto coeff=table+((b>>9)&31)*32+6;
            bool ext=large && (control>>31);
            auto pal=ext?g.vram+(sub?0xa0000:(g.ports[0].data[0x245]&7)==5?0x90000:0x94000):palette+512;
            const u8* icon=nullptr;
            bool neutral=false;
            if(ext && w==64 && h==64 && !affine) {
                const int slot=int(fetch<u16>(pal+(c>>12)*512))-0xb000;
                const bool imported=g.songs && slot>=0 && slot<int(SongLibrary::official);
                if(imported && slot>=int(SongLibrary::addedSongs) && g.unpluggedArt)
                    icon=g.unpluggedArt+(slot-SongLibrary::addedSongs)*8192;
                neutral=imported && slot>=int(SongLibrary::addedSongs) && !icon;
                if(imported || (!sub && stockCover(pal+(c>>12)*512)))
                    sourceBadge(size.w-6,oy+dy+2,imported?slot:-1);
            }
            for(int y=std::max(0,-oy);y<std::min(height,192-oy);y++)
                for(int x=std::max(0,-ox);x<std::min(width,256-ox);x++) {
                    int u=x,v=y;
                    if(affine) {
                        int dx=x-width/2,dy=y-height/2;
                        u=w/2+((dx*fetch<s16>(coeff)+dy*fetch<s16>(coeff+8))>>8);
                        v=h/2+((dx*fetch<s16>(coeff+16)+dy*fetch<s16>(coeff+24))>>8);
                        if(u<0 || u>=w || v<0 || v>=h)continue;
                    } else {
                        if(b&4096)u=w-1-u;
                        if(b&8192)v=h-1-v;
                    }
                    if(icon || neutral) {
                        u32 rgb=icon?expand(fetch<u16>(icon+2*(64*v+u))):((u/8+v/8)%2?0xff283853:0xff364b6e);
                        pixel((oy+y+dy)*size.w+dx+ox+x,rgb,4);
                        continue;
                    }
                    int stride=(control&16)?w/8:large?16:32;
                    int tile=v/8*stride+u/8;
                    int start=addr+((tile*8+(v&7))*(large?8:4));
                    int idx=byte(sub?384:256,start+((u&7)>>(large?0:1)));
                    if(!large)idx=idx>>((u&1)*4)&15;
                    if(!idx)continue;
                    if(ext || !large)idx+=(c>>12)*(large?256:16);
                    u32 color=expand(fetch<u16>(pal+idx*2));
                    if(box) {panelPixel(ox+x,oy+y,color,4);continue;}
                    int row=(oy+y+dy)*size.w;
                    pixel(row+dx+ox+x,color,4,(a&3072)==1024);
                    if(bar && dx) {
                        if(ox+x<dx)pixel(row+dx-1-ox-x,color,4);
                        if(ox+x>=256-dx)pixel(row+dx+511-ox-x,color,4);
                    }
                }
        }
    }
    void draw() {
        layout();
        int mode=(control>>16)&3;
        if(!mode || (control&128)) {std::fill_n(dst,size.count(),~0u);return;}
        if(mode==2) {
            auto p=g.vram+((control>>18)&3)*0x20000;
            for(int i=0;i<count;i++)dst[i]=expand(fetch<u16>(p+i*2));
        } else {
            effects=half(0x50);ratio=half(0x52);
            std::fill_n(dst,size.count(),expand(fetch<u16>(palette)));
            memset(under,5,sizeof under);
            for(int pr=3;pr>=0;--pr) {
                for(int l=3;l>=0;l--)
                    if((control&(256<<l)) && (half(8+l*2)&3)==pr) background(l);
                if(control&4096)sprites(pr);
            }
        }
        int k=std::min(16,regs[0x6c]&31),type=half(0x6c)>>14;
        if(k && (type==1 || type==2))
            for(int i=0;i<size.count();++i)dst[i]=blend(dst[i],type==1?0xffffff:0,16-k,k);
    }
};

static void drawStage(GameData& g,Picture& image,int panel) {
    image.highway=panel==LowerMenu;
    image.rows={};
    if(image.highway) {
        // Pause draws just text and panels. Overdrive can briefly leave only the highway HUD.
        const auto& list=geometry();
        if(!list.draws.empty() && std::all_of(list.draws.begin(),list.draws.end(),[&](const Draw& d){
            unsigned id=(d.attr>>24)&63;
            return (id==2 || id==3) && list.vertices[d.first].w==1.f;
        })) {
            image.highway=false;
            image.size=target(LowerMenu);
            image.rows.pad=(image.size.h-192)/2;
            scene(g,panels->stage);
            std::fill_n(image.pixels,image.size.count(),0xff000000u);
            memcpy(image.pixels+image.rows.pad*256,panels->stage,sizeof panels->stage);
            return;
        }
    }
    const auto& draws=geometry().draws;
    bool lobby=!draws.empty() && (draws.front().attr>>24&63)==5 && (draws.front().param>>16)==0x31bf;
    image.size=image.highway?Size{}:target(panel);
    scene(g,image.pixels,image.size);
    if(lobby) {
        // The player list is baked into the middle of this backdrop.
        int pad=(image.size.w-256)/2;
        for(int y=0;y<192;++y) {
            auto ptr=image.pixels+image.size.dsRow(y);
            for(int x=0;x<pad;++x) {
                ptr[-1-x]=ptr[x%16];
                ptr[256+x]=ptr[255-x%16];
            }
        }
    }
    // The game still reads a 256 x 192 capture from each VRAM bank.
    for(int y=0;y<192;y++)
        memcpy(panels->stage+y*256,image.pixels+image.size.dsRow(y),256*sizeof(u32));
}

static void show(const Picture& top,const Picture& bottom,int changed=3) {
    if(menu::compose)menu::compose(top,bottom,changed);
    else present(top,bottom,changed);
}

void display(GameData& g) {
    auto& [stage,buffers,menuScene]=*panels;
    optionsOpen=false;
    if(!g.frames) {
        memset(stage,0,sizeof stage);
        menuScene.size={};
        std::fill_n(menuScene.pixels,count,0u);
        for(auto& b:buffers) {b.size={};b.rows={};b.highway=false;std::fill_n(b.pixels,count,0);}
    }
    auto& p=g.ports[0];
    int top=(p.half(0x304)&32768)?0:1;
    u32 cap=p.read(0x64);
    if((cap>>31) && (p.read(0)&0x20000)) {
        // Concerts alternate the stage and the highway. Keep their sizes independent.
        if(g.swap)drawStage(g,buffers[!top],top?Stage:LowerMenu);
        int bank=(cap>>16)&3;
        auto out=g.vram+bank*0x20000;
        for(int i=0;i<count;i++) {
            u32 c=stage[i];
            store<u16>(out+i*2,((c>>19)&31)|((c>>6)&992)|((c<<7)&31744)|32768);
        }
        show(buffers[0],buffers[1],g.swap ? 1<<(!top) : 0);
        return;
    }
    // Keep the entire 3D layer between menu frames, including under 2D overlays.
    // Results use 3D icons aligned with fixed 2D portraits. Only widen standalone scenes.
    const bool model=!top && !(cap>>31) && (p.read(0)&0x30f88)==0x10108;
    if(g.swap) {
        if(model)drawStage(g,menuScene,UpperMenu);
        else scene(g,stage);
    }
    for(int i=0;i<2;i++) {
        auto& image=buffers[i];
        u32 control=p.read(i*4096);
        // Captured video and cutscenes retain the cartridge's exact image.
        image.size=(!(cap>>31) && ((control>>16)&3)==1)?target(i^top):Size{};
        image.highway=false;
        Layer layer{g,p.data+i*4096,g.palette+i*1024,bool(i),control,image.pixels};
        layer.size=image.size;
        layer.useScene=model&&!i;
        layer.draw();
        image.rows=layer.rows;
    }
    if(cap>>31) {
        auto out=g.vram+((cap>>16)&3)*0x20000;
        auto src=cap&0x1000000?stage:buffers[0].pixels;
        int sizes[]={128*128,256*64,256*128,256*192};
        for(int i=0;i<sizes[(cap>>20)&3];i++) {
            u32 c=src[i];
            u16 v=((c>>19)&31)|((c>>6)&992)|((c<<7)&31744)|((c>>24)?32768:0);
            store(out+((i*2+((cap>>18)&3)*32768)&0x1ffff),v);
        }
    }
    show(buffers[top],buffers[!top]);
}
}


void menu::previewPanels(bool start) {video::menuPanels(start);}

void menu::background(GameData& skin,video::Picture& image) {
    auto& p=skin.ports[0];
    video::Layer layer{skin,p.data+4096,skin.palette+1024,true,p.read(4096),image.pixels};
    layer.size=image.size;
    layer.draw();
    image.rows=layer.rows;
}
