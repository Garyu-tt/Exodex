#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <exoui/widgets.hpp>
#include <exoui/win32_host.hpp>
#include "protocol.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <future>
#include <mutex>
#include <thread>
#include <utility>

namespace fs=std::filesystem;
using namespace exoui;
using namespace std::chrono_literals;
namespace {
struct Handle {
    HANDLE value{};
    explicit Handle(HANDLE h=nullptr):value(h){}
    ~Handle(){ reset(); }
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    void reset(){ if(value && value!=INVALID_HANDLE_VALUE) CloseHandle(value); value=nullptr; }
};
std::wstring quote(const std::wstring& x) {
    std::wstring r=L"\""; unsigned n=0;
    for(wchar_t c:x) {
        if(c==L'\\') { ++n; continue; }
        if(c==L'"') r.append(n*2+1,L'\\');
        else r.append(n,L'\\');
        n=0; r+=c;
    }
    r.append(n*2,L'\\'); return r+L'"';
}
std::wstring wide(std::string_view s) {
    if(s.empty()) return {};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
    if(!n) return L"Invalid UTF-8";
    std::wstring r(n,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),r.data(),n);
    return r;
}
void check(BOOL success,const char* why) { if(!success) throw std::runtime_error(std::string(why)+" (Win32 "+std::to_string(GetLastError())+")"); }
struct Core {
    fs::path exe, root;
    std::string run(const std::wstring& verb,const std::string& input={}) const {
        // No shell, no port, no arbitrary executable: fixed adjacent core and explicit arguments.
        if(input.size()>65536) throw std::runtime_error("Input exceeds 65536 bytes");
        static std::mutex launch;
        std::unique_lock lk(launch);
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        Handle readOut,writeOut,readIn,writeIn;
        check(CreatePipe(&readOut.value,&writeOut.value,&sa,0),"stdout pipe");
        check(CreatePipe(&readIn.value,&writeIn.value,&sa,0),"stdin pipe");
        check(SetHandleInformation(readOut.value,HANDLE_FLAG_INHERIT,0),"stdout inheritance");
        check(SetHandleInformation(writeIn.value,HANDLE_FLAG_INHERIT,0),"stdin inheritance");
        STARTUPINFOW si{}; si.cb=sizeof(si); si.dwFlags=STARTF_USESTDHANDLES;
        si.hStdInput=readIn.value; si.hStdOutput=writeOut.value; si.hStdError=writeOut.value;
        PROCESS_INFORMATION pi{};
        auto args=quote(exe.native())+L" "+quote(verb)+L" "+quote(root.native());
        check(CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,exe.parent_path().c_str(),&si,&pi),"start Exodex-core.exe");
        Handle process(pi.hProcess),thread(pi.hThread);
        readIn.reset(); writeOut.reset(); lk.unlock();
        if(!input.empty()) {
            DWORD written=0;
            check(WriteFile(writeIn.value,input.data(),static_cast<DWORD>(input.size()),&written,nullptr),"write request");
            if(written!=input.size()) throw std::runtime_error("partial request");
        }
        writeIn.reset();
        std::string out; char bytes[8192]; DWORD got=0; bool oversized=false;
        while(ReadFile(readOut.value,bytes,sizeof(bytes),&got,nullptr) && got) {
            if(!oversized && out.size()+got<=exodex::WireLimit) out.append(bytes,got);
            else oversized=true;
        }
        WaitForSingleObject(process.value,INFINITE);
        DWORD code=0; check(GetExitCodeProcess(process.value,&code),"core exit status");
        if(oversized) throw std::runtime_error("Core output too large");
        if(code!=0) throw std::runtime_error("Core rejected request: "+out.substr(0,1500));
        return out;
    }
    exodex::Snapshot read() const { return exodex::parse(run(L"disk-native-state")); }
};
// Packaged task futures do not block the window's close. Already claimed commands
// remain owned by the Rust worker; no automatic retries or process termination.
template<class F> auto job(F f) {
    std::packaged_task task(std::move(f)); auto future=task.get_future();
    std::thread(std::move(task)).detach(); return future;
}
template<class T> bool ready(std::future<T>& f) {return f.valid() && f.wait_for(0ms)==std::future_status::ready;}
std::string compact(std::string s) {
    for(char& c:s) if(c=='\r'||c=='\n'||c=='\t') c=' ';
    return s;
}
struct App {
    HWND hwnd{};
    Core core;
    Surface surface;
    Win32Host host;
    Theme theme=exoui::theme(Appearance::Obsidian);
    exodex::Snapshot state;
    int page=0;
    std::string selected, composer, model, spec, status="Opening ExoDisk...", failure;
    bool loaded=false, attached=false;
    std::future<exodex::Snapshot> reading;
    std::future<std::string> action,pumping;
    std::chrono::steady_clock::time_point nextRead{},nextPump{};
    explicit App(Core c):core(std::move(c)) {}
    bool refresh() {
        bool changed=false; auto now=std::chrono::steady_clock::now();
        if(ready(reading)) {
            try {auto fresh=reading.get(); if(!loaded) model=fresh.model; state=std::move(fresh); loaded=true; failure.clear();}
            catch(const std::exception& e){failure=e.what(); loaded=false;}
            changed=true;
        }
        if(ready(action)) {
            try { status="Accepted by core: "+compact(action.get()); nextRead={}; }
            catch(const std::exception& e){ status=e.what(); }
            changed=true;
        }
        if(ready(pumping)) {
            try { auto result=pumping.get(); if(result.find("processed=true")!=result.npos) nextRead={}; }
            catch(const std::exception& e){ status=e.what(); }
            changed=true;
        }
        if(!reading.valid() && now>=nextRead) {
            auto c=core; reading=job([c]{return c.read();}); nextRead=now+2s;
        }
        // Only process already validated, explicitly queued commands. Neither
        // polling nor opening the app makes a provider request.
        bool queued=std::any_of(state.commands.begin(),state.commands.end(),[](const auto& c){return c.status=="queued";});
        if(loaded && queued && !pumping.valid() && now>=nextPump) {
            auto c=core; pumping=job([c]{return c.run(L"disk-pump");}); nextPump=now+2s;
        }
        return changed;
    }
    bool submit(std::wstring verb,std::string input) {
        if(!loaded || action.valid()) return false;
        auto c=core; action=job([c,verb=std::move(verb),input=std::move(input)]{return c.run(verb,input);});
        status="Request submitted to local core";return true;
    }
    void enqueue(std::string verb,std::string id={},std::string body={}) {
        submit(L"disk-native-command",exodex::command(verb,id,body));
    }
    const exodex::Message* message() const {
        for(const auto& m:state.messages) if(m.id==selected)return &m;
        return state.messages.empty()?nullptr:&state.messages.back();
    }
    void label(Rect r,std::string_view t,float size=13, bool strong=false, bool muted=false,bool wrap=false) {
        auto st=theme.typography(size,strong?600:400); if(muted)st.color=theme.muted;
        st.wrap=wrap;st.ellipsis=!wrap; surface.text(r,t,st);
    }
    void btn(std::string_view id,Rect r,std::string_view label,std::function<void()> call,bool enabled=true,bool primary=false,Icon icon=Icon::None) {
        ButtonOptions o; o.enabled=enabled; o.style=primary?ButtonStyle::Primary:ButtonStyle::Normal;o.icon=icon;
        surface.button(id,r,label,std::move(call),o);
    }
    void field(std::string_view id, Rect r, std::string& value,std::string placeholder,bool multi=false,std::size_t max=4096,bool readonly=false) {
        InputOptions o;o.placeholder=std::move(placeholder);o.multiline=multi;o.maxLength=max;o.readOnly=readonly;
        auto p=&value;surface.input(id,r,value,[p](std::string s){*p=std::move(s);},o);
    }
    void compose(float w,float h) {
        surface.begin(theme); surface.rect({0,0,w,h},theme.base);
        const float rail=std::min(176.f,w*.26f), x=rail+20, cw=std::max(1.f,w-x-20);
        surface.rect({0,0,rail,h},theme.chrome);surface.line({rail,0},{rail,h},theme.border);
        surface.icon(Icon::Layers,{14,17,24,24},theme.accent);
        label({48,16,rail-50,26},"Exodex",19,true);
        const std::array<std::string,5> names={"Home","Agents","Projects","Automations","Settings"};
        const std::array<Icon,5> icons={Icon::Home,Icon::Users,Icon::Folder,Icon::Activity,Icon::Settings};
        for(int i=0;i<5;i++) surface.nav("nav/"+std::to_string(i),{8,68.f+i*44,rail-16,40},names[i],icons[i],i==page,[this,i]{page=i;});
        label({12,h-65,rail-24,22},"ExoDisk",12,true);
        label({12,h-41,rail-24,22},loaded?state.worker:"Offline",12,false,true);
        label({x,16,cw,32},names[page],24,true);
        label({x,54,cw,22},loaded?"Local workspace / ExoUI":"Connecting to local core",12,false,true);
        surface.line({x,82},{w-20,82},theme.border);
        const float top=96, bottom=h-49, height=std::max(1.f,bottom-top);
        const bool enabled=loaded&&!action.valid();
        if(!failure.empty()) {
            label({x,top,cw,height},failure,14,false,false,true);
        } else if(page==0) {
            float lw=std::min(240.f,cw*.32f), dx=x+lw+16, dw=std::max(1.f,cw-lw-16);
            label({x,top,lw,25},"Messages ("+std::to_string(state.messages.size())+")",14,true);
            auto r=surface.beginScroll("mail-list",{x,top+32,lw,std::max(1.f,height-32)},std::max(1.f,48.f*static_cast<float>(state.messages.size())));
            float yy=r.y;
            for(auto it=state.messages.rbegin();it!=state.messages.rend();++it) {
                ButtonOptions o;o.selected=message() && message()->id==it->id;o.style=ButtonStyle::Context;o.secondary=it->status;
                auto id=it->id;surface.button("msg/"+id,{r.x,yy,r.w,44},compact(it->text),[this,id]{selected=id;},o);yy+=48;
            }
            surface.endScroll();
            const auto* msg=message();
            const float composeY=std::max(top+120,bottom-144);
            if(msg) {
                auto id=msg->id;
                label({dx,top,dw,24},"Message / "+msg->status,14,true);
                float textH=std::max(36.f,(composeY-top-88)*.45f);
                auto r1=surface.beginScroll("body/"+id,{dx,top+28,dw,textH},std::max(textH,18.f*static_cast<float>(1+msg->text.size()/40+std::count(msg->text.begin(),msg->text.end(),'\n'))));
                label({r1.x,r1.y,r1.w,4096},msg->text,14,false,false,true);surface.endScroll();
                float replyY=top+textH+32;
                label({dx,replyY,dw,22},"Reply",13,true);
                float replyH=std::max(1.f,composeY-replyY-64);
                auto answer=msg->reply.empty()?std::string("No reply yet"):msg->reply;
                auto r2=surface.beginScroll("reply/"+id,{dx,replyY+24,dw,replyH},std::max(replyH,18.f*static_cast<float>(1+answer.size()/40+std::count(answer.begin(),answer.end(),'\n'))));
                label({r2.x,r2.y,r2.w,8192},answer,13,false,false,true);surface.endScroll();
                if(msg->status=="pending") btn("ask",{dx,composeY-35,dw,28},"Request Codex reply (one call)",[this,id]{enqueue("codex",id);},enabled&&!state.model.empty(),false,Icon::Send);
                else if(msg->kind=="task") btn("qualify",{dx,composeY-35,dw,28},"Qualify proposal (local)",[this,id]{enqueue("qualify",id);},enabled,false,Icon::Check);
            } else label({dx,top,dw,44},"Write a message to your local mailbox.",15,false,true,true);
            label({dx,composeY,dw,24},"New message",13,true);
            field("composer",{dx,composeY+26,dw,72},composer,"Write a message...",true);
            btn("send",{dx,composeY+104,dw,34},"Send to ExoDisk",[this]{if(submit(L"disk-native-message",composer))composer.clear();},enabled&&!composer.empty(),true,Icon::Send);
        } else if(page==1) {
            surface.card({x,top,cw,128},true,8);
            label({x+16,top+14,cw-32,24},"Codex provider",17,true);
            label({x+16,top+46,cw-32,24},state.model.empty()?"No model configured":state.model,14);
            label({x+16,top+78,cw-32,38},"Calls are explicit from Home. Authentication stays in the authorized Codex CLI.",13,false,true,true);
            btn("settings",{x,top+148,std::min(210.f,cw),36},"Provider settings",[this]{page=4;},true,false,Icon::Settings);
        } else if(page==2) {
            label({x,top,cw,26},"Qualified abilities ("+std::to_string(state.abilities.size())+")",16,true);
            auto r=surface.beginScroll("abilities",{x,top+36,cw,std::max(1.f,height-36)},std::max(1.f,78.f*static_cast<float>(state.abilities.size())));
            float yy=r.y;
            for(const auto& a:state.abilities) {
                surface.card({r.x,yy,r.w,72},true,6);
                label({r.x+12,yy+8,r.w-24,22},a.ops,15,true);
                label({r.x+12,yy+32,r.w-24,19},a.id+" / "+a.origin,12,false,true);
                yy+=78;
            }
            surface.endScroll();
        } else if(page==3) {
            btn("ping",{x,top,100,34},"Ping",[this]{enqueue("ping");},enabled,false,Icon::Activity);
            btn("demo",{x+112,top,std::min(200.f,cw-112),34},"Train local demo",[this]{enqueue("demo");},enabled,true,Icon::Cpu);
            label({x,top+46,cw,22},"Training specification (bounded DSL, no provider call)",13,true);
            field("spec",{x,top+70,cw,100},spec,"op / train / holdout / budget (TSV)",true,65536);
            btn("prepare",{x,top+180,cw,34},"Prepare specification",[this]{if(submit(L"disk-native-command",exodex::command("prepare",{},spec)))spec.clear();},enabled&&!spec.empty(),false,Icon::File);
            label({x,top+226,cw,24},"Command journal ("+std::to_string(state.commands.size())+")",15,true);
            auto r=surface.beginScroll("journal",{x,top+258,cw,std::max(1.f,height-258)},std::max(1.f,84.f*static_cast<float>(state.commands.size())));
            float yy=r.y;
            for(auto it=state.commands.rbegin();it!=state.commands.rend();++it) {
                surface.card({r.x,yy,r.w,78},true,6);
                label({r.x+12,yy+8,r.w-24,22},it->kind+" / "+it->status,14,true);
                label({r.x+12,yy+32,r.w-24,42},compact(it->detail),12,false,true,true);yy+=84;
            }
            surface.endScroll();
        } else {
            label({x,top,cw,24},"ExoDisk directory",16,true);
            label({x,top+32,cw,54},state.root,13,false,true,true);
            label({x,top+100,cw,24},"Authorized Codex model",15,true);
            field("model",{x,top+132,cw,36},model,"Model ID from your authorized CLI",false,64);
            btn("save",{x,top+180,std::min(220.f,cw),36},"Save model",[this]{submit(L"disk-native-provider",model);},enabled&&!model.empty(),true,Icon::Save);
            label({x,top+236,cw,44},"Native ExoUI • Rust core • local IPC (no HTTP server)",13,false,true,true);
        }
        surface.rect({rail,h-36,w-rail,36},theme.chrome);
        label({x,h-29,cw,22},status,12,false,true);
        surface.end();
    }
    void paint() {
        RECT r{};GetClientRect(hwnd,&r);auto dpi=static_cast<float>(GetDpiForWindow(hwnd));
        if(r.right<=0||r.bottom<=0)return;
        compose(r.right*96.f/dpi,r.bottom*96.f/dpi);
        host.synchronizeInput(surface);
        std::string error;if(!host.render(surface.render(),&error)) status="ExoUI render: "+error;
    }
    void resize() {
        if(!attached)return;
        RECT r{};GetClientRect(hwnd,&r);
        std::string error; if(!host.resize(r.right,r.bottom,static_cast<float>(GetDpiForWindow(hwnd)),&error))status=error;
        InvalidateRect(hwnd,nullptr,FALSE);
    }
};
LRESULT CALLBACK WindowProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    auto* app=reinterpret_cast<App*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE){app=static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);app->hwnd=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));}
    if(!app)return DefWindowProcW(hwnd,msg,wp,lp);
    try {
        switch(msg) {
        case WM_GETMINMAXINFO: {auto* m=reinterpret_cast<MINMAXINFO*>(lp);m->ptMinTrackSize={880,680};return 0;}
        case WM_SIZE:app->resize();return 0;
        case WM_DPICHANGED: {auto* r=reinterpret_cast<RECT*>(lp);SetWindowPos(hwnd,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);app->resize();return 0;}
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{PAINTSTRUCT p;BeginPaint(hwnd,&p);EndPaint(hwnd,&p);if(app->attached)app->paint();return 0;}
        case WM_TIMER:if(app->refresh() || app->surface.tick(.05f) || app->host.pollGamepad(app->surface,.05f)) InvalidateRect(hwnd,nullptr,FALSE);return 0;
        case WM_DESTROY:KillTimer(hwnd,1);app->host.detach();app->attached=false;PostQuitMessage(0);return 0;
        default:break;
        }
        LRESULT result=0;
        if(app->attached && app->host.handleMessage(msg,wp,lp,app->surface,result)){InvalidateRect(hwnd,nullptr,FALSE);return result;}
    } catch(const std::exception& e) {app->status=e.what();}
    return DefWindowProcW(hwnd,msg,wp,lp);
}
fs::path module() {
    std::wstring path(32768,L'\0');DWORD n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!n || n>=path.size())throw std::runtime_error("Unable to locate executable");path.resize(n);return path;
}
fs::path defaultRoot() {
    std::wstring home(32768,L'\0');DWORD n=GetEnvironmentVariableW(L"USERPROFILE",home.data(),static_cast<DWORD>(home.size()));
    if(!n||n>=home.size())throw std::runtime_error("USERPROFILE unavailable");home.resize(n);
    return fs::path(home)/L"Exodex"/L"Exodex.exodisk";
}
int smoke(App& app) {
    app.core.run(L"disk-native-message","Native IPC smoke");
    app.core.run(L"disk-native-command",exodex::command("demo"));
    app.core.run(L"disk-pump");
    app.state=app.core.read();app.loaded=true;
    if(app.state.messages.size()!=1||app.state.abilities.size()!=2||app.state.commands.empty()||app.state.commands.back().status!="ok")return 12;
    // Actual ExoUI composition on all five screens; no synthetic replacement renderer.
    for(int i=0;i<5;++i){app.page=i;app.compose(1200,800);if(app.surface.render().ops.empty())return 13;}
    return 0;
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
        if(!argv)throw std::runtime_error("CommandLineToArgvW failed");
        bool test=argc==3 && std::wstring_view(argv[1])==L"--smoke";
        bool custom=argc==3 && std::wstring_view(argv[1])==L"--disk";
        fs::path root=(test||custom)?fs::path(argv[2]):defaultRoot();
        LocalFree(argv);
        if(argc!=1&&!test&&!custom)throw std::runtime_error("Use Exodex.exe [--disk DIRECTORY]");
        App app({module().parent_path()/L"Exodex-core.exe",fs::absolute(root)});
        if(test)return smoke(app);
        WNDCLASSW wc{};wc.lpfnWndProc=WindowProc;wc.hInstance=instance;wc.lpszClassName=L"ExodexNativeR014";
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);check(RegisterClassW(&wc)!=0,"register window");
        HWND window=CreateWindowExW(0,wc.lpszClassName,L"Exodex",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,1280,860,nullptr,nullptr,instance,&app);
        if(!window)throw std::runtime_error("CreateWindowEx failed");
        std::string error;if(!app.host.attach(window,{},&error))throw std::runtime_error("ExoUI Win32 attach: "+error);
        app.attached=true;app.resize();app.refresh();SetTimer(window,1,50,nullptr);ShowWindow(window,show);UpdateWindow(window);
        MSG msg{}; // standard Win32 loop, all application pixels are produced by ExoUI
        while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}
        return static_cast<int>(msg.wParam);
    } catch(const std::exception& e) {
        MessageBoxW(nullptr,wide(e.what()).c_str(),L"Exodex startup",MB_ICONERROR);return 1;
    }
}
