#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <vector>
#include <algorithm>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
using clk=std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double,std::micro>(b-a).count();}
int main(int argc,char**argv){
  // anonymous zero-page faults: read-touch then write-touch
  char* p=(char*)calloc(1,1<<22); std::vector<double> r,w;
  for(int i=0;i<64;i++){ auto a=clk::now(); volatile char c=p[i*4096+100]; (void)c; auto b=clk::now(); r.push_back(us(a,b)); }
  for(int i=0;i<64;i++){ auto a=clk::now(); p[i*4096+200]=1; auto b=clk::now(); w.push_back(us(a,b)); }
  for(int i=64;i<128;i++){ auto a=clk::now(); p[i*4096+200]=1; auto b=clk::now(); w.push_back(us(a,b)); }
  std::sort(r.begin(),r.end()); std::sort(w.begin(),w.end());
  printf("anon read-fault p50=%.2fus  write-fault(after read) / fresh write p50=%.2fus p90=%.2fus\n",r[32],w[64],w[115]);
  // build breakdown
  for(int rep=0;rep<3;rep++){
    auto t0=clk::now(); int fd=open(argv[1],O_RDONLY|O_CLOEXEC); auto t1=clk::now(); struct stat st; fstat(fd,&st); auto t2=clk::now();
    unsigned h[3]; pread(fd,h,12,0); auto t3=clk::now(); unsigned last; pread(fd,&last,4,st.st_size-4); auto t4=clk::now();
    void* d=calloc(1,(1<<20)+(1<<13)+256); auto t5=clk::now();
    printf("open=%.2f fstat=%.2f pread_head=%.2f pread_last=%.2f calloc1MB=%.2f total=%.2f us\n",us(t0,t1),us(t1,t2),us(t2,t3),us(t3,t4),us(t4,t5),us(t0,t5));
    free(d); close(fd);
  }
}
