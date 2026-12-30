#pragma once
#include "runtime.h"
#include <vector>

namespace video {
inline bool stageCapture(GameData& g) {
    auto& p=g.ports[0];
    return (p.read(0x64)>>31) && (p.read(0)&0x20000) && !(p.half(0x304)&32768);
}
struct Point {float x,y,z,w,r,g,b,a,s,t,texture,mode;};
struct Draw {u32 attr,param,palette;int first,count;};
struct Scene {
    std::vector<Point> vertices;
    std::vector<Draw> draws;
};
Scene& geometry();
void reset();
void beginPreview();
void endPreview();
}

