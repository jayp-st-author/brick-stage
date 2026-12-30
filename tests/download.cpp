// Test build only. The fixture listens on the loopback interface.
#define BRICK_DOWNLOAD_TEST
#define SITE_URL "http://127.0.0.1:38472"
#include <winsock2.h>
#include <windows.h>
#include "windows.download.h"
#include <cassert>
#include <thread>
int main() {
    WSADATA data;
    assert(!WSAStartup(MAKEWORD(2,2),&data));
    SOCKET server=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    sockaddr_in address{};
    address.sin_family=AF_INET;
    address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    address.sin_port=htons(38472);
    assert(!bind(server,(sockaddr*)&address,sizeof address) && !listen(server,1));
    std::thread fixture([&]{
        for(int i=0;i<4;i++) {
            auto client=accept(server,nullptr,nullptr);
            char buf[4096];
            int n=recv(client,buf,sizeof buf,0);
            assert(n>0);
            std::string request(buf,n);
            assert(request.find("GET /catalog.json ")==0 && request.find("User-Agent: BrickStage")!=request.npos);
            if(i==3) {
                host::cancelDownload();
                // No response. Closing the request must wake both ends before the HTTP timeout.
                DWORD timeout=3000;
                setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,(char*)&timeout,sizeof timeout);
                assert(recv(client,buf,sizeof buf,0)<=0 && WSAGetLastError()!=WSAETIMEDOUT);
                closesocket(client);
                continue;
            }
            const char* response=i==2?"HTTP/1.1 302 Found\r\nLocation: /other\r\nContent-Length: 0\r\n\r\n":
                "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\ntest";
            assert(send(client,response,strlen(response),0)>0);
            closesocket(client);
        }
    });
    std::vector<uint8_t> result;
    assert(!host::download("//other",4,result) && !host::download("../other",4,result));
    assert(host::download("catalog.json",4,result) && std::string(result.begin(),result.end())=="test");
    assert(!host::download("catalog.json",3,result));
    assert(!host::download("catalog.json",4,result));
    assert(!host::download("catalog.json",4,result) && host::cancelled);
    assert(!host::download("catalog.json",4,result));
    fixture.join();
    closesocket(server);
    WSACleanup();
}
