#include "workers.hpp"
#include <chrono>
#include <iostream>
namespace fs=std::filesystem;
int main(){
    const auto root=fs::temp_directory_path()/("exodex-worker-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Clean{fs::path p;~Clean(){std::error_code e;fs::remove_all(p,e);}}cleanup{root};
    fs::create_directories(root/"workers");
    auto fallback=root/"Exodex-core.exe";auto w=root/"workers"/"Exodex-core-modules-r000002.exe";
    std::ofstream(w)<<"fixture";
    auto sel=root/"workers"/"modules.active";std::ofstream(sel)<<"000002\n";
    if(exodex::worker_executable(fallback,L"disk-module-install")!=w)return 1;
    if(exodex::worker_executable(fallback,L"disk-native-message")!=fallback)return 2;
    std::ofstream(sel)<<"../evil.exe";
    try{exodex::worker_executable(fallback,L"disk-module-status");return 3;}catch(const std::runtime_error&){}
    std::ofstream(sel)<<"000003";
    try{exodex::worker_executable(fallback,L"disk-module-status");return 4;}catch(const std::runtime_error&){}
    std::cout<<"worker_generation_routing PASS\n";
}
