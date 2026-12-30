#include "modules.hpp"
#include <iostream>
int main(){
    exodex::Modules m;
    for(std::size_t i=0;i<5;i++)m[i]={std::string(exodex::roots[i]),1,{{"a","First","chat","send"},{"b","Second","chat","send,ask"}}};
    exodex::ModuleRuntime runtime;
    if(!runtime.apply(m)||runtime.view(0).id!="a")return 1;
    runtime.select(1,"b");
    auto newer=m;newer[0].revision=2;newer[0].views[0].label="Hot reload";
    if(!runtime.apply(newer)||runtime.view(0).label!="Hot reload"||runtime.view(1).id!="b"||runtime.reloads[1]!=1||runtime.reloads[0]!=2)return 2;
    if(runtime.apply(newer))return 3;
    try{runtime.apply(m);return 4;}catch(const std::runtime_error&){}
    // A rejected update cannot change any other module.
    auto invalid=newer;invalid[0].revision=3;invalid[3].views[0].label="same revision mutation";
    try{runtime.apply(invalid);return 5;}catch(const std::runtime_error&){}
    if(runtime.modules[0].revision!=2||!runtime.view(0).permits("send")||runtime.view(0).permits("ask"))return 6;
    std::cout<<"independent_module_reload PASS\n";
}
