// Rooms and save files of the Windows build. RoomTest.java and SaveTest.java cover the Android side.
#include "lan.h"
#include "saves.h"
#include <cstdio>
#include <cstdlib>

static void check(bool ok,const char* what) { if (!ok) { fprintf(stderr,"FAILED: %s\n",what); exit(1); } }
template<class F> static bool throws(F f) { try { f(); return false; } catch (const std::runtime_error&) { return true; } }

static void rooms() {
    Band game[4]{}, stranger{};
    std::unique_ptr<Lan> room[4];
    for (int i=0;i<4;++i) { game[i].mode=i?Band::Scan:Band::Host; room[i]=std::make_unique<Lan>(game[i],true,true,0xf143da32); }
    const auto step=[&](int i) { game[i].tick=1; room[i]->update(); };
    const auto shown=room[0]->host();
    const auto address=shown.substr(0,shown.find(' ')), code=shown.substr(shown.size()-8);

    stranger.mode=Band::Scan;
    Lan other(stranger,true,true,0xf143da33); // Another song library.
    other.join(address,code);
    bool refused=false;
    for (int i=0;i<200 && !refused;++i) { step(0); refused=throws([&] { other.update(); }); Sleep(2); }
    check(refused && !stranger.seat && game[0].mask==1,"a different song library is refused");
    for (const char* bad : {"example.com","192.168.1.300","1.1.1.1"}) check(throws([&] { other.join(bad,code); }),"bad address");
    check(throws([&] { other.join(address,"123"); }),"bad room code");

    for (int i=1;i<4;++i) {
        room[i]->join(address,code);
        for (int j=0;j<200 && !game[i].seat;++j) { step(i); step(0); Sleep(2); }
        check(game[i].seat==i,"seat");
        game[i].mode=Band::Join;
        step(i);
    }
    for (int j=0;j<20;++j) { for (int i=0;i<4;++i) step(i); Sleep(2); }
    for (const auto& g : game) check(g.mask==15,"four players");
    for (int n=1;n<=6;++n) { game[1].rows[1][0]=n; step(1); }
    int host=0, guest=0;
    for (int j=0;j<60;++j) {
        step(0); step(3);
        if (const int a=game[0].rows[1][0]) check(a==++host,"host order");
        if (const int b=game[3].rows[1][0]) check(b==++guest,"guest order");
        Sleep(2);
    }
    check(host==6 && guest==6,"every message arrives once");
    room[1]->close();
    for (int j=0;j<200 && game[0].mask==15;++j) { step(0); Sleep(2); }
    check(game[0].mask==13 && !game[0].rows[1][0],"disconnect frees the seat");
}

static void saveFiles(const std::filesystem::path& folder) {
    using Bytes=SaveFiles::Bytes;
    std::filesystem::create_directory(folder); // Fails when it exists, so a real save is never touched.
    check(std::filesystem::is_empty(folder),"start in a new folder");
    const SaveFiles files(folder,"BLRE");
    check(files.load(true).empty(),"new game");
    Bytes packet(SaveFiles::ds+SaveFiles::side);
    memcpy(packet.data(),"LEGOROCKBAND_00",16);
    store<u32>(&packet[16],0x12345678);
    store<u32>(&packet[20],~0x12345678u);
    memcpy(&packet[SaveFiles::ds],"BRICKRB\3",8);
    store<u32>(&packet[SaveFiles::ds+SaveFiles::firstScores+4],54321);
    store<u32>(&packet[packet.size()-8],777);
    files.persist(packet);
    check(files.load(true)==packet,"both files come back");
    const Bytes ds(packet.begin(),packet.begin()+SaveFiles::ds);
    check(files.load(false)==ds,"without imported songs");
    const auto extra=SaveFiles::read(files.extra);
    files.persist(ds);
    check(SaveFiles::read(files.extra)==extra,"playing without the songs keeps their scores");
    auto bad=extra;
    bad[20]^=1;
    check(SaveFiles::validExtra(extra) && !SaveFiles::validExtra(bad),"damaged extra file");
    auto old=Bytes(extra.begin(),extra.begin()+SaveFiles::oldSide+4);
    old[7]=2;
    store<u32>(&old[SaveFiles::oldSide],SaveFiles::checksum(old.data(),SaveFiles::oldSide));
    check(SaveFiles::validExtra(old),"version 2 extra file");
    bad=ds;
    bad[128]^=1;
    check(SaveFiles::validBase(ds) && !SaveFiles::validBase(bad) && !SaveFiles::validBase(Bytes(511)),"damaged save");
    std::ofstream(files.base,std::ios::binary).write(reinterpret_cast<char*>(bad.data()),bad.size());
    check(throws([&] { files.load(true); }),"a damaged save is reported, not replaced");
    check(SaveFiles::read(files.base)==bad,"a damaged save stays on disk");
}

int main(int,char** args) {
    rooms();
    if (args[1]) saveFiles(args[1]);
    puts("Windows rooms and save files passed");
}
