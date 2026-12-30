// Opens Quickplay with some songs deleted and prints the song that a menu row starts.
//   deleted ROM ROW [PACK|-] [ID...]
// See run.ps1 for the expected rows.
#include "geometry.h"
#include "songs.h"
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>

static GameData g;
unsigned readPad() {return ~g.keys&4095;}
namespace video { void display(GameData&) { geometry().vertices.clear(); geometry().draws.clear(); } }
namespace sound { bool drain(); }

int main(int argc,char** argv) {
    if (argc<3) return 2;
    const auto read=[](const char* path) {
        std::ifstream file(path,std::ios::binary);
        return std::vector<u8>(std::istreambuf_iterator<char>(file),{});
    };
    const auto rom=read(argv[1]);
    const auto pack=argc>3 && strcmp(argv[3],"-")?read(argv[3]):std::vector<u8>{};
    SongLibrary library;
    if (rom.size()!=268435456) return 2;
    if (!pack.empty()) {
        if (!library.open(rom.data(),nullptr,pack.data(),pack.size(),true)) return 2;
        g.songs=&library;
    }
    const auto text=SongLibrary::catalog(rom.data(),g.songs);
    if (std::count(text.begin(),text.end(),u'\n')!=long(25+library.count()) ||
        std::count(text.begin(),text.end(),u'\t')!=long(3*(25+library.count()))) return 3;
    for (int i=4;i<argc;++i) g.deletedSongs.push_back(strtoul(argv[i],nullptr,16));
    g.init(rom.data(),nullptr);
    const auto step=[](int frames,int key=0) {
        for (int i=0;i<frames && !g.failed;++i) { g.keys=i<4?key:0; g.frame(); sound::drain(); }
    };
    // Same menu route as quickplay.cpp.
    step(1100);step(250,2048);step(120,8);step(230,1);step(150,1);
    for (int i=0;i<atoi(argv[2]);++i) step(25,128);
    step(100,1);step(270,1);
    printf("%08x\n",g.main.get(g.dataAddress(0x2295414),4));
    return g.failed;
}
