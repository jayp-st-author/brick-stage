#pragma once
#include "runtime.h"
#include <memory>
#include <string>

// The Windows side of the room in Band.java. The packets are identical, so a PC and a Thor can play together.
class Lan {
public:
    Lan(Band& band,bool rockBand3,bool unplugged,u32 identity=0);
    ~Lan();
    std::string host(); // The address and room code to show to the other players.
    void join(const std::string& address,const std::string& code);
    void update();      // Game thread, once per frame. Throws std::runtime_error when the room is lost.
    void close();
private:
    struct Peer;
    void parent();
    void child();
    Band& game;
    const u32 library;
    u32 code=0;
    u64 started=0;
    uintptr_t listener;
    std::unique_ptr<Peer> peers[4];
    bool active=false;
};
