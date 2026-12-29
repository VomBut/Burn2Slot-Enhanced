#pragma once

#include <string>
#include <cassert>
struct HostDevice { const char* name; };
inline HostDevice hostDevice{"fat"};
inline bool hostMounted=true,hostStuck=false;
inline unsigned unmountCalls=0,defaultMountCalls=0,bypassMountCalls=0;
inline bool hostMountOk=true;
inline bool fatInitDefault(){++defaultMountCalls;return hostMounted=hostMountOk;}
inline bool fatInit(unsigned pages,bool cwd){
    assert(pages==0&&cwd);
    ++bypassMountCalls;return hostMounted=hostMountOk;
}
inline void (*beforeUnmount)()=nullptr;
inline const HostDevice* GetDeviceOpTab(const char* path){
    if(!hostMounted)return nullptr;
    const std::string p(path);
    if(p=="/")return &hostDevice;
    if(!hostDevice.name||p.find(std::string(hostDevice.name)+":")!=0)return nullptr;
    return &hostDevice;
}
inline void fatUnmount(const char* path){
    assert(hostMounted&&hostDevice.name&&std::string(path)==std::string(hostDevice.name)+":");
    if(beforeUnmount)beforeUnmount();
    ++unmountCalls;
    if(!hostStuck)hostMounted=false;
}
