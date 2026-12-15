// Micro-benchmark of I/O primitives on a page-cache-hot SOSD file.
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <vector>
#include <random>
#include <algorithm>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double,std::micro>(b-a).count();}
int main(int argc,char**argv){
  const char* path=argv[1]; int R = argc>2? atoi(argv[2]) : 2000;
  auto t0=clk::now(); int fd=open(path,O_RDONLY); struct stat st; fstat(fd,&st);
  uint64_t n; pread(fd,&n,8,0); uint32_t a0,an; pread(fd,&a0,4,8); pread(fd,&an,4,8+4*(n-1));
  auto t1=clk::now();
  printf("open+fstat+3 preads (build-equivalent): %.2f us  n=%llu a0=%u an=%u\n",us(t0,t1),(unsigned long long)n,a0,an);
  std::mt19937_64 rng(123); std::vector<uint64_t> pos(R); for(auto&p:pos) p=rng()%n;
  uint32_t buf[4096]; uint64_t sink=0;
  for(int sz: {4,64,512,2048,4096,8192}){
    auto a=clk::now();
    for(int i=0;i<R;i++){ uint64_t p=pos[i]; uint64_t off=8+4*p; off&=~63ull; if(off+sz>8+4*n) off=8+4*n-sz; pread(fd,buf,sz,off); sink+=buf[0]; }
    auto b=clk::now(); printf("pread %5d B random: %.3f us/op\n",sz,us(a,b)/R);
  }
  for(int adv=0; adv<2; adv++){
    void* m=mmap(nullptr,st.st_size,PROT_READ,MAP_SHARED,fd,0);
    if(adv) madvise(m,st.st_size,MADV_RANDOM);
    const uint32_t* A=(const uint32_t*)((const char*)m+8);
    auto a=clk::now();
    for(int i=0;i<R;i++){ sink+=A[pos[i]]; }
    auto b=clk::now();
    printf("mmap first-touch random (%s): %.3f us/op\n", adv?"MADV_RANDOM":"default", us(a,b)/R);
    a=clk::now(); for(int i=0;i<R;i++){ sink+=A[pos[i]]; } b=clk::now();
    printf("mmap re-touch same pages: %.3f us/op\n", us(a,b)/R);
    auto c=clk::now(); void* m2=mmap(nullptr,st.st_size,PROT_READ,MAP_SHARED,fd,0); auto d=clk::now();
    printf("mmap() syscall alone: %.2f us\n",us(c,d)); munmap(m2,st.st_size);
    munmap(m,st.st_size);
  }
  // full sequential scan costs (lower bound of any full-build index)
  { std::vector<uint32_t> b(1<<20); auto a=clk::now(); uint64_t off=8; uint64_t s=0; 
    while(off<(uint64_t)st.st_size){ ssize_t r=pread(fd,b.data(),4<<20,off); if(r<=0)break; for(ssize_t i=0;i<r/4;i++) s+=b[i]; off+=r; }
    auto e=clk::now(); printf("full scan via 4MB pread + sum: %.1f ms\n",us(a,e)/1000); sink+=s; }
  { auto a=clk::now(); void* m=mmap(nullptr,st.st_size,PROT_READ,MAP_SHARED,fd,0); const uint32_t* A=(const uint32_t*)((const char*)m+8);
    uint64_t s=0; for(uint64_t i=0;i<n;i++) s+=A[i]; auto e=clk::now(); printf("full scan via mmap touch + sum: %.1f ms\n",us(a,e)/1000); sink+=s; munmap(m,st.st_size);}
  { auto a=clk::now(); void* m=mmap(nullptr,st.st_size,PROT_READ,MAP_SHARED|MAP_POPULATE,fd,0); auto e=clk::now(); printf("mmap MAP_POPULATE whole file: %.1f ms\n",us(a,e)/1000); munmap(m,st.st_size);}
  printf("sink %llu\n",(unsigned long long)sink); return 0;
}
