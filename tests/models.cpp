// Windows off-screen stage regression. Link geometry.cpp, video.cpp, opengl32 and gdi32.
#include "geometry.h"
#include "video.h"
#include "gl.h"
#include <cassert>

static GameData game;
static u32 pixels[256*192];

int main() {
    using namespace video;
    stageWindow=CreateWindowW(L"STATIC",L"",WS_POPUP,0,0,8,8,nullptr,nullptr,GetModuleHandle(nullptr),nullptr);
    if(!stageWindow || !init())return 2;
    auto& p=game.ports[0];
    p.set(0,0x20000);
    p.set(0x64,0x80000000);
    p.set(0x354,32767);
    auto cmd=[](int id,u32 v){command(game,0x400+4*id,v);};
    auto quad=[&](int x,int z,u32 color,bool decal) {
        cmd(0x29,0x1f00c0|(decal?0x4000:0));
        cmd(0x40,1);
        cmd(0x20,color);
        for(int i:{0,1,3,2}) {
            cmd(0x23,u16(x+(i&1?512:-512))|(u32(i&2?512:-512)<<16));
            cmd(0x23,u16(z));
        }
    };
    // The face may be slightly behind the head, but cannot float in front or show through it.
    cmd(0x1b,4096);cmd(0x1b,4096);cmd(0x1b,512); // One Z step is now 256 depth units.
    for(int x:{-2048,0,2048}) {
        quad(x,0,31,false);
        quad(x,x?x/512:1,31<<5,true);
    }
    scene(game,pixels);
    assert(pixels[96*256+64]==0xffff0000);
    assert(pixels[96*256+128]==0xff00ff00);
    assert(pixels[96*256+192]==0xffff0000);
    // A perspective vertex can have W=1 too. Keep the highway's subpixel position.
    for(int i=0;i<16;i++)cmd(0x16,i==11?-4096:i%5==0?4096:0);
    for(int panel:{0,1}) {
        p.set16(0x304,panel<<15);
        quad(1,0,31,false);
        float x=geometry().vertices.back().x;
        assert(x==(panel?-511/4096.f:-15.5f/128));
    }
    // A constant shininess table should cap the highlight even head-on.
    p.set16(0x304,0);
    for(int i=0;i<32;i++)cmd(0x34,0x80808080);
    cmd(0x31,0x801f);cmd(0x32,512<<20);cmd(0x33,31);
    cmd(0x29,0x1f00c1);cmd(0x40,0);cmd(0x21,511<<20);
    for(int i=0;i<3;i++)cmd(0x24,i);
    assert(geometry().vertices.back().r==.5f);
    shutdown();
    DestroyWindow(stageWindow);
}
