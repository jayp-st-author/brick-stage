// No service traffic. WinHTTP is compiled for loopback only.
#define RETRO_TEST
#define BRICK_WINDOWS
#include <winsock2.h>
#include "../native/retro.cpp"
#include "../native/songs.h"
#include "retro.h"
#include <cassert>
#include <memory>

namespace menu {
void back(){}
void notice(const std::string&){}
void retroPage(){}
void confirm(const std::string&,Action){}
}
void retro::credentials(std::function<void(const std::string&,const std::string&)>){}
static GameData g;
u32 Task::get(u32,int){std::abort();}
void Task::put(u32,u32,int){std::abort();}

static void localServer(bool stall=false) {
    WSADATA data;
    assert(!WSAStartup(MAKEWORD(2,2),&data));
    SOCKET server=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family=AF_INET;
    addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    int len=sizeof addr;
    assert(!bind(server,(sockaddr*)&addr,len) && !getsockname(server,(sockaddr*)&addr,&len));
    assert(!listen(server,1));
    retro::port=ntohs(addr.sin_port);
    retro::pending=std::async(std::launch::async,retro::post,1,"fixture",userAgent("Windows"));
    fd_set read{};
    FD_SET(server,&read);
    timeval timeout{10,0};
    assert(select(0,&read,nullptr,nullptr,&timeout)==1);
    SOCKET conn=accept(server,nullptr,nullptr);
    std::string body;
    while(body.find("\r\n\r\nfixture")==std::string::npos) {
        char buffer[1024];
        int n=recv(conn,buffer,sizeof buffer,0);
        assert(n>0 && body.size()<8192);
        body.append(buffer,n);
    }
    assert(body.find("POST /dorequest.php ")==0 && body.find(userAgent("Windows"))!=std::string::npos);
    if(stall) {
        auto start=std::chrono::steady_clock::now();
        retro::stop();
        auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start);
        printf("Stopped pending request in %lld ms\n",(long long)ms.count());
        assert(ms.count()<750 && !retro::pending.valid());
    } else {
        std::string http="HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nOK";
        assert(send(conn,http.data(),int(http.size()),0)==int(http.size()));
        auto r=retro::pending.get();
        assert(r.status==200 && r.body=="OK");
    }
    closesocket(conn);
    closesocket(server);
    WSACleanup();
}
static void answer(const char* action,const char* json,int status=200) {
    assert(requests.size()==1 && requests.front().body.find(action)==0);
    respond(requests.front().id,status,json,strlen(json));
}

int main(int argc,char** argv) {
    assert(argc==3);
    auto rom=std::make_unique<u8[]>(268435456);
    FILE* f=fopen(argv[1],"rb");
    assert(f && fread(rom.get(),1,268435456,f)==268435456);
    fclose(f);
    g.image=rom.get();
    SongLibrary custom;
    auto expansion=std::make_unique<u8[]>(1<<28);
    f=fopen(argv[2],"rb");
    assert(f && fread(expansion.get(),1,1<<28,f)==1<<28);
    fclose(f);
    custom::addSong();
    assert(custom.open(g.image,expansion.get(),nullptr,0,true));
    assert(custom.count()==26 && custom.songIndex(custom.songHash(25))==72);
    g.songs=&custom;
    g.usa=g.image[15]=='E';
    init(g);
    assert(screen==Check && !changed);
    const char* expected=g.image[15]=='E'?"cd39b46786f48933fc468e8236fe478f":"e340386284d78e2f558a2a00c155dd84";
    assert(!strcmp(hash,expected));
    assert(!rc_client_get_hardcore_enabled(client));
    assert(requests.empty());
    localServer();
    const auto file=std::filesystem::current_path()/"fixture.dpapi";
    assert(!std::filesystem::exists(file));
    retro::tokenPath=file;
    retro::remember("Test","Fixture");
    retro::start(g,file);
    assert(requests.size()==1 && requests.front().body=="r=login2&u=Test&t=Fixture");
    retro::remember("","");
    assert(!std::filesystem::exists(file));
    init(g);
    u8 value[4]{};
    g.ram[4194303]=37;
    g.local[1]=19;
    assert(readMemory(4194303,value,1,client)==1 && value[0]==37);
    assert(readMemory(0x1000001,value,1,client)==1 && value[0]==19);
    for(u32 addr:{4194303u,4194304u,0x1003fffu,0xffffffffu})
        assert(!readMemory(addr,value,4,client));
    check();
    assert(requests.front().body==std::string("r=gameid&m=")+hash);
    answer("r=gameid",R"({"Success":true,"GameID":0})");
    assert(screen==Check && requests.empty());
    check();
    answer("r=gameid","",-2);
    assert(screen==Check);
    check();
    answer("r=gameid",R"({"Success":true,"GameID":1234})");
    assert(screen==Login);
    signIn("Test","wrong",false);
    answer("r=login2&u=Test&p=wrong",R"({"Success":false,"Code":"invalid_credentials","Error":"Rejected"})",401);
    assert(screen==Login && requests.empty() && forgetToken);
    forgetToken=false;
    signIn("Test","pass",false);
    answer("r=login2&u=Test&p=pass",R"({"Success":true,"User":"Test","Token":"Fixture"})");
    assert(saveToken && requests.front().body.find(hash)!=std::string::npos);
    answer("r=achievementsets",R"({"Success":true,"GameId":1234,"ConsoleId":18,"Title":"Offline fixture",
        "ImageIconUrl":"https://example.invalid/badge.png","RichPresenceGameId":1234,"RichPresencePatch":"",
        "Sets":[{"AchievementSetId":777,"GameId":1234,"Title":null,"Type":"core",
        "ImageIconUrl":"https://example.invalid/badge.png","Achievements":[
        {"ID":501,"Title":"Example","Description":"Read a byte","Flags":3,"Points":5,
        "MemAddr":"0xH0001=3.2.","Author":"Tester","BadgeName":"00001","Created":12345,"Modified":12345}],
        "Leaderboards":[]}]})");
    assert(!requests.empty() && requests.front().body.find("&h=0&")!=std::string::npos);
    answer("r=startsession",R"({"Success":true,"Unlocks":[],"HardcoreUnlocks":[]})");
    assert(screen==Active && details().find("0 / 1 earned")!=std::string::npos);
    auto put=[](u32 a,u32 v){store(g.ram+(a&0x3fffff),v);};
    auto settings=g.dataAddress(0x2295410);
    put(g.dataAddress(0x216f8ac),settings);
    auto tick=[](bool blocked){
        evaluate(true);
        assert(suspended==blocked && requests.empty());
    };
    tick(false);
    g.ram[1]=3;
    tick(false); // One hit before the save mismatch.
    g.retroPaused=true;
    tick(true);
    g.ram[1]=0;
    g.retroPaused=false;
    tick(false);
    g.ram[1]=3;
    tick(false); // First hit again after resuming. Forget it again across an added song.
    put(settings+4,custom.songHash(0));
    tick(true);
    tick(true);
    for(unsigned i=25;i<custom.count();++i) {
        put(settings+4,custom.songHash(i));
        tick(true);
    }
    put(settings+4,0xea3ba3a0);
    g.tourLabel=49;
    g.tourLength=2;
    put(settings+0x648,custom.songHash(1));
    tick(true);
    g.tourLabel=0;
    put(settings+0x62c,2);
    tick(true);
    put(settings+0x62c,0);
    put(g.dataAddress(0x2174d68),0x22b0000);
    put(0x22b002c,custom.songHash(2));
    tick(true);
    put(g.dataAddress(0x2174d90),0x22b0200);
    put(g.dataAddress(0x2174d68),0);
    tick(true);
    assert(details().find("0 / 1 earned")!=std::string::npos);
    put(g.dataAddress(0x2174d90),0);
    put(g.dataAddress(0x2174d68),0x22b0000);
    put(0x22b002c,0xea3ba3a0);
    g.ram[1]=0;
    tick(false);
    g.ram[1]=3;
    tick(false);
    evaluate(true);
    assert(details().find("1 / 1 earned")!=std::string::npos && notices.size()>=2);
    assert(requests.front().body.find("&a=501&h=0&")!=std::string::npos);
    answer("r=awardachievement",R"({"Success":true,"AchievementID":501,"Score":0,"SoftcoreScore":5})");
    rc_client_do_frame(client);
    assert(requests.empty());
    init(g);
    signIn("Test","Fixture",true);
    answer("r=login2&u=Test&t=Fixture",R"({"Success":true,"User":"Test","Token":"Fixture"})");
    answer("r=achievementsets",R"({"Success":false,"Code":"not_found","Error":"Unknown game"})",404);
    assert(screen==Check && requests.empty());
    check();
    assert(!rc_client_get_user_info(client) && forgetToken);
    answer("r=gameid",R"({"Success":true,"GameID":1234})");
    assert(screen==Login);
    signIn("Test","Fixture",true);
    answer("r=login2",R"({"Success":true,"User":"Test","Token":"Fixture"})");
    answer("r=achievementsets","",-2);
    assert(screen==Retry);
    check();
    assert(screen==Busy);
    answer("r=achievementsets",R"({"Success":false,"Code":"not_found","Error":"Unknown game"})",404);
    assert(screen==Check && requests.empty());
    init(g);
    signIn("Test","old",true);
    answer("r=login2",R"({"Success":false,"Code":"expired_token","Error":"Expired"})",401);
    assert(screen==Login && forgetToken);
    init(g);
    signIn("Test","Fixture",true);
    answer("r=login2",R"({"Success":true,"User":"Test","Token":"Fixture"})");
    answer("r=achievementsets",R"({"Success":false,"Code":"expired_token","Error":"Expired"})",401);
    assert(screen==Login && forgetToken && !rc_client_get_user_info(client));
    init(g);
    signIn("Test","old",true);
    auto stale=requests.front().id;
    init(g);
    check();
    respond(stale,200,"{}",2);
    assert(screen==Busy && requests.size()==1);
    auto shift=4*(custom.offsetCount()-5226);
    put(g.dataAddress(0x2295bf4),4*custom.offsetCount());
    put(0x22b0000+shift,424242);
    put(0x2160020,0x22b0000+shift);
    assert(cartridgeWord(0x2160020)==0x22b0000 && cartridgeWord(0x22b0000)==424242);
    g.totalAddress=0x22b0000+shift;
    g.displayTotal=424242;
    g.originalTotal=1000;
    assert(cartridgeWord(0x22b0000)==1000);
    const u32 records=g.usa?0x22d2038:0x22d2234,artists=records+0x32dc;
    const u32 keys=136*custom.count(),added=keys+20*7;
    put(records+shift-12,0x19f10+added);
    assert(cartridgeWord(records-12)==0x19f10);
    auto glob=g.image+fetch<u32>(g.image+fetch<u32>(g.image+0x48));
    auto base=glob+fetch<u32>(glob+4*2009);
    for(u32 at:{records+33*128,artists,artists+24*12}) {
        u32 expected=fetch<u32>(base+at-records);
        put(at+shift,~expected);
        assert(cartridgeWord(at)==expected);
    }
    auto relocated=[&](u32 at,u32 offset) {
        put(0x2160020,at+shift+offset);
        assert(cartridgeWord(0x2160020)==at);
    };
    relocated(records+33*128,128*custom.count());
    relocated(records+33*136,keys);
    relocated(artists+24*12,keys+12*7);
    relocated(artists+24*20,added);
    relocated(records+0x19f10,added);
    put(artists+24*20+shift+added,12345);
    assert(cartridgeWord(artists+24*20)==12345);
    g.excluded.before[0]=500;
    g.excluded.after[0]=800;
    put(g.dataAddress(0x2295594),950);
    assert(cartridgeWord(g.dataAddress(0x2295594))==650);
    localServer(true);
    init(g);
    localServer();
    retro::stop();
    puts("DS hash and memory, added songs isolated, recheck, sign-in, Casual unlock, tokens and stale responses passed");
}
