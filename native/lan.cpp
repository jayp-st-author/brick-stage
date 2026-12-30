#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include "lan.h"
#include <random>
#include <stdexcept>

namespace {
constexpr unsigned row=75, toGuest=2+4*row, toHost=5+row;
constexpr u_short port=38471;
constexpr const char* noNetwork="Connect both players to the same private IPv4 Wi-Fi or Ethernet network.";

struct Address { u32 ip; int bits; bool gateway; };
#ifdef BRICK_LAN_TEST
// Loopback only, so tests need no network and Windows Firewall has nothing to ask.
bool isPrivate(u32 ip) { return ip==INADDR_LOOPBACK; }
std::vector<Address> localAddresses() { return {{INADDR_LOOPBACK,8,true}}; }
#else
bool isPrivate(u32 ip) { return ip>>24==10 || ip>>20==0xac1 || ip>>16==0xc0a8; }

// Wi-Fi and Ethernet only. Virtual switches have no gateway, so they come last.
std::vector<Address> localAddresses() {
    ULONG size=64*1024;
    std::vector<u8> memory(size);
    auto* list=reinterpret_cast<IP_ADAPTER_ADDRESSES*>(memory.data());
    std::vector<Address> found;
    if (GetAdaptersAddresses(AF_INET,GAA_FLAG_INCLUDE_GATEWAYS,nullptr,list,&size)) return found;
    for (auto* adapter=list;adapter;adapter=adapter->Next) {
        if (adapter->OperStatus!=IfOperStatusUp ||
            (adapter->IfType!=IF_TYPE_ETHERNET_CSMACD && adapter->IfType!=IF_TYPE_IEEE80211)) continue;
        for (auto* a=adapter->FirstUnicastAddress;a;a=a->Next) {
            const u32 ip=ntohl(reinterpret_cast<sockaddr_in*>(a->Address.lpSockaddr)->sin_addr.s_addr);
            if (isPrivate(ip)) found.push_back({ip,a->OnLinkPrefixLength,adapter->FirstGatewayAddress!=nullptr});
        }
    }
    std::stable_partition(found.begin(),found.end(),[](const Address& a) { return a.gateway; });
    return found;
}
#endif
sockaddr_in endpoint(u32 ip,u_short number) {
    sockaddr_in result{};
    result.sin_family=AF_INET;
    result.sin_port=htons(number);
    result.sin_addr.s_addr=htonl(ip);
    return result;
}
u64 now() { return GetTickCount64(); }
bool waiting() { return WSAGetLastError()==WSAEWOULDBLOCK; }
}

struct Lan::Peer {
    SOCKET socket;
    const unsigned incoming, packet;
    std::vector<u8> in, out;
    bool joined=false, admitted=false;
    u64 last=now(), sent=0;
    Peer(SOCKET s,bool host) : socket(s), incoming(host?toHost:toGuest), packet(host?toGuest:toHost) {
        u_long on=1;
        ioctlsocket(socket,FIONBIO,&on);
        BOOL quick=true;
        setsockopt(socket,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<char*>(&quick),sizeof quick);
    }
    ~Peer() { closesocket(socket); }
    bool read() {
        const size_t have=in.size();
        in.resize(incoming);
        const int count=recv(socket,reinterpret_cast<char*>(&in[have]),incoming-have,0);
        const bool idle=count<0 && waiting();
        in.resize(have+std::max(count,0));
        if ((count<=0 && !idle) || now()-last>8000) throw std::runtime_error("Connection closed.");
        if (in.size()<incoming) return false;
        last=now();
        return true;
    }
    void send() {
        if (out.empty()) return;
        const int count=::send(socket,reinterpret_cast<char*>(out.data()),out.size(),0);
        if (count<0 && !waiting()) throw std::runtime_error("Connection closed.");
        out.erase(out.begin(),out.begin()+std::max(count,0));
    }
    bool enqueue(bool event) {
        if (!event && now()-sent<200) return false;
        if (out.size()+packet>8*packet) throw std::runtime_error("Local player fell behind.");
        sent=now();
        return true;
    }
    void put(const u8* data,unsigned count) { out.insert(out.end(),data,data+count); }
};

Lan::Lan(Band& band,bool rockBand3,bool unplugged,u32 identity)
    : game(band), library(identity+(unplugged?(rockBand3?600000000:500000000):rockBand3?200000000:0)), listener(INVALID_SOCKET) {
    WSADATA data;
    WSAStartup(MAKEWORD(2,2),&data);
}
Lan::~Lan() { close(); WSACleanup(); }

void Lan::close() {
    active=false;
    if (listener!=INVALID_SOCKET) closesocket(listener);
    listener=INVALID_SOCKET;
    for (auto& peer : peers) peer.reset();
}

std::string Lan::host() {
    close();
    const auto addresses=localAddresses();
    if (addresses.empty()) throw std::runtime_error(noNetwork);
    std::random_device random;
    const int pin=std::uniform_int_distribution<int>(10000000,99999999)(random);
    code=pin+library;
    listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    auto local=endpoint(addresses[0].ip,port);
    u_long on=1;
    if (listener==INVALID_SOCKET || ioctlsocket(listener,FIONBIO,&on) ||
        bind(listener,reinterpret_cast<sockaddr*>(&local),sizeof local) || listen(listener,4)) {
        close();
        throw std::runtime_error("Could not open the room on this network.");
    }
    active=true;
    char text[INET_ADDRSTRLEN];
    inet_ntop(AF_INET,&local.sin_addr,text,sizeof text);
    return std::string(text)+"  /  "+std::to_string(pin);
}

void Lan::join(const std::string& address,const std::string& pin) {
    close();
    in_addr parsed;
    if (pin.size()!=8 || pin.find_first_not_of("0123456789")!=std::string::npos)
        throw std::runtime_error("Enter the host's 8-digit room code.");
    if (inet_pton(AF_INET,address.c_str(),&parsed)!=1 || !isPrivate(ntohl(parsed.s_addr)))
        throw std::runtime_error("Enter a private IPv4 address.");
    const u32 ip=ntohl(parsed.s_addr);
    code=std::stoi(pin)+library;
    for (const auto& a : localAddresses()) {
        if (a.bits<1 || a.bits>32 || (a.ip^ip)>>(32-a.bits)) continue;
        auto peer=std::make_unique<Peer>(socket(AF_INET,SOCK_STREAM,IPPROTO_TCP),false);
        auto local=endpoint(a.ip,0), remote=endpoint(ip,port);
        if (bind(peer->socket,reinterpret_cast<sockaddr*>(&local),sizeof local) ||
            (connect(peer->socket,reinterpret_cast<sockaddr*>(&remote),sizeof remote) && !waiting()))
            throw std::runtime_error("Could not reach the host.");
        peers[0]=std::move(peer);
        started=now();
        active=true;
        return;
    }
    throw std::runtime_error(noNetwork);
}

static void clearRow(Band& game,int i) {
    memset(game.rows[i],0,row);
    game.rows[i][68]=game.mask;
}
static bool event(const Band& game,int i) {
    for (unsigned j=0;j<row;++j) if (j!=68 && game.rows[i][j]) return true;
    return false;
}

void Lan::parent() {
    sockaddr_in remote{};
    int length=sizeof remote;
    const SOCKET incoming=accept(listener,reinterpret_cast<sockaddr*>(&remote),&length);
    if (incoming!=INVALID_SOCKET) {
        int seat=1;
        while (seat<4 && peers[seat]) ++seat;
        if (seat==4 || !isPrivate(ntohl(remote.sin_addr.s_addr))) closesocket(incoming);
        else peers[seat]=std::make_unique<Peer>(incoming,true);
    }
    int mask=1;
    for (int i=1;i<4;++i) {
        clearRow(game,i);
        auto& p=peers[i];
        if (!p) continue;
        if (p->joined && !(game.mask&(1<<i))) { p.reset(); continue; }
        try {
            if (p->read()) {
                const int request=p->in[4];
                if (__builtin_bswap32(fetch<u32>(p->in.data()))!=code || (request!=Band::Join && request!=Band::Scan))
                    throw std::runtime_error("Wrong room.");
                p->admitted=true;
                p->joined=request==Band::Join;
                if (p->joined) memcpy(game.rows[i],&p->in[5],row);
                p->in.clear();
            }
            if (p->joined) mask|=1<<i;
        } catch (const std::runtime_error&) { p.reset(); }
    }
    bool send=game.mask!=mask;
    for (int i=0;i<4;++i) if ((mask&(1<<i)) && event(game,i)) send=true;
    game.mask=mask;
    for (int i=1;i<4;++i) {
        auto& p=peers[i];
        if (!p || !p->admitted) continue;
        try {
            if (p->enqueue(send && p->joined)) {
                const u8 head[]={u8(i),u8(mask|1<<i)}, none[row]{};
                p->put(head,2);
                for (int j=0;j<4;++j) p->put(p->joined && (mask&(1<<j))?game.rows[j]:none,row);
            }
            p->send();
        } catch (const std::runtime_error&) { p.reset(); }
    }
}

void Lan::child() {
    auto& p=*peers[0];
    if (started) {
        WSAPOLLFD poll{p.socket,POLLOUT,0};
        WSAPoll(&poll,1,0);
        if (poll.revents&(POLLERR|POLLHUP) || now()-started>8000) throw std::runtime_error("Could not reach the host.");
        if (!(poll.revents&POLLOUT)) return;
        started=0;
    }
    for (int i=0;i<4;++i) if (i!=game.seat) clearRow(game,i);
    if (p.read()) {
        const int seat=p.in[0], mask=p.in[1];
        if (seat<1 || seat>3 || mask>15 || !(mask&1) || !(mask&(1<<seat)) || (game.seat && game.seat!=seat))
            throw std::runtime_error("Invalid room.");
        game.seat=seat;
        game.mask=mask;
        for (int i=0;i<4;++i) if (i!=seat) memcpy(game.rows[i],&p.in[2+i*row],row);
        p.in.clear();
    }
    const bool joined=game.mode==Band::Join;
    if (p.enqueue(joined && (!p.joined || event(game,game.seat)))) {
        p.joined=joined;
        const u32 key=__builtin_bswap32(code);
        p.put(reinterpret_cast<const u8*>(&key),4);
        p.put(&game.mode,1);
        p.put(game.rows[game.seat],row);
    }
    p.send();
}

void Lan::update() {
    if (!game.mode) { if (active) close(); return; }
    if (!active || (game.mode!=Band::Scan && !game.tick)) return;
    game.tick=0;
    if (listener!=INVALID_SOCKET) parent(); else child();
}
