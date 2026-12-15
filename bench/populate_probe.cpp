#include <cstdio>
#include <chrono>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/resource.h>
#ifndef MADV_POPULATE_READ
#define MADV_POPULATE_READ 22
#endif
using clk=std::chrono::steady_clock;
static long minflt(){ struct rusage r; getrusage(RUSAGE_SELF,&r); return r.ru_minflt; }
int main(int argc,char**argv){
  int fd=open(argv[1],O_RDONLY); struct stat st; fstat(fd,&st);
  for(int mode=0;mode<3;mode++){
    void* m=mmap(nullptr,st.st_size,PROT_READ,MAP_SHARED,fd,0);
    long f0=minflt(); auto a=clk::now(); int rc=0;
    if(mode==0) rc=madvise(m,st.st_size,MADV_POPULATE_READ);
    else if(mode==1) { volatile unsigned s=0; const unsigned* A=(const unsigned*)m; for(size_t i=0;i<(size_t)st.st_size/4;i+=1024) s+=A[i]; }
    else { madvise(m,st.st_size,MADV_HUGEPAGE); volatile unsigned s=0; const unsigned* A=(const unsigned*)m; for(size_t i=0;i<(size_t)st.st_size/4;i+=1024) s+=A[i]; }
    auto b=clk::now(); long f1=minflt();
    printf("%s: %.2f ms, rc=%d, minflt=%ld\n", mode==0?"MADV_POPULATE_READ":(mode==1?"touch every page":"MADV_HUGEPAGE+touch"), std::chrono::duration<double,std::milli>(b-a).count(), rc, f1-f0);
    munmap(m,st.st_size);
  }
}
