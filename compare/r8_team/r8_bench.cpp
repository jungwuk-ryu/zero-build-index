// SOSD 측정: 정답 생성, 별도 검증, 성능 실행을 분리합니다.
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <cstring>
#include <iomanip>
#pragma comment(lib,"psapi.lib")
#define R8_NO_MAIN
#include "r8_search.cpp"
using Clock=std::chrono::steady_clock;
static void need(bool ok,const char* s){if(!ok)throw std::runtime_error(s);}
static double elapsed(Clock::time_point a,Clock::time_point b){return std::chrono::duration<double,std::milli>(b-a).count();}

// 원본 매핑은 정답 생성에만 사용. 실제 측정 프로세스에는 원본 매핑이 없습니다.
struct Original {
 HANDLE file=INVALID_HANDLE_VALUE,map=nullptr;const unsigned char* view=nullptr;
 const std::uint32_t* keys=nullptr;std::uint64_t n=0;
 ~Original(){if(view)UnmapViewOfFile(view);if(map)CloseHandle(map);if(file!=INVALID_HANDLE_VALUE)CloseHandle(file);}
 void open(const std::filesystem::path& p){
  file=CreateFileW(p.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
  need(file!=INVALID_HANDLE_VALUE,"Cannot open original");LARGE_INTEGER bytes{};
  need(GetFileSizeEx(file,&bytes)&&bytes.QuadPart>=8,"Invalid file");
  map=CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr);need(map!=nullptr,"Cannot map file");
  view=static_cast<const unsigned char*>(MapViewOfFile(map,FILE_MAP_READ,0,0,0));need(view!=nullptr,"Cannot view file");
  std::memcpy(&n,view,8);need(n<=UINT32_MAX&&std::uint64_t(bytes.QuadPart)==8+4*n,"Not uint32 SOSD format");
  keys=reinterpret_cast<const std::uint32_t*>(view+8);need(std::is_sorted(keys,keys+n),"Unsorted original");
 }
 std::int64_t answer(std::uint32_t q)const{auto p=std::lower_bound(keys,keys+n,q);return p!=keys+n&&*p==q?p-keys:-1;}
};
// 검색 파일: uint64 개수 + 반복되는 (uint32 검색값, int64 정답). 레코드당 12바이트.
static void record(std::ofstream& f,std::uint32_t q,std::int64_t a){
 f.write(reinterpret_cast<char*>(&q),4);f.write(reinterpret_cast<char*>(&a),8);need(bool(f),"Write failed");
}
static void generate(const std::filesystem::path& data,const std::filesystem::path& prefix,std::uint64_t count,std::uint64_t seed){
 Original a;a.open(data);need(a.n>0,"Empty dataset has no hits");
 auto hp=prefix;hp+=L".hit.bin";auto mp=prefix;mp+=L".miss.bin";
 need(!std::filesystem::exists(hp)&&!std::filesystem::exists(mp),"Query files exist");
 std::ofstream h(hp,std::ios::binary),m(mp,std::ios::binary);need(bool(h)&&bool(m),"Cannot create queries");
 h.write(reinterpret_cast<char*>(&count),8);m.write(reinterpret_cast<char*>(&count),8);
 bool dense=true;for(std::uint64_t i=1;i<a.n;++i)if(std::uint64_t(a.keys[i])!=std::uint64_t(a.keys[0])+i){dense=false;break;}
 std::mt19937_64 rng(seed);
 for(std::uint64_t i=0;i<count;++i){
  // 원본 행을 균등 추출한 뒤 첫 위치는 독립적인 표준 이진 탐색으로 계산합니다.
  auto pos=std::uniform_int_distribution<std::uint64_t>(0,a.n-1)(rng);auto q=a.keys[pos];record(h,q,a.answer(q));
  std::uint32_t absent=0;bool found=false;
  if(!dense){for(unsigned t=0;t<100000;++t){absent=std::uniform_int_distribution<std::uint32_t>(a.keys[0],a.keys[a.n-1])(rng);if(a.answer(absent)==-1){found=true;break;}}}
  // 연속 데이터는 범위 내부에 부재 값이 없으므로 범위 바깥에서 생성합니다.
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
  // 이 구간만 검색 시간: 입력 읽기·정답 대조·checksum 계산은 타이머 바깥입니다.
  auto begin=Clock::now();
  R8_SCALAR_LOOP
  for(std::size_t i=0;i<take;++i)answers[i]=index.find(keys[i]);
  r.ms+=elapsed(begin,Clock::now());
  for(std::size_t i=0;i<take;++i){r.checksum+=static_cast<std::uint64_t>(answers[i])+1;if(verify)r.mismatches+=answers[i]!=expected[i];}
  done+=take;
 }return r;
}
int wmain(int argc,wchar_t** argv){try{
 need(argc>=2,"Use gen / verify / bench");std::wstring mode=argv[1];
 // 제한 실행기 자체가 동작하는지 확인하는 시험. 실제 데이터 성능 표에는 넣지 않습니다.
 if(mode==L"probe"){
  need(argc==3,"probe BYTES");auto bytes=std::stoull(argv[2]);
  auto p=static_cast<volatile unsigned char*>(VirtualAlloc(nullptr,static_cast<SIZE_T>(bytes),MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
  if(!p){std::cerr<<"Allocation rejected\n";return 7;}
  for(std::uint64_t i=0;i<bytes;i+=4096)p[i]=1;
  VirtualFree(const_cast<unsigned char*>(p),0,MEM_RELEASE);std::cout<<"{\"allocation_ok\":true}\n";return 0;
 }
 if(mode==L"gen"){need(argc==6,"gen DATA PREFIX PER_CLASS SEED");generate(argv[2],argv[3],std::stoull(argv[4]),std::stoull(argv[5]));return 0;}
 need((mode==L"bench"||mode==L"verify")&&argc==8,"bench|verify DATA HIT MISS HIT_COUNT MISS_COUNT hit|miss");
 auto start=Clock::now();R8Index index;load_sosd(argv[2],index);auto built=Clock::now();
 auto nh=std::stoull(argv[5]),nm=std::stoull(argv[6]);bool verify=mode==L"verify";Result h,m;
 if(std::wstring(argv[7])==L"hit"){h=search(index,argv[3],nh,verify);m=search(index,argv[4],nm,verify);}
 else {need(std::wstring(argv[7])==L"miss","Invalid order");m=search(index,argv[4],nm,verify);h=search(index,argv[3],nh,verify);}
 PROCESS_MEMORY_COUNTERS_EX mem{};mem.cb=sizeof(mem);need(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem)),"Memory query failed");
 std::cout<<std::setprecision(12)<<"{\"rows\":"<<index.size()<<",\"core_bytes\":"<<index.core_bytes()
 <<",\"build_ms\":"<<elapsed(start,built)<<",\"hit_ms\":"<<h.ms<<",\"miss_ms\":"<<m.ms
 <<",\"total_ms\":"<<elapsed(start,built)+h.ms+m.ms<<",\"end_to_end_ms\":"<<elapsed(start,Clock::now())
 <<",\"peak_working_set_bytes\":"<<mem.PeakWorkingSetSize<<",\"peak_pagefile_bytes\":"<<mem.PeakPagefileUsage
 <<",\"hit_checksum\":"<<h.checksum<<",\"miss_checksum\":"<<m.checksum<<",\"mismatches\":";
 if(verify)std::cout<<h.mismatches+m.mismatches;else std::cout<<"null";
 std::cout<<"}\n";return verify&&(h.mismatches+m.mismatches)?3:0;
 }catch(const std::exception& e){std::cerr<<"ERROR: "<<e.what()<<'\n';return 1;}}
