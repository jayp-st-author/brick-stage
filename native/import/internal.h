#pragma once
#include "import.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace importer {
using Bytes = std::vector<uint8_t>;
using Assets = std::array<Bytes,11>;
using u32 = uint32_t;
constexpr int rate=24546;
struct Song {
    const char *name, *title, *artist;
    int year, genre;
};
inline void check(bool valid,const char* message="The input is damaged or incomplete.") {
    if (!valid) throw std::runtime_error(message);
}
inline void running(Progress& p) { check(!p.cancel,"Import cancelled."); }

template<class T=u32> T get(const Bytes& b,size_t at) {
    check(at<=b.size() && sizeof(T)<=b.size()-at);
    T value;
    memcpy(&value,b.data()+at,sizeof value);
    return value;
}

struct Note {
    float ms;
    u32 tick;
    uint16_t length, ticks, unused;
    uint8_t lane, mode;
    u32 flags;
};
static_assert(sizeof(Note)==20);
struct Chart {
    std::vector<Note> notes[4][4];
    std::vector<int> beats, bars;
    int end=0;
    Chart(const Song&,const Bytes&,bool rbu);
    int write(Assets&,int samples);
};
int encode(std::array<Bytes,6>& input,int minimum,Assets& out,Progress&);
Bytes icon(const Bytes&);
}
