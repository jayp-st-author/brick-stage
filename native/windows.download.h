#pragma once
#include "host.h"
#include <winhttp.h>
#include <condition_variable>
#include <mutex>

namespace host {
// One download at a time. The worker owns the handle and buffer until HANDLE_CLOSING.
static std::mutex downloadLock;
static std::condition_variable wakeDownload;
static DWORD completion,received;
void cancelDownload() {
    std::lock_guard guard(downloadLock);
    cancelled=true;
    wakeDownload.notify_one();
}
static void CALLBACK completed(HINTERNET,DWORD_PTR,DWORD status,void*,DWORD size) {
    std::lock_guard guard(downloadLock);
    completion=status;
    received=size;
    wakeDownload.notify_one();
}
struct Request {
    HINTERNET h;
    bool wait(DWORD status,DWORD* bytes=nullptr) {
        std::unique_lock guard(downloadLock);
        wakeDownload.wait(guard,[]{return cancelled || completion;});
        if(bytes)*bytes=received;
        bool ok=!cancelled && completion==status;
        completion=0;
        return ok;
    }
    ~Request() {
        WinHttpCloseHandle(h);
        std::unique_lock guard(downloadLock);
        wakeDownload.wait(guard,[]{return completion==WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING;});
        completion=0;
    }
};
bool download(const std::string& relative,size_t limit,std::vector<uint8_t>& out) {
    if(!validPath(relative) || cancelled)return false;
    struct Handle {
        HINTERNET h;
        ~Handle() {if(h)WinHttpCloseHandle(h);}
    };
    std::string url=site+("/"+relative);
    std::wstring address(url.begin(),url.end());
    URL_COMPONENTS parts{sizeof parts};
    parts.dwHostNameLength=parts.dwUrlPathLength=parts.dwExtraInfoLength=1;
    if(!WinHttpCrackUrl(address.c_str(),0,0,&parts) || parts.dwExtraInfoLength)return false;
    std::wstring name(parts.lpszHostName,parts.dwHostNameLength);
#ifdef BRICK_DOWNLOAD_TEST
    if(name!=L"127.0.0.1")return false;
    constexpr DWORD flags=0;
#else
    if(parts.nScheme!=INTERNET_SCHEME_HTTPS)return false;
    constexpr DWORD flags=WINHTTP_FLAG_SECURE;
#endif
    Handle session{WinHttpOpen(L"BrickStage",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,WINHTTP_FLAG_ASYNC)};
    if(!session.h || !WinHttpSetTimeouts(session.h,20000,20000,20000,20000))return false;
    Handle server{WinHttpConnect(session.h,name.c_str(),parts.nPort,0)};
    if(!server.h)return false;
    Handle req{WinHttpOpenRequest(server.h,L"GET",parts.lpszUrlPath,nullptr,nullptr,nullptr,flags)};
    DWORD disable=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
    uint8_t bytes[16384];
    if(!req.h || !WinHttpSetOption(req.h,WINHTTP_OPTION_DISABLE_FEATURE,&disable,sizeof disable) ||
       WinHttpSetStatusCallback(req.h,completed,WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS |
           WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING,0)==WINHTTP_INVALID_STATUS_CALLBACK)return false;
    Request request{req.h};
    req.h=nullptr;
    if(!WinHttpSendRequest(request.h,nullptr,0,nullptr,0,0,1) ||
       !request.wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE) ||
       !WinHttpReceiveResponse(request.h,nullptr) || !request.wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE))return false;
    DWORD code=0,n=sizeof code;
    if(!WinHttpQueryHeaders(request.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&code,&n,nullptr) || code!=200)return false;
    out.clear();
    while(!cancelled) {
        if(!WinHttpReadData(request.h,bytes,sizeof bytes,nullptr) ||
           !request.wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE,&n) || n>limit-out.size())return false;
        if(!n)return !cancelled;
        out.insert(out.end(),bytes,bytes+n);
    }
    return false;
}
}
