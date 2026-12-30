#pragma once
// Included once, by the front end of each platform.
#include "runtime.h"
#include "menu.h"
#include <atomic>
#include "sync.h"
#include "awards.h"
#include <chrono>

static s64 inputTime() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
static void pollAge(u64 raw) {
    if(raw>>24)timing::poll(int(inputTime()-(raw>>24)));
}

static std::atomic<u64> buttons{0};
// As with buttons, keep a quick tap alive until BLRP has polled it.
static constexpr int down=1<<16, pending=1<<17;
static std::atomic<int> stylus{0};

static bool captured;
static bool menuFrame(GameData& game) {
    auto raw=buttons.load();
    int pen=stylus.load();
    int held=(raw|(raw>>12))&4095;
    bool menuInput=menu::active() || video::optionsOpen;
    if(timing::preview())pollAge(raw);
    bool freeze=menu::frame(held,pen&(down|pending)?pen&65535:-1);
    // Don't let the button or tap that picked Resume also select an item in the game.
    captured=menuInput || menu::active() || (captured && (held || (pen&down)));
    if(captured) {
        buttons.fetch_and(4095);
        stylus.fetch_and(~pending);
    }
    game.keys=captured?menu::forwardKeys:raw&4095;
    if(!freeze) {
        if(game.frames)timing::frame(game);
        game.frame();
        awards::frame(game);
        if(auto message=awards::takeNotice())menu::notice(*message);
    }
    return freeze;
}

int readPen() {
    if(captured)return menu::forwardTouch;
    int value=stylus.fetch_and(~pending);
    return value&(down|pending)?value&65535:-1;
}


// Held, latched and timestamp travel together, even on a release before the game polls.

unsigned readPad() {
    if(auto g=timing::preview())return ~g->keys&4095;
    if(captured)return ~menu::forwardKeys&4095;
    u64 v = buttons.fetch_and(4095);
    pollAge(v);
    return ~(v | (v >> 12)) & 4095;
}
// Buttons use the DS bit order. A negative value releases everything.
void input(int keys,int touch,s64 time) {
    u64 old = buttons.load();
    if (keys < 0) buttons.store(0);
    else {
        u64 next;
        do {
            u64 pressed = keys & ~old;
            next = (old & ~u64(4095)) | (pressed << 12) | keys;
            if (pressed && !(old >> 24)) next |= u64(time) << 24;
        } while (!buttons.compare_exchange_weak(old,next));
    }
    if(keys<0) stylus.store(0);
    else if(touch>=0) stylus.store(down|pending|touch);
    else stylus.fetch_and(~down);
}
