#pragma once
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace sosd {
using Clock = std::chrono::steady_clock;
inline double millis(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b-a).count();
}
inline void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE v): h(v) {}
    ~Handle() { if (h != INVALID_HANDLE_VALUE && h != nullptr) CloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
struct Region {
    uint8_t* data = nullptr;
    size_t capacity = 0, committed = 0;
    Region() = default;
    Region(const Region&) = delete;
    Region& operator=(const Region&) = delete;
    ~Region() { if(data) VirtualFree(data,0,MEM_RELEASE); }
    void reserve(size_t bytes, bool commit = false) {
        require(data==nullptr, "region already allocated");
        capacity=(bytes+65535)&~size_t(65535);
        if(!capacity) return;
        data=static_cast<uint8_t*>(VirtualAlloc(nullptr,capacity,MEM_RESERVE|(commit?MEM_COMMIT:0),PAGE_READWRITE));
        if(!data) throw std::bad_alloc();
        committed=commit?capacity:0;
    }
    void ensure(size_t bytes) {
        require(bytes<=capacity,"arena capacity exceeded");
        if(bytes<=committed) return;
        size_t end=std::min(capacity,(bytes+65535)&~size_t(65535));
        if(!VirtualAlloc(data+committed,end-committed,MEM_COMMIT,PAGE_READWRITE)) throw std::bad_alloc();
        committed=end;
    }
};
inline uint64_t read_header(std::ifstream& f) {
    uint64_t n=0;
    f.read(reinterpret_cast<char*>(&n),8);
    require(bool(f),"missing 8-byte header");
    require(n<=UINT32_MAX,"row count exceeds uint32 position contract");
    return n;
}
struct MappedData {
    Handle file, mapping;
    const uint8_t* view=nullptr;
    const uint32_t* keys=nullptr;
    uint32_t n=0;
    explicit MappedData(const std::filesystem::path& path) {
        file.h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        require(file.h!=INVALID_HANDLE_VALUE,"cannot open data");
        LARGE_INTEGER size{};
        require(GetFileSizeEx(file.h,&size) && size.QuadPart>=8,"invalid data size");
        uint64_t count=0;DWORD got=0;
        require(ReadFile(file.h,&count,8,&got,nullptr)&&got==8,"cannot read header");
        require(count<=UINT32_MAX && uint64_t(size.QuadPart)==8+count*4,"invalid data length/count");
        n=uint32_t(count);
        mapping.h=CreateFileMappingW(file.h,nullptr,PAGE_READONLY,0,0,nullptr);
        require(mapping.h!=nullptr,"cannot create file mapping");
        view=static_cast<const uint8_t*>(MapViewOfFile(mapping.h,FILE_MAP_READ,0,0,0));
        require(view!=nullptr,"cannot map data");keys=reinterpret_cast<const uint32_t*>(view+8);
    }
    ~MappedData(){ if(view)UnmapViewOfFile(view); }
    void validate() const {
        for(uint32_t i=1;i<n;++i) require(keys[i]>=keys[i-1],"data not sorted");
    }
};
template<class Consumer> uint32_t stream_data(const std::filesystem::path& path, Consumer consume) {
    std::ifstream f(path,std::ios::binary);
    require(bool(f),"cannot open data");
    uint64_t n=read_header(f);
    require(std::filesystem::file_size(path)==8+n*4,"invalid data length/count");
    std::vector<uint32_t> block(1<<20); // 4 MiB input buffer
    uint32_t previous=0;
    for(uint64_t base=0;base<n;) {
        size_t count=size_t(std::min<uint64_t>(block.size(),n-base));
        f.read(reinterpret_cast<char*>(block.data()),std::streamsize(count*4));
        require(bool(f),"short data read");
        for(size_t j=0;j<count;++j) {
            uint32_t x=block[j];
            require(base+j==0 || x>=previous,"data not sorted");
            consume(x,uint32_t(base+j),uint32_t(n));previous=x;
        }
        base+=count;
    }
    return uint32_t(n);
}
inline uint32_t load32(const uint8_t* p){uint32_t x;std::memcpy(&x,p,4);return x;}
inline uint16_t load16(const uint8_t* p){uint16_t x;std::memcpy(&x,p,2);return x;}
inline void store32(uint8_t* p,uint32_t x){std::memcpy(p,&x,4);}
inline void store16(uint8_t* p,uint16_t x){std::memcpy(p,&x,2);}
template<class T> uint32_t lower(const T* a,uint32_t lo,uint32_t hi,T key) {
    while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(a[mid]<key)lo=mid+1;else hi=mid;}
    return lo;
}
// A prediction is merely a hint. Exponential bracketing makes it exact,
// even across arbitrarily long duplicate runs or a bad model prediction.
template<class T> uint32_t gallop_lower(const T* a,uint32_t lo,uint32_t hi,uint32_t p,T q) {
    if(lo==hi)return lo;
    p=std::clamp(p,lo,hi-1);
    if(a[p]<q){
        uint32_t left=p+1;uint64_t step=1;
        while(uint64_t(p)+step<hi && a[p+step]<q){left=uint32_t(p+step+1);step*=2;}
        uint32_t right=uint32_t(std::min<uint64_t>(hi,uint64_t(p)+step+1));
        return lower(a,left,right,q);
    }
    uint32_t right=p+1;uint64_t step=1;
    while(step<=uint64_t(p-lo) && a[p-step]>=q){right=uint32_t(p-step+1);step*=2;}
    uint32_t left=step>uint64_t(p-lo)?lo:uint32_t(p-step+1);
    return lower(a,left,right,q);
}
}
