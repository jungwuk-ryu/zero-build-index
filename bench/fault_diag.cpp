#include "../include/zbi.hpp"
#include <cstdio>
#include <vector>
#include <random>
#include <chrono>
#include <algorithm>
#include <sys/resource.h>
using clk = std::chrono::steady_clock;
static long minflt(){ struct rusage r; getrusage(RUSAGE_SELF,&r); return r.ru_minflt; }
int main(int argc,char**argv){
  const char* path=argv[1]; int mode=atoi(argv[2]); // 0 = default fault-around, 1 = MADV_RANDOM
  int fd=open(path,O_RDONLY); struct stat st; fstat(fd,&st);
  void* m=mmap(nullptr,st.st_size,PROT_READ,MAP_SHARED,fd,0); if(mode) madvise(m,st.st_size,MADV_RANDOM);
  const uint32_t* A=(const uint32_t*)((char*)m+8); uint64_t n=(st.st_size-8)/4;
  std::mt19937_64 rng(1); volatile uint64_t s=0;
  // 1) isolated random first touches: time + faults each
  std::vector<double> t; long f0=minflt(); 
  for(int i=0;i<300;i++){ uint64_t p=rng()%n; auto a=clk::now(); s+=A[p]; auto b=clk::now(); t.push_back(std::chrono::duration<double,std::micro>(b-a).count()); }
  long f1=minflt(); std::sort(t.begin(),t.end());
  printf("mode=%d random first touch: faults/touch=%.2f  p10=%.2f p50=%.2f p90=%.2f p99=%.2f max=%.2f us\n",mode,(f1-f0)/300.0,t[30],t[150],t[270],t[297],t[299]);
  // 2) neighbor touch: page +1 after a fresh touch (is fault-around active?)
  long g=0; for(int i=0;i<200;i++){ uint64_t p=(rng()%(n-100000)); s+=A[p]; long a=minflt(); s+=A[p+1024]; s+=A[p+2048]; long b=minflt(); g+=b-a; }
  printf("mode=%d faults for +1,+2 pages after a fresh touch: %.2f per pair\n",mode,g/200.0);
  return 0;
}
