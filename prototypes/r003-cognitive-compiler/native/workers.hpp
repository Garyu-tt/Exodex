#pragma once
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <stdexcept>

namespace exodex {
namespace fs=std::filesystem;
// The install-side selector is controlled by the local release installer, not
// ExoDisk, a model response, a module manifest or an incoming command. Every
// invocation resolves a new generation; already running children keep theirs.
inline std::string_view worker_role(std::wstring_view verb) {
    if(verb==L"disk-native-state"||verb==L"disk-native-message")return "mailbox";
    if(verb==L"disk-native-command"||verb==L"disk-pump")return "commands";
    if(verb==L"disk-native-provider")return "providers";
    if(verb==L"disk-module-status"||verb==L"disk-module-install")return "modules";
    throw std::runtime_error("unknown worker route");
}
inline fs::path worker_executable(const fs::path& fallback,std::wstring_view verb) {
    const std::string role(worker_role(verb));
    const auto directory=fallback.parent_path()/"workers";
    const auto selector=directory/(role+".active");
    if(!fs::exists(selector))return fallback;
    if(!fs::is_directory(fs::symlink_status(directory))||!fs::is_regular_file(fs::symlink_status(selector)))
        throw std::runtime_error("unsafe worker selector");
    std::ifstream in(selector,std::ios::binary);
    char buffer[65]{};in.read(buffer,sizeof(buffer));
    const auto n=in.gcount();
    if(n<=0||n>=static_cast<std::streamsize>(sizeof(buffer)))throw std::runtime_error("worker selector size");
    std::string generation(buffer,static_cast<std::size_t>(n));
    while(!generation.empty()&&(generation.back()=='\r'||generation.back()=='\n'))generation.pop_back();
    if(generation.size()!=6||generation.find_first_not_of("0123456789")!=std::string::npos)
        throw std::runtime_error("worker selector must be a six-digit generation");
    const auto target=directory/("Exodex-core-"+role+"-r"+generation+".exe");
    if(!fs::is_regular_file(fs::symlink_status(target)))throw std::runtime_error("selected worker missing");
    return target;
}
}
