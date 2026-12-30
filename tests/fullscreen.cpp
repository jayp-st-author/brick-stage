#include "geometry.h"
#include "video.h"
#include <cassert>

static GameData game;
namespace video {
static Size sizes[2];
static bool full=true,wide=true,stretch=true;
Size target(int panel) {
    return (panel==Stage?wide:full)?Size::fit(panel==LowerMenu?1240:1920,1080,panel==LowerMenu):Size{};
}
void scene(GameData&,unsigned* pixels,Size size) {
    std::fill_n(pixels,size.count(),0xff0000ffu);
    for(int y=0;y<192;y++)
        std::fill_n(pixels+size.dsRow(y),256,0xffff0000u);
}
static int mask,shown;
static const Picture* images[2];
void present(const Picture& top,const Picture& bottom,int changed) {
    images[0]=&top;images[1]=&bottom;
    mask=changed;
    sizes[0]=top.size;sizes[1]=bottom.size;
    shown=bottom.lowerHeight(1240,1080,stretch);
    if(!full && !stretch)assert(shown==930);
    assert(bottom.lowerHeight(500,1080,true)<=437);
    for(int y=0;y<192;y++)assert(bottom.rows.original(y+bottom.rows.offset(y))==y);
}
}

int main() {
    using namespace video;
    assert(Size::fit(0,0).w==256);
    assert(Size::fit(256,192).w==256);
    assert(Size::fit(4000,800).w==maxWidth);
    assert(Size::fit(1240,1080,true).h==224);
    assert(Size::fit(256,192,true).h==192);
    auto& p=game.ports[0];
    game.swap=true;
    p.set(0,0xe1158);
    p.set(0x64,0x80330010);
    auto* bank=game.vram+3*0x20000;
    bank[256*192*2]=99;
    display(game);
    assert(sizes[0].w==342 && sizes[0].h==192);
    assert(sizes[0].dsRow(0)==43 && mask==1);
    for(int i=0;i<256*192;i++)assert(fetch<u16>(bank+i*2)==0x801f);
    assert(bank[256*192*2]==99);
    ++game.frames;
    wide=false;
    display(game);
    assert(sizes[0].w==256);
    wide=true;
    full=false;
    display(game);
    assert(sizes[0].w==342);
    full=true;
    p.set16(0x304,32768);
    p.set(0,0xa0158);
    p.set(0x64,0x80320010);
    display(game);
    assert(sizes[0].w==342 && sizes[1].w==256 && sizes[1].h==192 && mask==2 && shown==1080);
    assert(sizes[1].dsRow(191)+256==sizes[1].count());
    stretch=false;
    display(game);
    assert(shown==930 && sizes[0].w==342);
    stretch=true;
    for(int y=0;y<192;++y)assert(sizes[1].dsRow(y)==256*y);
    game.swap=false;
    display(game);
    assert(mask==0 && shown==1080);
    game.swap=true;
    geometry().vertices.push_back({0,0,0,1});
    geometry().draws.push_back({2u<<24,0,0,0,1});
    display(game);
    assert(!images[1]->highway && shown==1080 && sizes[1].h==224);
    assert(images[1]->pixels[16*256]==0xffff0000u);
    geometry().draws.push_back({60u<<24,0,0,0,1});
    display(game);
    assert(images[1]->highway && sizes[1].h==192);
    geometry().draws.clear();
    geometry().vertices.clear();
    full=stretch=false;
    display(game);
    assert(sizes[1].h==192 && shown==930);
    p.set(0x64,0);
    p.set(0,0x11158);
    p.set(4096,0x211850);
    full=true;
    display(game);
    assert(sizes[0].w==342 && sizes[1].h==224 && shown==1080);
    p.set(0,0x10958);
    p.set(4096,0x11830);
    display(game);
    assert(mask==3 && sizes[0].w==342 && sizes[1].h==224);
    auto rows=images[1]->rows;
    assert(rows.offset(10)==0 && rows.offset(90)==16 && rows.offset(177)==32);
    assert(rows.original(65)==-1);
    // One opaque 8x8 glyph each in the keyboard's title, body and footer.
    game.pages[384]=game.vram;
    memset(game.vram,0x11,32);
    store<u16>(game.palette+1024+512+2,31);
    auto obj=game.objects+1024;
    for(int i=0;i<128;i++)store<u16>(obj+8*i,512);
    int n=0;
    for(int y:{10,72,173}) {
        store<u16>(obj+n,y);
        store<u16>(obj+n+2,20);
        n+=8;
    }
    p.set(4096,0x40211850);
    for(bool expand:{true,false}) {
        full=expand;
        display(game);
        auto& image=*images[1];
        assert(std::count(image.pixels,image.pixels+image.size.count(),0xffff0000u)==3*8*8);
        for(int y:{10,72,173}) {
            int dy=expand ? (y==10?0:y==72?16:32) : 0;
            for(int i=0;i<8;i++)for(int j=0;j<8;j++)
                assert(image.pixels[(y+dy+i)*256+20+j]==0xffff0000u);
        }
    }
    full=true;
    p.set(0,0x61150);
    display(game);
    assert(sizes[0].w==256 && sizes[1].h==224);
    full=false;
    display(game);
    assert(sizes[0].w==256 && sizes[1].h==192 && mask==3 && shown==930);
    p.set(4096,0xc0211850);
    n=0;
    for(int a:{57,92,128,0x40b1}) {
        store<u16>(obj+n,a);
        store<u16>(obj+n+4,1024);
        n+=8;
    }
    for(bool expand:{true,false}) {
        full=expand;
        display(game);
        assert(optionsOpen);
        store<u16>(obj,512);
        display(game);
        assert(!optionsOpen);
        store<u16>(obj,57);
    }
    // The selected Unplugged slot supplies all 64x64 pixels and the source badge.
    static SongLibrary library;
    static u8 art[SongLibrary::unpluggedSongs*8192];
    game.songs=&library;
    game.unpluggedArt=art;
    p.set(0,0x80211050);
    p.data[0x245]=5;
    store<u16>(game.objects,0x2027);
    store<u16>(game.objects+2,0xc061);
    store<u16>(game.vram+0x90000,0xb000+SongLibrary::official-1);
    store<u16>(art+sizeof art-2,31);
    display(game);
    auto& card=*images[0];
    assert(card.pixels[card.size.dsRow(102)+160]==0xffff0000);
    assert(card.pixels[54*card.size.w-7]==0xffff7764);
    game.unpluggedArt=nullptr;
    display(game);
    assert(card.pixels[card.size.dsRow(102)+160]==0xff364b6e);
    INFO("Independent layouts, Options, glyph sizes, touch rows, pause and capture bounds passed");
}
