#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <exoui/widgets.hpp>
#include <exoui/shell.hpp>
#include <exoui/win32_host.hpp>
#include "protocol.hpp"
#include "modules.hpp"
#include "workers.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <future>
#include <fstream>
#include <cmath>
#include <sstream>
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
        const auto selectedExe=exodex::worker_executable(exe,verb);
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
        auto args=quote(selectedExe.native())+L" "+quote(verb)+L" "+quote(root.native());
        check(CreateProcessW(selectedExe.c_str(),args.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,selectedExe.parent_path().c_str(),&si,&pi),"start Exodex-core.exe");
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
    exodex::Modules modules() const { return exodex::parse_modules(run(L"disk-module-status")); }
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
    ShellLayout layout{};
    std::array<Rect,5> chromeControls{};
    exodex::Snapshot state;
    exodex::ModuleRuntime modules;
    int page=0;
    std::string selected, composer, filter, model, spec, moduleDraft, status="Opening ExoDisk...", failure, pluginFailure, sentDraft;
    bool loaded=false, attached=false, chrome=false, context=true, newChat=false, daylight=false, composingMessage=false;
    std::future<exodex::Snapshot> reading;
    std::future<exodex::Modules> loadingModules;
    std::future<std::string> action,pumping;
    std::chrono::steady_clock::time_point nextRead{},nextPump{},nextModule{};
    explicit App(Core c):core(std::move(c)) {}
    static constexpr std::array<std::string_view,5> names={"Home","Agents","Projects","Automations","Settings"};
    static constexpr std::array<Icon,5> icons={Icon::Home,Icon::Users,Icon::Folder,Icon::Activity,Icon::Settings};
    bool refresh() {
        bool changed=false; auto now=std::chrono::steady_clock::now();
        if(ready(reading)) {
            try {
                auto fresh=reading.get();
                if(!loaded){model=fresh.model;if(status=="Opening ExoDisk...")status="ExoDisk connected";}
                state=std::move(fresh);loaded=true;failure.clear();
            }catch(const std::exception& e){failure=e.what();loaded=false;}
            changed=true;
        }
        if(ready(loadingModules)) {
            try { changed=modules.apply(loadingModules.get())||changed; pluginFailure.clear(); }
            catch(const std::exception& e){pluginFailure=e.what();changed=true;}
        }
        if(ready(action)) {
            try {
                auto result=action.get();
                if(composingMessage) {
                    selected=result;while(!selected.empty()&&(selected.back()=='\r'||selected.back()=='\n'))selected.pop_back();
                    if(composer==sentDraft)composer.clear();
                    newChat=false;
                }
                status=result.empty()?"Saved":"Accepted: "+compact(result); nextRead={}; nextModule={};
            } catch(const std::exception& e){ status=e.what(); }
            composingMessage=false;changed=true;
        }
        if(ready(pumping)) {
            try { auto result=pumping.get(); if(result.find("processed=true")!=result.npos) nextRead={}; }
            catch(const std::exception& e){ status=e.what(); }
            changed=true;
        }
        if(!reading.valid()&&now>=nextRead){auto c=core;reading=job([c]{return c.read();});nextRead=now+2s;}
        // Separate local module discovery. No agent turn or core restart.
        if(!loadingModules.valid()&&now>=nextModule){auto c=core;loadingModules=job([c]{return c.modules();});nextModule=now+2s;}
        bool queued=std::any_of(state.commands.begin(),state.commands.end(),[](const auto& c){return c.status=="queued";});
        if(loaded&&queued&&!pumping.valid()&&now>=nextPump){auto c=core;pumping=job([c]{return c.run(L"disk-pump");});nextPump=now+2s;}
        return changed;
    }
    bool submit(std::wstring verb,std::string input) {
        if(!loaded||action.valid())return false;
        auto c=core;action=job([c,verb=std::move(verb),input=std::move(input)]{return c.run(verb,input);});
        status="Submitting local request";return true;
    }
    bool enabled()const{return loaded&&!action.valid();}
    bool permits(std::string_view cap)const{return modules.loaded&&modules.view(page).permits(cap);}
    void enqueue(std::string verb,std::string id={},std::string body={}) {
        const std::string capability=verb=="codex"?"ask":verb;
        if(permits(capability))submit(L"disk-native-command",exodex::command(verb,id,body));
    }
    void send() {
        if(permits("send")&&!composer.empty()&&submit(L"disk-native-message",composer)){
            composingMessage=true;sentDraft=composer;
        }
    }
    const exodex::Message* message() const {
        if(newChat)return nullptr;
        for(const auto& m:state.messages)if(m.id==selected)return &m;
        return state.messages.empty()?nullptr:&state.messages.back();
    }
    void setPage(int i) {page=i;context=true;}
    void setView(int i,std::string id){page=i;modules.select(i,id);if(layout.contextOverlay)context=false;}
    void label(Rect r,std::string_view t,float size=13,bool strong=false,bool muted=false,bool wrap=false) {
        auto st=theme.typography(size,strong?600:400);if(muted)st.color=theme.muted;
        st.wrap=wrap;st.ellipsis=!wrap;surface.text(r,t,st);
    }
    void rule(float x,float y,float w){surface.line({x,y},{x+w,y},theme.border);}
    void btn(std::string_view id,Rect r,std::string_view name,std::function<void()> call,bool active=true,bool primary=false,Icon icon=Icon::None) {
        if(r.w<=0||r.h<=0)return;
        ButtonOptions o;o.enabled=active;o.style=primary?ButtonStyle::Primary:ButtonStyle::Normal;o.icon=icon;
        surface.button(id,r,name,std::move(call),o);
    }
    void iconBtn(std::string_view id,Rect r,std::string_view accessible,Icon icon,std::function<void()> cb) {
        ButtonOptions o;o.style=ButtonStyle::Icon;o.icon=icon;o.iconSize=16;o.accessibleName=accessible;
        surface.button(id,r,"",std::move(cb),o);
    }
    void field(std::string_view id,Rect r,std::string& value,std::string placeholder,bool multi=false,std::size_t max=4096,bool readonly=false) {
        InputOptions o;o.placeholder=std::move(placeholder);o.multiline=multi;o.maxLength=max;o.readOnly=readonly;
        auto p=&value;surface.input(id,r,value,[p](std::string s){*p=std::move(s);},o);
    }
    void contextRow(std::string_view id,Rect r,std::string_view name,Icon icon,bool selected,std::function<void()> cb,std::string secondary={}) {
        ButtonOptions o;o.style=ButtonStyle::Context;o.icon=icon;o.selected=selected;o.secondary=std::move(secondary);
        surface.button(id,r,name,std::move(cb),o);
    }
    static Icon viewIcon(std::string_view k){
        if(k=="chat")return Icon::Mail;if(k=="provider")return Icon::Cpu;if(k=="abilities")return Icon::Layers;
        if(k=="storage")return Icon::Storage;if(k=="journal")return Icon::Clock;if(k=="queue")return Icon::Activity;
        if(k=="training")return Icon::Terminal;if(k=="modules")return Icon::Box;if(k=="appearance")return Icon::Sun;
        if(k=="diagnostics")return Icon::Info;return Icon::Circle;
    }
    void topBar() {
        auto w=layout.width;surface.rect(layout.top,theme.chrome);
        surface.icon(Icon::Layers,{20,12,24,24},theme.accent);
        label({54,13,116,25},"Exodex",18,true);
        surface.line({178,14},{178,34},theme.border);
        label({194,16,std::max(1.f,w-530),20},"Local workspace",13,false,true);
        const float start=w-5*40.f-6;
        for(int i=0;i<5;++i)chromeControls[i]={start+i*40.f,6,36,36};
        if(w>850){
            auto chip=std::string(loaded?(state.worker=="locked"?"Worker busy":"ExoDisk connected"):"Connecting");
            surface.badge({start-172,13,162,22},chip,loaded?Tone::Success:Tone::Neutral);
        }
        iconBtn("toggle-context",chromeControls[0],"Toggle context",context?Icon::PanelClose:Icon::PanelOpen,[this]{context=!context;});
        iconBtn("toggle-theme",chromeControls[1],"Toggle theme",daylight?Icon::Moon:Icon::Sun,[this]{toggleTheme();});
        iconBtn("minimize",chromeControls[2],"Minimize",Icon::Minimize,[this]{if(hwnd)ShowWindow(hwnd,SW_MINIMIZE);});
        iconBtn("maximize",chromeControls[3],"Maximize or restore",Icon::Maximize,[this]{if(hwnd)ShowWindow(hwnd,IsZoomed(hwnd)?SW_RESTORE:SW_MAXIMIZE);});
        iconBtn("close",chromeControls[4],"Close",Icon::Close,[this]{if(hwnd)PostMessageW(hwnd,WM_CLOSE,0,0);});
        rule(0,layout.top.bottom(),w);
    }
    void toggleTheme(){daylight=!daylight;theme=exoui::theme(daylight?Appearance::Daylight:Appearance::Obsidian);}
    void sectionContext() {
        if(!context||!modules.loaded||layout.context.empty())return;
        const auto& mod=modules.modules[page];auto c=layout.context;
        surface.rect(c,theme.surface);
        surface.line({c.right(),c.y},{c.right(),c.bottom()},theme.border);
        label({c.x+18,c.y+18,c.w-36,26},names[page],17,true);
        const float y=c.y+55;
        const float viewsHeight=std::min(static_cast<float>(mod.views.size())*35.f,std::max(40.f,c.h*.52f));
        auto vr=surface.beginScroll("views/"+mod.id,{c.x+10,y,c.w-20,viewsHeight},static_cast<float>(mod.views.size())*35.f);
        float yy=vr.y;
        for(auto& v:mod.views) {
            const bool planned=v.kind=="planned";auto id=v.id;auto labelText=v.label;
            if(planned)labelText+="  ·";
            contextRow("view/"+mod.id+"/"+id,{vr.x,yy,vr.w,33},labelText,viewIcon(v.kind),modules.selections[page]==id,[this,id]{setView(page,id);});
            yy+=35;
        }
        surface.endScroll();
        if(page==0&&modules.view(0).kind=="chat"){
            float top=y+viewsHeight+15; rule(c.x+15,top,c.w-30);top+=14;
            label({c.x+18,top,c.w-90,25},"Conversations",13,true);
            if(permits("send"))iconBtn("new-chat",{c.right()-48,top-4,32,30},"New message",Icon::Plus,[this]{newChat=true;selected.clear();});
            top+=31;
            field("search-conversations",{c.x+16,top,c.w-32,34},filter,"Search conversations");top+=43;
            std::vector<const exodex::Message*> visible;
            for(auto it=state.messages.rbegin();it!=state.messages.rend();++it)if(filter.empty()||it->text.find(filter)!=std::string::npos)visible.push_back(&*it);
            const float available=std::max(1.f,c.bottom()-top-12);
            auto lr=surface.beginScroll("messages",{c.x+10,top,c.w-20,available},std::max(available,52.f*static_cast<float>(visible.size())));
            float rowY=lr.y;
            for(const auto* m:visible){
                auto id=m->id;
                bool active=message()&&message()->id==id;
                contextRow("msg/"+id,{lr.x,rowY,lr.w,50},compact(m->text),Icon::Mail,active,[this,id]{selected=id;newChat=false;if(layout.contextOverlay)context=false;},m->status);
                rowY+=52;
            }
            if(visible.empty())label({lr.x+8,lr.y+8,lr.w-16,42},"No matching conversations",12,false,true,true);
            surface.endScroll();
        }
    }
    float wrapped(std::string_view s,float width,float size=14)const {
        // Deliberately conservative Unicode-scalar estimate; vertical scrolling
        // rather than fixed half-window text panels. No byte-count clipping.
        const int cols=std::max(10,static_cast<int>(width/(size*.67f)));
        int rows=1,col=0;
        for(unsigned char ch:s){
            if(ch=='\n'){++rows;col=0;continue;}
            if((ch&0xc0)==0x80)continue;
            if(++col>cols){++rows;col=1;}
        }
        return std::max(23.f,rows*(size*1.55f)+8);
    }
    void header(Rect r,std::string_view title,std::string_view subtitle={}) {
        label({r.x,r.y,r.w,36},title,24,true);
        if(!subtitle.empty())label({r.x,r.y+37,r.w,23},subtitle,12,false,true);
    }
    void chat(Rect r) {
        const auto* m=message();
        header(r,m?"Conversation":"New conversation",m?m->status+"  ·  Local ExoDisk":"Your messages stay in ExoDisk.");
        float maxw=std::min(780.f,r.w),x=r.x+(r.w-maxw)*.5f,top=r.y+67;
        const bool canSend=permits("send");
        const float composerHeight=canSend?128.f:12.f;
        float composeY=r.bottom()-composerHeight;
        float textWidth=std::max(20.f,maxw-34);
        std::string answer=m?(m->reply.empty()?"Awaiting a reply.":m->reply):"";
        float a=m?wrapped(m->text,textWidth):0,b=m?wrapped(answer,textWidth):0;
        float content=m?std::max(210.f,a+b+168):std::max(160.f,composeY-top);
        auto sr=surface.beginScroll("chat/"+(m?m->id:std::string("new")),{x,top,maxw,std::max(1.f,composeY-top-14)},content);
        if(m){
            float yy=sr.y;
            surface.card({sr.x,yy,sr.w,a+49},true,7);
            surface.icon(Icon::User,{sr.x+14,yy+13,16,16},theme.accent);
            label({sr.x+38,yy+11,sr.w-50,23},"You",13,true);
            label({sr.x+16,yy+37,sr.w-32,a},m->text,14,false,false,true);
            yy+=a+67;
            surface.icon(Icon::Cpu,{sr.x+14,yy+1,18,18},theme.accent);
            label({sr.x+40,yy,sr.w-52,25},"Codex / Agent reply",13,true);
            label({sr.x+16,yy+30,sr.w-32,b},answer,14,false,m->reply.empty(),true);
            yy+=b+45;
            auto id=m->id;
            if(m->status=="pending"&&permits("ask"))
                btn("ask/"+id,{sr.x+16,yy,std::min(245.f,sr.w-32),34},"Request Codex reply (one call)",[this,id]{enqueue("codex",id);},enabled()&&!state.model.empty(),false,Icon::Play);
            else if(m->kind=="task"&&m->status=="answered"&&permits("qualify"))
                btn("qualify/"+id,{sr.x+16,yy,std::min(245.f,sr.w-32),34},"Qualify proposal",[this,id]{enqueue("qualify",id);},enabled(),true,Icon::Check);
        }else{
            label({sr.x+8,sr.y+26,sr.w-16,36},"What are we working on?",21,true);
            label({sr.x+8,sr.y+70,sr.w-16,52},"Write a message, select an existing conversation, or prepare a training task.",13,false,true,true);
        }
        surface.endScroll();
        if(canSend){
            surface.card({x,composeY,maxw,120},true,8);
            field("composer",{x+10,composeY+10,maxw-20,62},composer,"Describe a task…",true);
            label({x+12,composeY+88,std::max(1.f,maxw-174),22},state.model.empty()?"No provider configured":state.model,12,false,true);
            btn("send",{x+maxw-144,composeY+80,132,32},"Send",[this]{send();},enabled()&&!composer.empty(),true,Icon::Send);
        }
    }
    void listCommands(Rect r,bool active) {
        std::vector<const exodex::Command*> items;
        for(auto it=state.commands.rbegin();it!=state.commands.rend();++it)
            if(!active||it->status=="queued"||it->status=="claimed")items.push_back(&*it);
        header(r,active?"Active queue":"Execution history",std::to_string(items.size())+" command records");
        auto top=r.y+68;
        if(permits("ping")){btn("ping",{r.x,top,118,34},"Test worker",[this]{enqueue("ping");},enabled(),false,Icon::Activity);top+=48;}
        auto area=surface.beginScroll("commands/"+std::string(active?"active":"history"),{r.x,top,r.w,std::max(1.f,r.bottom()-top)},std::max(1.f,72.f*static_cast<float>(items.size())));
        float y=area.y;
        for(auto* c:items){
            surface.icon(Icon::Terminal,{area.x+5,y+15,22,22},theme.muted);
            label({area.x+40,y+9,area.w-156,24},c->kind,14,true);
            label({area.x+40,y+35,area.w-50,25},compact(c->detail.empty()?c->id:c->detail),12,false,true);
            surface.badge({area.right()-105,y+8,94,23},c->status,c->status=="ok"?Tone::Success:c->status=="error"?Tone::Danger:Tone::Neutral);
            rule(area.x,y+67,area.w);y+=72;
        }
        if(items.empty())label({area.x,area.y+10,area.w,30},active?"No pending work":"No command history",14,false,true);
        surface.endScroll();
    }
    void abilities(Rect r) {
        header(r,"Qualified abilities",std::to_string(state.abilities.size())+" reusable operations");
        auto area=surface.beginScroll("abilities",{r.x,r.y+68,r.w,std::max(1.f,r.h-68)},std::max(1.f,72.f*static_cast<float>(state.abilities.size())));
        float y=area.y;
        for(const auto& a:state.abilities){
            surface.icon(Icon::Layers,{area.x+5,y+18,24,24},theme.accent);
            label({area.x+42,y+9,area.w-60,24},a.ops,15,true);
            label({area.x+42,y+35,area.w-52,23},a.id+" · "+a.origin,12,false,true);
            rule(area.x,y+67,area.w);y+=72;
        }
        if(state.abilities.empty())label({area.x,area.y+10,area.w,30},"No qualified abilities yet",14,false,true);
        surface.endScroll();
    }
    void provider(Rect r){
        header(r,"Agent provider","Authorized Codex CLI · explicit requests only");
        surface.card({r.x,r.y+72,r.w,110},true,6);
        surface.icon(Icon::Cpu,{r.x+18,r.y+91,32,32},theme.accent);
        label({r.x+68,r.y+88,r.w-90,25},state.model.empty()?"Not configured":state.model,17,true);
        label({r.x+68,r.y+119,r.w-90,42},"Configured model ID; sign-in stays in the official CLI. Live connection has not been verified.",12,false,true,true);
        if(permits("save-model")){
            label({r.x,r.y+214,r.w,26},"Model ID",14,true);
            field("model",{r.x,r.y+244,r.w,38},model,"Authorized model ID",false,64);
            btn("save-model",{r.x,r.y+294,168,36},"Save model",[this]{if(permits("save-model"))submit(L"disk-native-provider",model);},enabled()&&!model.empty(),true,Icon::Save);
        }
    }
    void training(Rect r){
        header(r,"Local training","Bounded deterministic DSL · independent holdout qualification");
        float y=r.y+70;
        if(permits("demo")){
            btn("demo",{r.x,y,std::min(220.f,r.w),36},"Run training demo",[this]{enqueue("demo");},enabled(),true,Icon::Play);y+=54;
        }
        if(permits("prepare")){
            label({r.x,y,r.w,25},"Specification",14,true);y+=33;
            field("training-spec",{r.x,y,r.w,std::max(64.f,r.bottom()-y-55)},spec,"op\tlower\ntrain\tALPHA\talpha\nholdout\tBETA\tbeta\nbudget\t20",true,65536);
            btn("prepare",{r.x,r.bottom()-42,std::min(235.f,r.w),36},"Prepare for agent review",[this]{if(permits("prepare"))submit(L"disk-native-command",exodex::command("prepare",{},spec));},enabled()&&!spec.empty(),true,Icon::File);
        }
    }
    void storage(Rect r){
        header(r,"ExoDisk workspace","Directory-backed persistent storage");
        label({r.x,r.y+72,r.w,24},"Location",14,true);
        label({r.x,r.y+103,r.w,52},state.root,13,false,false,true);
        std::array<std::pair<std::string,std::size_t>,3> values={{{"Messages",state.messages.size()},{"Commands",state.commands.size()},{"Abilities",state.abilities.size()}}};
        float x=r.x,w=r.w/3;
        for(auto& [name,n]:values){label({x,r.y+180,w-10,22},name,13,false,true);label({x,r.y+208,w-10,52},std::to_string(n),30,true);x+=w;}
    }
    void pluginView(Rect r){
        header(r,"Plugins","Independent module revisions · retained window and workspace");
        float y=r.y+64;
        for(std::size_t i=0;i<5;++i){
            const auto& m=modules.modules[i];surface.icon(icons[i],{r.x+5,y+8,20,20},theme.accent);
            label({r.x+37,y+4,r.w-200,23},names[i],14,true);
            label({r.x+37,y+26,r.w-200,19},std::to_string(m.views.size())+" views · "+std::to_string(modules.reloads[i])+" loads this session",11,false,true);
            surface.badge({r.right()-112,y+13,104,22},"Revision "+std::to_string(m.revision),Tone::Accent);
            rule(r.x,y+50,r.w);y+=53;
        }
        if(!pluginFailure.empty()){label({r.x,y,r.w,34},pluginFailure,12,false,false,true);y+=36;}
        if(permits("install-module")&&r.bottom()-y>125){
            label({r.x,y+7,r.w,24},"Install validated module manifest",14,true);y+=36;
            field("module-manifest",{r.x,y,r.w,std::max(54.f,r.bottom()-y-46)},moduleDraft,"EXODEX-MODULE-1",true,16384);
            btn("install-module",{r.x,r.bottom()-37,200,34},"Install / hot reload",[this]{if(permits("install-module"))submit(L"disk-module-install",moduleDraft);},enabled()&&!moduleDraft.empty(),true,Icon::Refresh);
        }
    }
    void diagnostics(Rect r){
        header(r,"Diagnostics","Observed local runtime");
        label({r.x,r.y+74,r.w,23},"ExoDisk: "+std::string(loaded?"Connected":"Unavailable"),15,true);
        label({r.x,r.y+109,r.w,23},"Worker: "+state.worker);
        label({r.x,r.y+144,r.w,23},"Module protocol: EXODEX-MODULES-1");
        auto d=host.diagnostics();label({r.x,r.y+179,r.w,40},d.renderer,13,false,true,true);
        label({r.x,r.y+224,r.w,48},pluginFailure.empty()?"Module checks: "+std::string(modules.loaded?"Ready":"Loading"):pluginFailure,13,false,true,true);
    }
    void workspace() {
        auto r=layout.workspace;
        surface.rect(r,theme.base);
        const auto root=std::string(names[page]);
        label({r.x+22,r.y+10,r.w-44,22},root+(modules.loaded?"   /   "+modules.view(page).label:""),12,false,true);
        rule(r.x,r.y+32,r.w);
        r={r.x+25,r.y+51,std::max(1.f,r.w-50),std::max(1.f,r.h-69)};
        surface.pushClip(r);
        if(!failure.empty()){header(r,"ExoDisk unavailable");label({r.x,r.y+60,r.w,150},failure,14,false,true,true);}
        else if(!modules.loaded){header(r,"Loading workspace",pluginFailure.empty()?"Reading local module registry":pluginFailure);}
        else {
            const auto& v=modules.view(page);
            if(v.kind=="chat")chat(r);
            else if(v.kind=="journal")listCommands(r,false);
            else if(v.kind=="queue")listCommands(r,true);
            else if(v.kind=="abilities")abilities(r);
            else if(v.kind=="provider")provider(r);
            else if(v.kind=="storage")storage(r);
            else if(v.kind=="training")training(r);
            else if(v.kind=="modules")pluginView(r);
            else if(v.kind=="diagnostics")diagnostics(r);
            else if(v.kind=="appearance"){
                header(r,"Appearance","ExoUI theme");btn("appearance",{r.x,r.y+74,195,36},daylight?"Switch to dark":"Switch to light",[this]{if(permits("theme"))toggleTheme();},permits("theme"),false,daylight?Icon::Moon:Icon::Sun);
            }else{
                header(r,v.label);
                surface.icon(Icon::Info,{r.x,r.y+76,22,22},theme.muted);
                label({r.x+35,r.y+74,r.w-35,60},"This section is reserved for its backend module. No working backend is connected yet.",14,false,true,true);
            }
        }
        surface.popClip();
    }
    void compose(float w,float h) {
        layout=computeShellLayout(w,h,96.f,250.f,context);
        surface.begin(theme);surface.rect({0,0,w,h},theme.base);
        surface.rect(layout.rail,theme.chrome);surface.line({layout.rail.right(),layout.rail.y},{layout.rail.right(),layout.rail.bottom()},theme.border);
        for(std::size_t i=0;i<5;++i)surface.nav("nav/"+std::to_string(i),layout.navigation[i],names[i],icons[i],static_cast<int>(i)==page,[this,i]{setPage(static_cast<int>(i));});
        workspace();
        sectionContext();
        topBar();
        surface.rect(layout.status,theme.chrome);rule(0,layout.status.y,w);
        label({16,layout.status.y+7,std::max(1.f,w-220),20},status,11,false,true);
        label({w-200,layout.status.y+7,190,20},"R015   ·   Native ExoUI",11,false,true);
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
        RECT r{};GetClientRect(hwnd,&r);std::string error;
        if(!host.resize(r.right,r.bottom,static_cast<float>(GetDpiForWindow(hwnd)),&error))status=error;
        InvalidateRect(hwnd,nullptr,FALSE);
    }
};
LRESULT CALLBACK WindowProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    auto* app=reinterpret_cast<App*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_NCCREATE){app=static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);app->hwnd=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));}
    if(!app)return DefWindowProcW(hwnd,msg,wp,lp);
    try {
        LRESULT chromeResult=0;
        if(app->chrome&&handleClientChromeMessage(hwnd,msg,wp,lp,48.f,app->chromeControls,false,chromeResult))return chromeResult;
        switch(msg) {
        case WM_GETMINMAXINFO:{
            auto* m=reinterpret_cast<MINMAXINFO*>(lp);
            const auto dpi=GetDpiForWindow(hwnd);
            m->ptMinTrackSize={MulDiv(900,dpi?dpi:96,96),MulDiv(680,dpi?dpi:96,96)};return 0;
        }
        case WM_SIZE:app->resize();return 0;
        case WM_DPICHANGED:{auto* r=reinterpret_cast<RECT*>(lp);SetWindowPos(hwnd,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);app->resize();return 0;}
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:{PAINTSTRUCT p;BeginPaint(hwnd,&p);EndPaint(hwnd,&p);if(app->attached)app->paint();return 0;}
        case WM_TIMER:{const bool a=app->refresh(),b=app->surface.tick(.05f),c=app->host.pollGamepad(app->surface,.05f);if(a||b||c)InvalidateRect(hwnd,nullptr,FALSE);return 0;}
        case WM_DESTROY:KillTimer(hwnd,1);app->host.detach();app->attached=false;PostQuitMessage(0);return 0;
        default:break;
        }
        LRESULT result=0;
        if(app->attached&&app->host.handleMessage(msg,wp,lp,app->surface,result)){InvalidateRect(hwnd,nullptr,FALSE);return result;}
    }catch(const std::exception& e){app->status=e.what();}
    return DefWindowProcW(hwnd,msg,wp,lp);
}
fs::path module() {
    std::wstring path(32768,L'\0');DWORD n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!n||n>=path.size())throw std::runtime_error("Unable to locate executable");path.resize(n);return path;
}
fs::path defaultRoot() {
    std::wstring home(32768,L'\0');DWORD n=GetEnvironmentVariableW(L"USERPROFILE",home.data(),static_cast<DWORD>(home.size()));
    if(!n||n>=home.size())throw std::runtime_error("USERPROFILE unavailable");home.resize(n);
    return fs::path(home)/L"Exodex"/L"Exodex.exodisk";
}
void createWindow(App& app,HINSTANCE instance) {
    WNDCLASSW wc{};wc.lpfnWndProc=WindowProc;wc.hInstance=instance;wc.lpszClassName=L"ExodexNativeR015";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);check(RegisterClassW(&wc)!=0,"register window");
    HWND window=CreateWindowExW(0,wc.lpszClassName,L"Exodex",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,1280,860,nullptr,nullptr,instance,&app);
    if(!window)throw std::runtime_error("CreateWindowEx failed");
    app.chrome=true;std::string error;
    if(!configureClientChrome(window,&error))throw std::runtime_error("ExoUI chrome: "+error);
    if(!app.host.attach(window,{},&error))throw std::runtime_error("ExoUI Win32 attach: "+error);
    app.attached=true;app.resize();
}
void require(bool good,const char* why){if(!good)throw std::runtime_error(why);}
bool within(Rect inner,Rect outer){constexpr float e=.2f;return inner.x>=outer.x-e&&inner.y>=outer.y-e&&inner.right()<=outer.right()+e&&inner.bottom()<=outer.bottom()+e;}
void geometrySmoke(App& app,float w,float h){
    app.context=true;
    for(std::size_t p=0;p<5;p++){
        app.page=static_cast<int>(p);app.compose(w,h);
        auto nodes=app.surface.accessibility();
        for(std::size_t i=0;i<5;++i){
            auto id="nav/"+std::to_string(i);auto r=app.layout.navigation[i];
            auto n=std::find_if(nodes.begin(),nodes.end(),[&](auto& x){return x.id==id;});
            require(n!=nodes.end()&&within(n->bounds,r),"navigation hit rectangle");
            // Verify the actual ExoUI text op as well as the hit target. The
            // R014 40-DIP navigation rows failed this containment criterion.
            bool textFound=false;
            for(const auto& op:app.surface.render().ops)
                if(op.kind==OpKind::Text&&op.text==App::names[i]&&op.rect.x<app.layout.rail.right()){
                    require(within(op.rect,r),"navigation text overflows its own row");textFound=true;
                }
            require(textFound,"navigation text missing");
            app.surface.pointer(PointerEvent::Down,r.x+r.w*.5f,r.y+r.h*.5f);
            app.surface.pointer(PointerEvent::Up,r.x+r.w*.5f,r.y+r.h*.5f);
            require(app.page==static_cast<int>(i),"root navigation input");
        }
    }
}
void smoke(App& app) {
    require(!fs::exists(app.core.root),"smoke requires a fresh disk");
    auto id=app.core.run(L"disk-native-message","Build the local agent workspace and verify the result.");
    while(!id.empty()&&(id.back()=='\r'||id.back()=='\n'))id.pop_back();
    app.core.run(L"disk-native-command",exodex::command("reply",id,"The Rust engine persisted the request. The native host can reload modules without ending this conversation."));
    app.core.run(L"disk-native-command",exodex::command("demo"));
    app.core.run(L"disk-pump");app.core.run(L"disk-pump");
    app.state=app.core.read();app.loaded=true;app.status="ExoDisk connected";app.modules.apply(app.core.modules());
    require(app.state.messages.size()==1&&app.state.abilities.size()==2&&app.state.commands.size()==2,"initial smoke state");
    require(app.state.commands[0].status=="ok"&&app.state.commands[1].status=="ok","smoke receipts");
    app.modules.select(1,"history");app.selected=id;app.composer="Unsent draft";
    const auto previous=app.modules.modules;
    app.core.run(L"disk-module-install","EXODEX-MODULE-1\nmodule\thome\nrevision\t2\nview\tchat\tChat workspace\tchat\tsend,ask\nview\tmemory\tMemory\tabilities\t");
    require(app.modules.apply(app.core.modules()),"module hot reload");
    require(app.modules.modules[0].revision==2&&app.modules.view(0).label=="Chat workspace","new module active");
    require(!app.modules.view(0).permits("qualify"),"new capability policy");
    require(app.modules.modules[1]==previous[1]&&app.modules.reloads[1]==1&&app.modules.selections[1]=="history","unrelated module preserved");
    require(app.selected==id&&app.composer=="Unsent draft","conversation and draft preserved");
    require(!app.modules.apply(app.core.modules()),"unchanged revision did not reload");
    const auto stage=app.core.root.parent_path()/(app.core.root.filename().native()+L"-worker-route-fixture");
    fs::create_directories(stage/L"workers");
    const auto fallback=stage/L"Exodex-core.exe";
    fs::copy_file(app.core.exe,fallback,fs::copy_options::overwrite_existing);
    const auto engine=stage/L"workers"/L"Exodex-core-modules-r000002.exe";
    fs::copy_file(app.core.exe,engine,fs::copy_options::overwrite_existing);
    Core routed{fallback,app.core.root};
    require(exodex::worker_executable(fallback,L"disk-module-status")==fallback,"initial worker generation");
    {std::ofstream selector(stage/L"workers"/L"modules.active");selector<<"000002\n";}
    require(exodex::worker_executable(fallback,L"disk-module-status")==engine,"module worker generation switched");
    require(exodex::worker_executable(fallback,L"disk-native-state")==fallback,"mailbox worker unchanged");
    require(routed.modules()==app.modules.modules,"real new worker protocol");
    require(routed.read().messages.size()==1,"unrelated worker still serves state");
    geometrySmoke(app,1363,936);geometrySmoke(app,1000,680);
    app.modules.select(1,"active");app.modules.select(2,"abilities");app.modules.select(3,"history");app.modules.select(4,"modules");
    app.page=0;app.compose(1280,860);
}
void visualSmoke(App& app,HINSTANCE instance) {
    createWindow(app,instance);ShowWindow(app.hwnd,SW_SHOWNOACTIVATE);UpdateWindow(app.hwnd);
    const auto dir=app.core.root.parent_path()/L"visual";fs::create_directories(dir);
    for(int p=0;p<5;++p){
        app.page=p;app.context=true;app.paint();
        auto d=app.host.diagnostics();require(d.ready&&d.lastFramePresented,"native frame was not presented");
        std::string error;if(!app.host.capture(dir/(std::to_string(p)+".png"),&error))throw std::runtime_error("native frame capture: "+error);
    }
    DestroyWindow(app.hwnd);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
    bool test=false,visual=false;fs::path root;
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);if(!argv)throw std::runtime_error("CommandLineToArgvW failed");
        test=argc==3&&std::wstring_view(argv[1])==L"--smoke";
        visual=argc==3&&std::wstring_view(argv[1])==L"--visual-smoke";
        bool custom=argc==3&&std::wstring_view(argv[1])==L"--disk";
        root=(test||custom||visual)?fs::path(argv[2]):defaultRoot();LocalFree(argv);
        if(argc!=1&&!test&&!custom&&!visual)throw std::runtime_error("Use Exodex.exe [--disk DIRECTORY]");
        App app({module().parent_path()/L"Exodex-core.exe",fs::absolute(root)});
        if(test||visual){smoke(app);if(visual)visualSmoke(app,instance);return 0;}
        createWindow(app,instance);app.refresh();SetTimer(app.hwnd,1,50,nullptr);ShowWindow(app.hwnd,show);UpdateWindow(app.hwnd);
        MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}return static_cast<int>(msg.wParam);
    }catch(const std::exception& e){
        if(test||visual){try{std::ofstream log(root.parent_path()/"native-smoke-error.txt");log<<e.what();}catch(...){}return 1;}
        MessageBoxW(nullptr,wide(e.what()).c_str(),L"Exodex startup",MB_ICONERROR);return 1;
    }
}
