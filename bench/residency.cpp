// Prints the fraction of a file resident in the OS page cache (mincore).
#include <cstdio>
#include <vector>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
int main(int argc,char**argv){
  for(int i=1;i<argc;i++){
    int fd=open(argv[i],O_RDONLY); struct stat st; fstat(fd,&st);
    void* m=mmap(nullptr,st.st_size,PROT_READ,MAP_SHARED,fd,0);
    size_t pg=4096, np=(st.st_size+pg-1)/pg; std::vector<unsigned char> v(np);
    mincore(m,st.st_size,v.data()); size_t r=0; for(auto c:v) r+=c&1;
    printf("%-60s resident %6.2f%% (%zu/%zu pages)\n",argv[i],100.0*r/np,r,np);
    munmap(m,st.st_size); close(fd);
  }
}
