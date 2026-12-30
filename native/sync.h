#pragma once
#include "game.h"
#include <string>
#include <vector>

// Game thread only. Times and delays are signed milliseconds. Positive = late.
namespace timing {
enum Mode { Song, Watch, Listen, Manual };
struct Delays {int audio=0,control=0;};
struct Sample {
    int error,instrument,lanes; // lane bitmask, one sample per chord
    bool hit;
    int latency; // -1 if output timestamp unavailable
};
struct Result {
    int median=0,mad=0,count=0,confidence=0;
    bool stable=false;
    Delays suggested;
};
struct State {
    Mode mode=Song;
    bool loading=false,done=false,failed=false;
    int time=0;
    std::vector<Sample> samples;
};
const State& state();
Result result();
Result lastSong();
void frame(GameData& game); // once before each normal game frame
void poll(int elapsedMs); // event-to-pad time, only on new presses
void apply(Delays values);
Delays values();
std::string key(const std::string& output,const char* setting);

// A disposable Quickplay instance. Keep the live game paused until stop().
void start(Mode mode,Delays settings);
GameData* preview();
void advance(int held);
void stop();
void adjust(Delays settings);
}

namespace menu {
void syncOutput(const std::string& output); // after timing::frame on startup and route changes
}
