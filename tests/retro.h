// In-memory editor fixture for the two headless achievement tests. No audio is played.
#pragma once
#include "../native/custom.h"
namespace custom {
std::map<std::string,Original> originals;
static std::vector<Song> installed;
std::vector<Song> list(){return installed;}
uint32_t recordId(const std::string&,const std::vector<uint32_t>&){return 0x76543210;}
bool score(const std::string&,Score&,bool){return false;}
bool assets(const Song&,Stems& stems) {
    for(unsigned i=0;i<stems.size();++i) {
        auto bytes=std::make_shared<std::array<uint8_t,40>>();
        (*bytes)[0]=0x80;
        (*bytes)[7]=i==4?2:1;
        (*bytes)[18]=4;
        stems[i]={{bytes,bytes->data()},bytes->size()};
    }
    return true;
}
static void addSong() {
    Song song;
    song.id="0123456789abcdef";
    song.title="Test song";
    song.artist="Test artist";
    song.length=60000;
    song.beats={{0,true},{500,false}};
    for(auto& track:song.tracks)track.push_back({500,1,0});
    installed.push_back(song);
}
}
