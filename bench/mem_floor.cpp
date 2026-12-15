// Hardware floors on this VM: random line access throughput (with MLP) and
// streaming bandwidth over the page-cache-backed mapping (pre-faulted).
#include <cstdio>
#include <cstdint>
#include <vector>
#include <random>
#include <chrono>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <xmmintrin.h>
using clk=std::chrono::steady_clock;
static double ms(clk::time_point a, clk::time_point b){return std::chrono::duration<double,std::milli>(b-a).count();}
int main(int argc,char**argv){
  int fd=open(argv[1],O_RDONLY); struct stat st; fstat(fd,&st);
  const uint32_t* A=(const uint32_t*)((char*)mmap(nullptr,st.st_size,PROT_READ,MAP_SHARED,fd,0)+8); size_t n=(st.st_size-8)/4;
  volatile uint64_t s=0; auto a=clk::now(); for(size_t i=0;i<n;i+=1024) s+=A[i]; auto b=clk::now();
  printf("prefault (touch every page): %.1f ms\n",ms(a,b));
  a=clk::now(); uint64_t t=0; for(size_t i=0;i<n;i++) t+=A[i]; b=clk::now(); s+=t;
  printf("stream read 800MB: %.1f ms = %.2f GB/s\n",ms(a,b),(n*4/1e9)/(ms(a,b)/1e3));
  const size_t M=10000000; std::vector<uint32_t> pos(M); std::mt19937_64 r(5); for(auto&p:pos) p=r()%n;
  for(int D: {0,8,16,32,64}){
    a=clk::now(); uint64_t u=0;
    for(size_t i=0;i<M;i++){ if(D && i+D<M) _mm_prefetch((const char*)(A+pos[i+D]),_MM_HINT_T0); u+=A[pos[i]]; }
    b=clk::now(); s+=u; printf("random loads, prefetch distance %2d: %.2f ns/load\n",D,ms(a,b)*1e6/M);
  }
  // dependent chain (pure latency)
  { a=clk::now(); uint64_t idx=1; for(size_t i=0;i<2000000;i++){ idx = (A[idx % n] ^ (idx*0x9E3779B97F4A7C15ull)) % n; } b=clk::now(); s+=idx; printf("dependent random loads (latency): %.1f ns/load\n",ms(a,b)*1e6/2000000); }
  printf("%llu\n",(unsigned long long)s);
}
