// Linux port of the team's R8 harness (compare/r8_team/r8_bench.cpp) for a same-machine
// comparison with ZBI.  The data structure itself is the team's unmodified
// compare/r8_team/r8_search.cpp (included below).  Only the Windows-specific parts of the
// harness were replaced; timing boundaries, query files, generation and the
// JSON output are kept as in the original:
//   CreateFileW / CreateFileMappingW / MapViewOfFile  -> open + mmap (generation/oracle only)
//   wmain / wchar_t paths                             -> main / char paths
//   VirtualAlloc probe                                -> malloc + touch
//   GetProcessMemoryInfo (peak WS / peak pagefile)    -> VmHWM / VmData at the end of the run
// Build: g++ -O2 -std=c++17 r8_bench_linux.cpp -o r8_bench
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <iomanip>
#define R8_NO_MAIN
#include "../r8_team/r8_search.cpp"
using Clock=std::chrono::steady_clock;
static void need(bool ok,const char* s){if(!ok)throw std::runtime_error(s);}
static double elapsed(Clock::time_point a,Clock::time_point b){return std::chrono::duration<double,std::milli>(b-a).count();}

// Original mapping: used only for query generation (oracle), as in the original.
struct Original {
 int fd=-1;void* base=nullptr;std::uint64_t bytes=0;
 const std::uint32_t* keys=nullptr;std::uint64_t n=0;
 ~Original(){if(base)munmap(base,bytes);if(fd>=0)close(fd);}
 void open(const std::filesystem::path& p){
  fd=::open(p.c_str(),O_RDONLY);need(fd>=0,"Cannot open original");struct stat st{};
  need(fstat(fd,&st)==0&&st.st_size>=8,"Invalid file");bytes=(std::uint64_t)st.st_size;
  base=mmap(nullptr,bytes,PROT_READ,MAP_SHARED,fd,0);need(base!=MAP_FAILED,"Cannot map file");
  const unsigned char* view=static_cast<const unsigned char*>(base);
  std::memcpy(&n,view,8);need(n<=UINT32_MAX&&bytes==8+4*n,"Not uint32 SOSD format");
  keys=reinterpret_cast<const std::uint32_t*>(view+8);need(std::is_sorted(keys,keys+n),"Unsorted original");
 }
 std::int64_t answer(std::uint32_t q)const{auto p=std::lower_bound(keys,keys+n,q);return p!=keys+n&&*p==q?p-keys:-1;}
};
static void record(std::ofstream& f,std::uint32_t q,std::int64_t a){
 f.write(reinterpret_cast<char*>(&q),4);f.write(reinterpret_cast<char*>(&a),8);need(bool(f),"Write failed");
}
static void generate(const std::filesystem::path& data,const std::filesystem::path& prefix,std::uint64_t count,std::uint64_t seed){
 Original a;a.open(data);need(a.n>0,"Empty dataset has no hits");
 auto hp=prefix;hp+=".hit.bin";auto mp=prefix;mp+=".miss.bin";
 need(!std::filesystem::exists(hp)&&!std::filesystem::exists(mp),"Query files exist");
 std::ofstream h(hp,std::ios::binary),m(mp,std::ios::binary);need(bool(h)&&bool(m),"Cannot create queries");
 h.write(reinterpret_cast<char*>(&count),8);m.write(reinterpret_cast<char*>(&count),8);
 bool dense=true;for(std::uint64_t i=1;i<a.n;++i)if(std::uint64_t(a.keys[i])!=std::uint64_t(a.keys[0])+i){dense=false;break;}
 std::mt19937_64 rng(seed);
 for(std::uint64_t i=0;i<count;++i){
  auto pos=std::uniform_int_distribution<std::uint64_t>(0,a.n-1)(rng);auto q=a.keys[pos];record(h,q,a.answer(q));
  std::uint32_t absent=0;bool found=false;
  if(!dense){for(unsigned t=0;t<100000;++t){absent=std::uniform_int_distribution<std::uint32_t>(a.keys[0],a.keys[a.n-1])(rng);if(a.answer(absent)==-1){found=true;break;}}}
  if(!found){
   bool below=a.keys[0]>0&&(a.keys[a.n-1]==UINT32_MAX||(rng()&1));
   if(below)absent=std::uniform_int_distribution<std::uint32_t>(0,a.keys[0]-1)(rng);
   else {need(a.keys[a.n-1]<UINT32_MAX,"Cannot generate absent key");absent=std::uniform_int_distribution<std::uint32_t>(a.keys[a.n-1]+1,UINT32_MAX)(rng);}
  }
  need(a.answer(absent)==-1,"Oracle miss error");record(m,absent,-1);
 }
 std::cout<<"{\"rows\":"<<a.n<<",\"per_class\":"<<count<<",\"dense\":"<<(dense?"true":"false")<<"}\n";
}
struct Result{double ms=0;std::uint64_t checksum=0,mismatches=0;};
static Result search(const R8Index& index,const std::filesystem::path& path,std::uint64_t count,bool verify){
 std::ifstream f(path,std::ios::binary);std::uint64_t n=0;need(bool(f.read(reinterpret_cast<char*>(&n),8)),"Bad query header");
 need(n<=(UINT64_MAX-8)/12&&std::filesystem::file_size(path)==8+12*n&&count<=n,"Bad query length/count");
 constexpr std::size_t B=65536;std::vector<unsigned char> bytes(B*12);std::vector<std::uint32_t> keys(B);
 std::vector<std::int64_t> answers(B),expected(B);Result r;
 for(std::uint64_t done=0;done<count;){
  auto take=static_cast<std::size_t>(std::min<std::uint64_t>(B,count-done));need(bool(f.read(reinterpret_cast<char*>(bytes.data()),take*12)),"Query read failed");
  for(std::size_t i=0;i<take;++i){std::memcpy(&keys[i],bytes.data()+i*12,4);std::memcpy(&expected[i],bytes.data()+i*12+4,8);}
  auto begin=Clock::now();
  R8_SCALAR_LOOP
  for(std::size_t i=0;i<take;++i)answers[i]=index.find(keys[i]);
  r.ms+=elapsed(begin,Clock::now());
  for(std::size_t i=0;i<take;++i){r.checksum+=static_cast<std::uint64_t>(answers[i])+1;if(verify)r.mismatches+=answers[i]!=expected[i];}
  done+=take;
 }return r;
}
static std::uint64_t status_kb(const char* key){
 std::ifstream s("/proc/self/status");std::string line;const std::size_t k=std::strlen(key);
 while(std::getline(s,line))if(line.compare(0,k,key)==0)return std::stoull(line.substr(k));
 return 0;
}
int main(int argc,char** argv){try{
 need(argc>=2,"Use gen / verify / bench");std::string mode=argv[1];
 if(mode=="probe"){
  need(argc==3,"probe BYTES");auto bytes=std::stoull(argv[2]);
  auto p=static_cast<volatile unsigned char*>(std::malloc(static_cast<std::size_t>(bytes)));
  if(!p){std::cerr<<"Allocation rejected\n";return 7;}
  for(std::uint64_t i=0;i<bytes;i+=4096)p[i]=1;
  std::free(const_cast<unsigned char*>(p));std::cout<<"{\"allocation_ok\":true}\n";return 0;
 }
 if(mode=="gen"){need(argc==6,"gen DATA PREFIX PER_CLASS SEED");generate(argv[2],argv[3],std::stoull(argv[4]),std::stoull(argv[5]));return 0;}
 need((mode=="bench"||mode=="verify")&&argc==8,"bench|verify DATA HIT MISS HIT_COUNT MISS_COUNT hit|miss");
 auto start=Clock::now();R8Index index;load_sosd(argv[2],index);auto built=Clock::now();
 auto nh=std::stoull(argv[5]),nm=std::stoull(argv[6]);bool verify=mode=="verify";Result h,m;
 if(std::string(argv[7])=="hit"){h=search(index,argv[3],nh,verify);m=search(index,argv[4],nm,verify);}
 else {need(std::string(argv[7])=="miss","Invalid order");m=search(index,argv[4],nm,verify);h=search(index,argv[3],nh,verify);}
 const std::uint64_t ws=status_kb("VmHWM:")*1024,data=status_kb("VmData:")*1024;
 std::cout<<std::setprecision(12)<<"{\"rows\":"<<index.size()<<",\"core_bytes\":"<<index.core_bytes()
 <<",\"build_ms\":"<<elapsed(start,built)<<",\"hit_ms\":"<<h.ms<<",\"miss_ms\":"<<m.ms
 <<",\"total_ms\":"<<elapsed(start,built)+h.ms+m.ms<<",\"end_to_end_ms\":"<<elapsed(start,Clock::now())
 <<",\"peak_working_set_bytes\":"<<ws<<",\"peak_pagefile_bytes\":"<<data
 <<",\"hit_checksum\":"<<h.checksum<<",\"miss_checksum\":"<<m.checksum<<",\"mismatches\":";
 if(verify)std::cout<<h.mismatches+m.mismatches;else std::cout<<"null";
 std::cout<<"}\n";return verify&&(h.mismatches+m.mismatches)?3:0;
 }catch(const std::exception& e){std::cerr<<"ERROR: "<<e.what()<<'\n';return 1;}}
