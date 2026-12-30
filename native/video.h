#pragma once
#include <algorithm>
struct GameData;
namespace video {
constexpr int maxWidth=342, maxHeight=224;
struct Size {
    int w=256,h=192;
    int count() const { return w*h; }
    static Size fit(int width,int height,bool bottom=false) {
        if(width<=0 || height<=0)return {};
        if(bottom)return {256,std::clamp(2*((128*height+width-1)/width),192,maxHeight)};
        return {std::clamp(2*((96*width+height-1)/height),256,maxWidth)};
    }
    int dsRow(int y) const { return y*w+(w-256)/2; }
};
// The header and footer stay on the outside. Move the body as a unit.
struct MenuRows {
    unsigned char pad=0,header=0,footer=192,reserved=0;
    int offset(int y) const { return y<header ? 0 : y<footer ? pad : pad*2; }
    int original(int y) const {
        if(y<header)return y;
        if(y>=footer+2*pad)return y-2*pad;
        y-=pad;
        return y>=header && y<footer ? y : -1;
    }
};
struct Picture {
    Size size;
    bool highway=false;
    MenuRows rows;
    unsigned pixels[maxWidth*maxHeight];
    int lowerHeight(int width,int height,bool fullscreen) const {
        // Cap vertical stretch at 7/6 on squarer displays.
        return fullscreen && highway ? std::min(height,width*7/8) : std::min(height,width*size.h/256);
    }
    void copy(const Picture& from);
};
bool init();
enum Target { UpperMenu, LowerMenu, Stage };
Size target(int panel);
extern bool optionsOpen;
void scene(GameData&,unsigned* pixels,Size size={});
void shutdown();
extern int updated;
void present(const Picture& top,const Picture& bottom,int changed=3);
void report();
// One drawing thread per display. Mode 0 is the upper panel, 1 the lower and 2 both.
bool initPanel();
int drawPanel(int width,int height,int mode,int layout);
int touchRow(int y,int width,int height);
}
