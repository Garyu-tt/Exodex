#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <stdexcept>
#include <cstddef>

namespace exodex {
constexpr std::size_t WireLimit = 32u * 1024 * 1024;
struct Message { std::string id, text, status, reply, kind; };
struct Command { std::string id, kind, status, detail; };
struct Ability { std::string id, ops, origin; };
struct Snapshot {
    std::string root, model, worker;
    std::vector<Message> messages;
    std::vector<Command> commands;
    std::vector<Ability> abilities;
};
inline unsigned nibble(char c) {
    if(c >= '0' && c <= '9') return c-'0';
    if(c >= 'a' && c <= 'f') return c-'a'+10;
    throw std::runtime_error("bad wire hex");
}
inline std::string unhex(std::string_view s) {
    if(s.size()%2) throw std::runtime_error("odd wire hex");
    std::string result; result.reserve(s.size()/2);
    for(std::size_t i=0;i<s.size();i+=2) result.push_back(static_cast<char>(nibble(s[i])*16+nibble(s[i+1])));
    return result;
}
inline std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> r;
    for(;;) {
        const auto i=s.find(sep); r.push_back(s.substr(0,i));
        if(i==s.npos) return r;
        s.remove_prefix(i+1);
    }
}
inline Snapshot parse(std::string_view wire) {
    if(wire.size()>WireLimit) throw std::runtime_error("wire limit");
    Snapshot s; bool disk=false;
    auto lines=split(wire,'\n');
    if(lines.empty() || (lines[0]!="EXODEX-NATIVE-1" && lines[0]!="EXODEX-NATIVE-1\r"))
        throw std::runtime_error("unsupported native protocol / incorrect core version");
    if(lines.size()>386) throw std::runtime_error("row limit");
    for(std::size_t i=1;i<lines.size();++i) {
        auto l=lines[i]; if(l.ends_with('\r')) l.remove_suffix(1);
        if(l.empty() && i+1==lines.size()) continue;
        auto a=split(l,'\t');
        const auto kind=a[0];
        if(kind=="disk" && a.size()==4 && !disk) {
            s.root=unhex(a[1]); s.model=unhex(a[2]); s.worker=unhex(a[3]); disk=true;
        } else if(kind=="message" && a.size()==6 && s.messages.size()<128) {
            s.messages.push_back({unhex(a[1]),unhex(a[2]),unhex(a[3]),unhex(a[4]),unhex(a[5])});
        } else if(kind=="command" && a.size()==5 && s.commands.size()<128) {
            s.commands.push_back({unhex(a[1]),unhex(a[2]),unhex(a[3]),unhex(a[4])});
        } else if(kind=="ability" && a.size()==4 && s.abilities.size()<128) {
            s.abilities.push_back({unhex(a[1]),unhex(a[2]),unhex(a[3])});
        } else throw std::runtime_error("invalid native wire row");
    }
    if(!disk) throw std::runtime_error("missing disk row");
    return s;
}
inline std::string command(std::string_view verb, std::string_view id={}, std::string_view body={}) {
    if(verb!="ping" && verb!="demo" && verb!="codex" && verb!="qualify" && verb!="reply" && verb!="prepare")
        throw std::runtime_error("unsupported UI command");
    if(id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")!=id.npos)
        throw std::runtime_error("invalid record ID");
    return "EXODEX-COMMAND-1\n"+std::string(verb)+(id.empty()?"":"\t"+std::string(id))+"\n\n"+std::string(body);
}
}
