// Windows front end. stage.cpp and Game.java do the same for Android.
#include "lan.h"
#include "gl.h"
#include "input.h"
#include "framecap.h"
#include "saves.h"
#include "sound.h"
#include "video.h"
#include "host.h"
#include "songs.folder.h"
#include <shlobj.h>
#include <bcrypt.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <xinput.h>
#include "windows.download.h"
#include "editor.h"
#include <chrono>
#include <mutex>
#include <optional>
#include <thread>

namespace fs=std::filesystem;
using Error=std::runtime_error;

namespace {
constexpr const char* usaHash="2d92a911d6e40aeedc5321fa4bc6e2d978146fb33fd879946f9ebefe6c4a3e83";
constexpr const char* europeHash="5e09534a1f8685204cb26e70caceea3004b172a31852cb328c49df336060814d";
constexpr const char* rockBand3Hash="ad5cddaae59af5468b916ff3d4189f79cd15e47deaa1f503a63214fb8a80350a";
std::atomic<bool> quitting{false}, paused{false};
enum : UINT { Loaded=WM_APP, Failed, Restart, SongFolder, Pick, Transfer };

std::wstring wide(const std::string& text) {
    std::wstring out(MultiByteToWideChar(CP_UTF8,0,text.data(),text.size(),nullptr,0),0);
    MultiByteToWideChar(CP_UTF8,0,text.data(),text.size(),out.data(),out.size());
    return out;
}

fs::path home() {
    static const fs::path folder=[] {
        std::wstring path(32768,0);
        path.resize(GetModuleFileNameW(nullptr,path.data(),path.size()));
        return fs::path(path).parent_path();
    }();
    return folder;
}

struct Settings {
    // A UTF-16 mark keeps file names in any language intact.
    const std::wstring file=[] {
        const auto path=home()/L"BrickStage.ini";
        if (!fs::exists(path)) std::ofstream(path,std::ios::binary)<<"\xff\xfe";
        return path.wstring();
    }();
    int number(const wchar_t* key,int fallback) const { return GetPrivateProfileIntW(L"BrickStage",key,fallback,file.c_str()); }
    std::wstring text(const wchar_t* key) const {
        std::wstring value(32768,0);
        value.resize(GetPrivateProfileStringW(L"BrickStage",key,L"",value.data(),value.size(),file.c_str()));
        return value;
    }
    void set(const wchar_t* key,const std::wstring& value) const { WritePrivateProfileStringW(L"BrickStage",key,value.c_str(),file.c_str()); }
    void set(const wchar_t* key,int value) const { set(key,std::to_wstring(value)); }
};

std::string sha256(const u8* data,u32 size) {
    u8 hash[32];
    const auto algorithm=reinterpret_cast<BCRYPT_ALG_HANDLE>(0x41); // BCRYPT_SHA256_ALG_HANDLE, missing from MinGW.
    if (BCryptHash(algorithm,nullptr,0,const_cast<u8*>(data),size,hash,sizeof hash)) return {};
    std::string text;
    for (u8 byte : hash) for (int shift : {4,0}) text+="0123456789abcdef"[(byte>>shift)&15];
    return text;
}

std::unique_ptr<Settings> settings;
std::atomic<int> layout, fps;
std::unique_ptr<GameData> game;
std::unique_ptr<SaveFiles> saves;
std::unique_ptr<Lan> lan;
std::string roomInfo;
std::optional<std::pair<std::string,std::string>> joinRequest; // Address and room code.
std::atomic<bool> inRoom{false};
std::thread gameThread, padThread;
HWND mainWindow, lowerWindow;

void tell(UINT message,const std::string& text={}) { PostMessageW(mainWindow,message,0,reinterpret_cast<LPARAM>(new std::wstring(wide(text)))); }

struct Panel {
    HWND window;
    std::atomic<int> mode, drawn{0};
    HANDLE wake=CreateEventW(nullptr,false,true,nullptr);
    std::atomic<bool> live{true};
    FrameCap cap;
    std::thread thread;
    Panel(HWND w,int m) : window(w), mode(m), thread([this] { run(); }) {}
    ~Panel() {
        live=false;
        SetEvent(wake);
        thread.join();
        CloseHandle(wake);
    }
    void run() {
        HDC dc=video::attach(window);
        if (!dc || !video::initPanel()) { tell(Failed,"This graphics driver does not support OpenGL ES 3."); return; }
        while (WaitForSingleObject(wake,INFINITE)==WAIT_OBJECT_0 && live) {
            RECT area;
            GetClientRect(window,&area);
            if (!area.right || !area.bottom) continue;
            drawn=video::drawPanel(area.right,area.bottom,mode,layout);
            SwapBuffers(dc);
        }
        video::detach();
        ReleaseDC(window,dc);
    }
    void update(int64_t now,bool changed) { if (cap.due(now,fps,changed)) SetEvent(wake); }
};
std::mutex panelLock; // The lower panel can come and go while the game runs.
std::unique_ptr<Panel> upper, lower;

std::mutex inputLock;
int keyboard=0, pad=0, pen=-1;
void send() { input(keyboard|pad,pen,inputTime()); }
void releaseInput() {
    std::lock_guard<std::mutex> guard(inputLock);
    keyboard=pad=0;
    pen=-1;
    input(-1,-1,0);
}

// ponytail: XInput pads only. Add Windows.Gaming.Input if a pad without Steam or an Xbox driver matters.
void readPads() {
    const struct { WORD button; int xbox, nintendo; } map[]={
        {XINPUT_GAMEPAD_A,2,1}, {XINPUT_GAMEPAD_B,1,2}, {XINPUT_GAMEPAD_X,2048,1024}, {XINPUT_GAMEPAD_Y,1024,2048},
        {XINPUT_GAMEPAD_BACK,4,4}, {XINPUT_GAMEPAD_START,8,8}, {XINPUT_GAMEPAD_DPAD_RIGHT,16,16},
        {XINPUT_GAMEPAD_DPAD_LEFT,32,32}, {XINPUT_GAMEPAD_DPAD_UP,64,64}, {XINPUT_GAMEPAD_DPAD_DOWN,128,128},
        {XINPUT_GAMEPAD_RIGHT_SHOULDER,256,256}, {XINPUT_GAMEPAD_LEFT_SHOULDER,512,512}};
    int user=-1;
    while (!quitting) {
        XINPUT_STATE state;
        if (user<0 || XInputGetState(user,&state)) {
            // Asking about an empty port is slow, so look for a new pad only now and then.
            user=-1;
            for (int i=0;i<4 && user<0;++i) if (!XInputGetState(i,&state)) user=i;
            if (user<0) state={};
        }
        int now=0;
        const bool labels=settings->number(L"labels",0);
        if (user>=0 && !paused) for (const auto& m : map) if (state.Gamepad.wButtons&m.button) now|=labels?m.nintendo:m.xbox;
        {
            std::lock_guard<std::mutex> guard(inputLock);
            if (now!=pad) { pad=now; send(); }
        }
        Sleep(user<0?1000:2);
    }
}

int key(WPARAM code) {
    switch (code) {
        case 'X': return 1;
        case 'Z': return 2;
        case VK_SHIFT: case VK_BACK: return 4;
        case VK_RETURN: return 8;
        case VK_RIGHT: return 16;
        case VK_LEFT: return 32;
        case VK_UP: return 64;
        case VK_DOWN: return 128;
        case 'W': return 256;
        case 'Q': return 512;
        case 'S': return 1024;
        case 'A': return 2048;
        default: return 0;
    }
}

folder::Scan library;
std::unique_ptr<SongLibrary> songs;

void load() {
    if(!library.unpackGame(home()/"Imports",[](const folder::File& f){
        return sha256(f.data(),f.size())==(f.data()[15]=='E'?usaHash:europeHash);
    }))throw Error(library.error);
    auto& image=library.lego;
    auto& expansion=library.rb3;
    settings->set(L"cartridge",fs::u8path(image.name).wstring());
    library.prepare(home()/"Imports",false);
    bool invalid=expansion && sha256(expansion.data(),expansion.size())!=rockBand3Hash;
    if(invalid)expansion={};
    auto pack=library.pack.data();
    custom::init(home());
    custom::originals.clear();
    const bool imported=expansion || pack;
    game=std::make_unique<GameData>();
    if (imported || !custom::list().empty()) {
        songs=std::make_unique<SongLibrary>();
        if (!library.open(*songs)) throw Error("Could not open the song library.");
        game->unpluggedArt=library.art.data();
        if (songs->count()) game->songs=songs.get();
    }
    fs::create_directories(home()/L"saves");
    saves=std::make_unique<SaveFiles>(home()/L"saves",image.data()[15]=='E'?"BLRE":"BLRP");
    // Preserve existing scores even when a source is temporarily absent.
    const auto save=saves->load(true);
    if (!save.empty() && !game->restoreSongProgress(save.data(),save.size())) throw Error("Could not read the imported song scores.");
    game->init(image.data(),save.empty()?nullptr:save.data());
    if (game->songs) game->songs->restoreCustom(*game);
    menu::init(*game);
    if(invalid)menu::notice("Choose an unmodified Rock Band 3 DS USA cartridge.");
    awards::load(home()/"saves"/(game->usa?"BLRE.awards":"BLRP.awards"));
    if(host::get("retro",1))retro::start(*game,home()/"saves"/"retro.token");
    timing::frame(*game);

    if (!video::init()) throw Error("This graphics driver does not support OpenGL ES 3.");
}

void roomFailed(const char* why) {
    INFO("Local multiplayer: %s",why);
    if(lan)lan->close();
    if (game->band.mode==Band::Scan) game->band.seat=game->band.mask=0;
    else game->band.error=1;
    menu::notice(game->band.mode==Band::Scan?"Check the code and use the same songs, edits and hidden songs.":why);
    roomInfo.clear();
}

void multiplayer() {
    auto& band=game->band;
    const int mode=band.mode;
    try {
        if (mode && (!inRoom || mode==Band::Prompt)) {
            if(!inRoom)lan=std::make_unique<Lan>(band,false,false,SongLibrary::roomKey(*game));
            inRoom=true;
            if (mode==Band::Host) {roomInfo=lan->host();menu::joinRoom();}
            else {
                lan->close();
                band.mode=Band::Scan;
                menu::joinRoom();
                return;
            }
        }
        auto request=std::move(joinRequest);
        joinRequest.reset();
        if (request && mode==Band::Scan) lan->join(request->first,request->second);
        const bool finding=mode==Band::Scan && !band.mask;
        lan->update();
        if (finding && band.mask) menu::notice("Host found. Select LAN Room to join.");
        if (!mode) { inRoom=false; roomInfo.clear(); }
    } catch (const std::exception& e) { roomFailed(e.what()); }
}

void play() {
    auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try {
        load();
        tell(Loaded);
        bool audio=false;
        std::string endpoint;
        for (unsigned frames=1;!quitting;++frames) {
            if (paused) {
                if (audio) sound::close();
                audio=false;
                Sleep(15);
                continue;
            }
            if ((!audio || sound::outputChanged()) && !sound::open()) throw Error("Windows has no working audio output. Connect one and start again.");
            if(!audio || endpoint!=sound::endpoint())menu::syncOutput(endpoint=sound::endpoint());
            audio=true;
            bool frozen=menuFrame(*game);
            retro::step(!frozen);
            if (game->failed) throw Error("The game stopped.");
            if (game->band.mode || inRoom) multiplayer();
            const int64_t now=std::chrono::steady_clock::now().time_since_epoch()/std::chrono::nanoseconds(1);
            {
                std::lock_guard<std::mutex> guard(panelLock);
                const int changed=video::updated;
                upper->update(now,lower?changed&1:changed);
                if (lower) lower->update(now,changed&2);
            }
            // EEPROM writes can span several frames. Only store a complete cartridge.
            if (game->dirty && GameData::validSave(game->save)) {
                SaveFiles::Bytes data(GameData::expandedSaveBytes);
                data.resize(game->copySave(data.data()));
                saves->persist(data);
                game->dirty=false;
            }
            if(frozen && !timing::preview())Sleep(16);
            else if (!sound::pace()) throw Error("The audio output disconnected.");
            if (frames%300==0) {
                if(game->ports[0].read(0)&0x20000)
                    INFO("Playing %08x",game->main.get(game->dataAddress(0x2295414),4));
                sound::report();
                video::report();
            }
        }
    } catch (const std::exception& e) {
        INFO("%s",e.what());
        tell(Failed,e.what());
    }
    sound::close();
    while(menu::active())menu::back();
    menu::stopDownload();
    folder::stop();
    retro::stop();
    lan.reset();
    video::shutdown();
    if(SUCCEEDED(com))CoUninitialize();
}

std::wstring chooseFile(const wchar_t* title,const wchar_t* filter,const wchar_t* saveAs=nullptr) {
    std::wstring path=saveAs?saveAs:L"";
    path.resize(32768);
    OPENFILENAMEW ask{sizeof ask};
    ask.hwndOwner=mainWindow;
    ask.lpstrTitle=title;
    ask.lpstrFilter=filter;
    ask.lpstrFile=path.data();
    ask.nMaxFile=path.size();
    ask.Flags=OFN_NOCHANGEDIR|OFN_EXPLORER|(saveAs?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    if (!(saveAs?GetSaveFileNameW(&ask):GetOpenFileNameW(&ask))) return {};
    path.resize(wcslen(path.c_str()));
    return path;
}
constexpr const wchar_t* cartridges=L"DS cartridges (*.nds, *.zip)\0*.nds;*.zip\0All files\0*.*\0";

int say(const std::wstring& text,UINT kind=MB_OK) { return MessageBoxW(mainWindow,text.c_str(),L"Brick Stage",kind); }

void restart() {
    quitting=true;
    if (gameThread.joinable()) gameThread.join();
    std::wstring program(32768,0);
    program.resize(GetModuleFileNameW(nullptr,program.data(),program.size()));
    ShellExecuteW(nullptr,nullptr,program.c_str(),nullptr,home().c_str(),SW_SHOWNORMAL);
    DestroyWindow(mainWindow);
}

void pickCartridge() {
    const auto path=chooseFile(L"Choose the USA or European LEGO Rock Band DS cartridge",cartridges);
    if (path.empty()) return;
    settings->set(L"cartridge",path);
    restart();
}

void transferSave(bool load,bool side) {
    const auto& file=side?saves->extra:saves->base;
    const wchar_t* filter=side?L"Extra songs (*.extra)\0*.extra\0":L"DS save (*.sav)\0*.sav\0";
    if (!load) {
        if (!fs::exists(file)) { menu::notice("There is nothing to export yet."); return; }
        const auto path=chooseFile(L"Export save",filter,file.filename().c_str());
        if (!path.empty()) fs::copy_file(file,path,fs::copy_options::overwrite_existing);
        return;
    }
    const auto path=chooseFile(L"Import save",filter);
    if (path.empty()) return;
    auto data=SaveFiles::read(path);
    if (!(side?SaveFiles::validExtra(data):SaveFiles::validBase(data)))
        throw Error(side?"Expected a Brick Stage .extra file.":"Expected a raw 512-byte LEGO Rock Band DS save.");
    // Stop the game first, so that it cannot write over the imported file.
    quitting=true;
    gameThread.join();
    if (side) { data.resize(data.size()-4); data.resize(SaveFiles::side); data[7]=3; data=SaveFiles::seal(data); }
    SaveFiles::replace(file,data);
    restart();
}

void setFullscreen(HWND window,bool on) {
    static WINDOWPLACEMENT placement[2];
    auto& saved=placement[window==lowerWindow];
    const LONG style=GetWindowLongW(window,GWL_STYLE);
    if (on==!(style&WS_CAPTION)) return;
    if (on) {
        saved.length=sizeof saved;
        GetWindowPlacement(window,&saved);
        MONITORINFO monitor{sizeof monitor};
        GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor);
        const RECT& r=monitor.rcMonitor;
        SetWindowLongW(window,GWL_STYLE,style&~WS_OVERLAPPEDWINDOW);
        SetWindowPos(window,HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(window,GWL_STYLE,style|WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(window,&saved);
        SetWindowPos(window,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_FRAMECHANGED);
    }
    if (window==mainWindow) settings->set(L"fullscreen",on);
}
bool isFullscreen(HWND window) { return !(GetWindowLongW(window,GWL_STYLE)&WS_CAPTION); }

void sizeClient(HWND window,int width,int height) {
    const int dpi=GetDpiForWindow(window);
    RECT r{0,0,MulDiv(width,dpi,96),MulDiv(height,dpi,96)};
    AdjustWindowRectExForDpi(&r,GetWindowLongW(window,GWL_STYLE),GetMenu(window)!=nullptr,0,dpi);
    SetWindowPos(window,nullptr,0,0,r.right-r.left,r.bottom-r.top,SWP_NOMOVE|SWP_NOZORDER);
}

void setTwoWindows(bool on) {
    if (on==bool(lowerWindow)) return;
    std::unique_ptr<Panel> old;
    if (on) {
        lowerWindow=CreateWindowW(L"BrickStage",L"Brick Stage · lower screen",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
            CW_USEDEFAULT,0,640,480,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        sizeClient(lowerWindow,620,540);
        std::lock_guard<std::mutex> guard(panelLock);
        upper->mode=0;
        lower=std::make_unique<Panel>(lowerWindow,1);
    } else {
        {
            std::lock_guard<std::mutex> guard(panelLock);
            upper->mode=2;
            old=std::move(lower);
        }
        old.reset();
        const HWND gone=lowerWindow;
        lowerWindow=nullptr;
        DestroyWindow(gone);
    }
    if (!isFullscreen(mainWindow)) sizeClient(mainWindow,on?960:1280,on?540:480);
    settings->set(L"two_windows",on);
    SetEvent(upper->wake);
}

fs::path chooseFolder() {
    BROWSEINFOW info{};
    info.hwndOwner=mainWindow;
    info.lpszTitle=L"Choose a song folder";
    info.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
    auto result=SHBrowseForFolderW(&info);
    if(!result)return {};
    wchar_t path[MAX_PATH];
    bool valid=SHGetPathFromIDListW(result,path);
    CoTaskMemFree(result);
    if(!valid)throw Error("Could not read the folder.");
    return path;
}

void pickSongs() {
    if(folder::busy()) {menu::notice("Cancel the current import first.");return;}
    auto path=chooseFolder();
    if(path.empty())return;
    folder::Scan found;
    found.scan(path);
    settings->set(L"songFolder",path.wstring());
    found.prepare(home()/"Imports",true);
}

void pause(bool on) {
    if(on)releaseInput();
    paused=on && !inRoom;
}

void touch(HWND window,int x,int y,bool begin) {
    const bool own=window==lowerWindow;
    if (!own && lowerWindow) return;
    RECT area;
    GetClientRect(window,&area);
    const int side=own?area.right:area.right/2;
    const int w=std::min<int>(side,area.bottom*4/3);
    int h=w*3/4;
    if (own && lower && lower->drawn>0) h=lower->drawn;
    x-=(own?0:side)+(side-w)/2;
    y-=(area.bottom-h)/2;
    std::lock_guard<std::mutex> guard(inputLock);
    if (x<0 || y<0 || x>=w || y>=h) { if (!begin) pen=-1; }
    else {
        const int row=own?video::touchRow(y,w,h):y*192/h;
        pen=row<0?-1:row*256+x*256/w;
    }
    send();
}

LRESULT CALLBACK windowEvent(HWND window,UINT message,WPARAM wp,LPARAM lp) {
    try {
        switch (message) {
            case WM_ERASEBKGND: return 1;
            case WM_PAINT: ValidateRect(window,nullptr); [[fallthrough]];
            case WM_SIZE: {
                auto& panel=window==lowerWindow?lower:upper;
                if (panel) SetEvent(panel->wake);
                return 0;
            }
            case WM_ACTIVATEAPP: pause(!wp); return 0;
            case Restart: restart(); return 0;
            case SongFolder: pickSongs(); return 0;
            case Pick:
                if(wp) {
                    auto path=chooseFile(L"Choose Rock Band 3 DS",cartridges);
                    if(!path.empty())settings->set(L"rockband3",path);
                } else pickCartridge();
                return 0;
            case Transfer: transferSave(wp,lp); return 0;
            case WM_CHAR:
                if(menu::typing())menu::type(char16_t(wp));
                return 0;
            case WM_KEYDOWN: case WM_KEYUP: {
                const bool on=message==WM_KEYDOWN;
                if (on && !(lp&(1<<30))) {
                    if (wp==VK_F11) { setFullscreen(window,!isFullscreen(window)); return 0; }
                    if (wp==VK_F10) { setTwoWindows(!lowerWindow); return 0; }
                    if (wp==VK_ESCAPE) { menu::pause(); return 0; }
                }
                if(on && menu::typing() && ((wp>='A' && wp<='Z') || wp==VK_SHIFT || wp==VK_BACK))return 0;
                if (const int bit=key(wp)) {
                    std::lock_guard<std::mutex> guard(inputLock);
                    if (on) keyboard|=bit; else keyboard&=~bit;
                    send();
                }
                return 0;
            }
            case WM_SYSKEYDOWN:
                // F10 would otherwise open the menu bar.
                if (wp==VK_F10) { if (!(lp&(1<<30))) setTwoWindows(!lowerWindow); return 0; }
                break;
            case WM_LBUTTONDOWN: SetCapture(window); touch(window,short(LOWORD(lp)),short(HIWORD(lp)),true); return 0;
            case WM_MOUSEMOVE: if (wp&MK_LBUTTON) touch(window,short(LOWORD(lp)),short(HIWORD(lp)),false); return 0;
            case WM_LBUTTONUP: ReleaseCapture(); [[fallthrough]];
            case WM_CAPTURECHANGED: {
                std::lock_guard<std::mutex> guard(inputLock);
                pen=-1;
                send();
                return 0;
            }
            case WM_CLOSE:
                if (window==lowerWindow) { setTwoWindows(false); return 0; }
                break;
            case WM_DESTROY:
                if (window==mainWindow) PostQuitMessage(0);
                return 0;
            case Loaded: case Failed: {
                const std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
                if (message==Loaded) SetWindowTextW(mainWindow,L"Brick Stage");
                if (message==Failed) {
                    say(*text,MB_ICONERROR);
                    if (!saves) pickCartridge(); // It failed while loading. Offer another file.
                    DestroyWindow(mainWindow);
                }
                return 0;
            }
        }
    } catch (const std::exception& e) {
        if(quitting) {say(wide(e.what()),MB_ICONERROR);DestroyWindow(mainWindow);}
        else menu::notice(e.what());
        return 0;
    }
    return DefWindowProcW(window,message,wp,lp);
}
}


namespace host {
void chooseSong(bool folder,SongChoice done) {
    auto path=chooseFile(folder?L"Choose song.brickchart":L"Choose audio",
        folder?L"Song chart\0song.brickchart\0":L"Audio\0*.ogg;*.mp3;*.wav\0");
    if (!path.empty()) done(folder?fs::path(path).parent_path():fs::path(path));
}
void pollSong() {}
fs::path staging() {
    std::error_code ec;
    auto dir=home()/"Transfers"/custom::newId();
    return fs::create_directories(dir,ec)?dir:fs::path{};
}
void shareSong(const fs::path& path) {
    menu::notice("Exported to Transfers / "+path.filename().string());
}
std::string digest(const std::vector<u8>& b) {return sha256(b.data(),b.size());}


static std::wstring name(const std::string& key) {
    if(key=="swapFace")return L"labels";
    if(key=="rb3")return L"use_rockband3";
    if(key=="pack")return L"use_unplugged";
    return wide(key);
}
int get(const char* key,int fallback) {
    if(!strcmp(key,"legacySongs"))
        return !settings->text(L"songs").empty() || !settings->text(L"use_unplugged").empty() ||
            !settings->text(L"pack").empty() || !settings->text(L"packPath").empty();
    return settings->number(name(key).c_str(),fallback);
}
void set(const char* key,int value) {
    if(!strcmp(key,"layout"))layout=value;
    if(!strcmp(key,"fps"))fps=value;
    settings->set(name(key).c_str(),value);
}
std::string get(const char* key,const char* fallback) {
    if(!strcmp(key,"room"))return roomInfo.empty()?fallback:roomInfo;
    auto s=settings->text(name(key).c_str());
    if(s.empty())return fallback;
    std::string out(WideCharToMultiByte(CP_UTF8,0,s.data(),s.size(),nullptr,0,nullptr,nullptr),0);
    WideCharToMultiByte(CP_UTF8,0,s.data(),s.size(),out.data(),out.size(),nullptr,nullptr);
    return out;
}
void set(const char* key,const std::string& value) {settings->set(name(key).c_str(),wide(value));}
void restart() {PostMessageW(mainWindow,Restart,0,0);}
void exitApp() {PostMessageW(mainWindow,WM_CLOSE,0,0);}
void pickFolder() {PostMessageW(mainWindow,SongFolder,0,0);}
void pickFile(const char* kind) {PostMessageW(mainWindow,Pick,!strcmp(kind,"rb3"),0);}
void exportFile(const char* kind) {PostMessageW(mainWindow,Transfer,0,!strcmp(kind,"extra"));}
void importFile(const char* kind) {PostMessageW(mainWindow,Transfer,1,!strcmp(kind,"extra"));}
void join(const std::string& address,const std::string& code) {joinRequest.emplace(address,code);}
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
    settings=std::make_unique<Settings>();
    layout=settings->number(L"layout",7);
    fps=settings->number(L"fps",60);
    timeBeginPeriod(1);
    OleInitialize(nullptr);

    WNDCLASSEXW type{sizeof type,CS_OWNDC,windowEvent,0,0,instance,LoadIconW(instance,MAKEINTRESOURCEW(1)),
        LoadCursorW(nullptr,MAKEINTRESOURCEW(32512)),nullptr,nullptr,L"BrickStage",
        (HICON)LoadImageW(instance,MAKEINTRESOURCEW(1),IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED)};
    RegisterClassExW(&type);
    mainWindow=CreateWindowW(L"BrickStage",L"Brick Stage · Checking your game image",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,0,1280,560,
        nullptr,nullptr,instance,nullptr);
    // The stage renders off screen. Its context only needs a window that outlives the game thread.
    video::stageWindow=CreateWindowW(L"BrickStage",L"",WS_POPUP,0,0,8,8,nullptr,nullptr,instance,nullptr);
    sizeClient(mainWindow,1280,480);
    ShowWindow(mainWindow,show);
    upper=std::make_unique<Panel>(mainWindow,2);
    if (settings->number(L"two_windows",0)) setTwoWindows(true);
    if (settings->number(L"fullscreen",0)) setFullscreen(mainWindow,true);

    auto saved=settings->text(L"cartridge");
#ifdef BRICK_US_ONLY
    library.only='E';
#elif !defined(BRICK_DUAL)
    library.only='P';
#endif
    library.add(folder::mapFile(saved),folder::Scan::Saved);
    auto dir=settings->text(L"songFolder");
    if(!dir.empty())library.scan(dir);
    for(auto key:{L"rockband3",L"packPath"})library.add(folder::mapFile(settings->text(key)));
    library.scan(home(),false);
    library.scan(home().parent_path(),false);
    if(!library.lego) {
        auto path=chooseFolder();
        if(!path.empty()) {
            library.scan(path);
            settings->set(L"songFolder",path.wstring());
            if(!library.lego)say(L"Choose a folder containing the original LEGO Rock Band DS .nds file.");
        }
    }
    if(!library.lego)DestroyWindow(mainWindow);
    else {
        gameThread=std::thread(play);
        padThread=std::thread(readPads);
    }

    MSG message;
    while (GetMessageW(&message,nullptr,0,0)>0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    quitting=true;
    if (gameThread.joinable()) gameThread.join();
    if (padThread.joinable()) padThread.join();
    upper.reset();
    lower.reset();
    return 0;
}
