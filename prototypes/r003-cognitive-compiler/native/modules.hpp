#pragma once
#include "protocol.hpp"
#include <array>
#include <algorithm>
#include <charconv>
#include <optional>
#include <map>

namespace exodex {
inline constexpr std::array<std::string_view,5> roots={"home","agents","projects","automations","settings"};
struct View {
    std::string id,label,kind,actions;
    bool permits(std::string_view action) const {
        auto a=split(actions,',');return std::find(a.begin(),a.end(),action)!=a.end();
    }
    bool operator==(const View&)const=default;
};
struct Module {
    std::string id;
    unsigned revision{};
    std::vector<View> views;
    bool operator==(const Module&)const=default;
};
using Modules=std::array<Module,5>;
inline std::size_t module_index(std::string_view id) {
    auto it=std::find(roots.begin(),roots.end(),id);
    if(it==roots.end())throw std::runtime_error("unknown module root");
    return static_cast<std::size_t>(it-roots.begin());
}
inline Modules parse_modules(std::string_view wire) {
    if(wire.size()>256*1024)throw std::runtime_error("module wire limit");
    auto rows=split(wire,'\n');
    if(rows.empty() || (rows[0]!="EXODEX-MODULES-1"&&rows[0]!="EXODEX-MODULES-1\r") || rows.size()>87)
        throw std::runtime_error("module wire schema");
    Modules m{};
    for(std::size_t i=1;i<rows.size();++i){
        auto line=rows[i];if(line.ends_with('\r'))line.remove_suffix(1);
        if(line.empty()&&i+1==rows.size())continue;
        auto f=split(line,'\t');
        if(f[0]=="module"&&f.size()==3) {
            auto id=unhex(f[1]);auto& dst=m[module_index(id)];
            if(dst.revision)throw std::runtime_error("duplicate module");
            auto rev=unhex(f[2]);unsigned number{};
            auto [end,err]=std::from_chars(rev.data(),rev.data()+rev.size(),number);
            if(err!=std::errc{}||end!=rev.data()+rev.size()||number==0||number>999999)
                throw std::runtime_error("module revision");
            dst.id=std::move(id);dst.revision=number;
        }else if(f[0]=="view"&&f.size()==6) {
            auto& dst=m[module_index(unhex(f[1]))];
            if(!dst.revision||dst.views.size()>=16)throw std::runtime_error("view limit");
            View v{unhex(f[2]),unhex(f[3]),unhex(f[4]),unhex(f[5])};
            if(v.id.empty()||v.label.empty()||std::any_of(dst.views.begin(),dst.views.end(),[&](const View& old){return old.id==v.id;}))
                throw std::runtime_error("invalid view");
            dst.views.push_back(std::move(v));
        }else throw std::runtime_error("unknown modules row");
    }
    for(const auto& mod:m)if(!mod.revision||mod.views.empty())throw std::runtime_error("incomplete module set");
    return m;
}
struct ModuleRuntime {
    Modules modules{};
    std::array<std::string,5> selections{};
    std::array<unsigned,5> reloads{};
    bool loaded{};
    // Apply only changed module generations. Other view selections, input
    // buffers, focus IDs, core state and the top-level host remain untouched.
    bool apply(Modules incoming) {
        // Preflight the whole snapshot before changing any live module.
        if(loaded)for(std::size_t i=0;i<5;++i){
            if(incoming[i].revision<modules[i].revision||
               (incoming[i].revision==modules[i].revision&&incoming[i]!=modules[i]))
                throw std::runtime_error("module rollback or same-version mutation rejected");
        }
        bool changed=false;
        for(std::size_t i=0;i<5;++i){
            if(!loaded||incoming[i].revision!=modules[i].revision){
                modules[i]=std::move(incoming[i]);
                if(std::none_of(modules[i].views.begin(),modules[i].views.end(),[&](const View& v){return v.id==selections[i];}))
                    selections[i]=modules[i].views.front().id;
                ++reloads[i];changed=true;
            }
        }
        loaded=true;return changed;
    }
    const View& view(std::size_t i)const {
        auto& vs=modules.at(i).views;
        auto it=std::find_if(vs.begin(),vs.end(),[&](const View& v){return v.id==selections[i];});
        if(it==vs.end())throw std::runtime_error("selected view unavailable");
        return *it;
    }
    void select(std::size_t i,std::string_view id) {
        auto& vs=modules.at(i).views;
        if(std::none_of(vs.begin(),vs.end(),[&](const View& v){return v.id==id;}))
            throw std::runtime_error("unknown view");
        selections[i]=id;
    }
};
}
