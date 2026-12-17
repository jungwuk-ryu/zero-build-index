#include "spline.hpp"
#include <iomanip>
#include <iostream>
#include <sstream>

using namespace sosd;
struct Options{
    std::string backend="spline";
    std::filesystem::path data,hit,miss;
    uint64_t queries=1000000;
    bool verify=false,one_based=false,trusted=false,interactive=false,miss_first=false;
};
struct Metrics{
    double build=0,initial=0,plan=0,hit=0,miss=0,io=0;
    uint64_t qhit=0,qmiss=0,checksum=0,mismatches=0;
};

template<class Index> void measure_file(Index& index,const std::filesystem::path& path,
    uint64_t wanted,bool expected_hit,const Options& opt,Metrics& m){
    if(path.empty()||wanted==0)return;
    auto io_start=Clock::now();
    std::ifstream f(path,std::ios::binary);require(bool(f),"cannot open queries");
    uint64_t count=0;f.read(reinterpret_cast<char*>(&count),8);
    require(bool(f)&&count>=wanted && std::filesystem::file_size(path)==8+4*count,"invalid query count/length");
    std::ifstream oracle;
    if(opt.verify){oracle.open(path.string()+".answers",std::ios::binary);uint64_t oc=0;oracle.read(reinterpret_cast<char*>(&oc),8);
        require(bool(oracle)&&oc==count,"missing/invalid oracle");}
    // Same bounded buffers for both proposals. Search output is consumed in blocks.
    std::vector<uint32_t> queries(size_t(std::min<uint64_t>(wanted,4ull<<20)));
    std::vector<int64_t> results(size_t(std::min<uint64_t>(wanted,1ull<<18)));
    std::vector<int64_t> answers(opt.verify?results.size():0);
    m.io+=millis(io_start,Clock::now());
    uint64_t done=0;
    while(done<wanted){
        size_t take=size_t(std::min<uint64_t>(queries.size(),wanted-done));
        auto t=Clock::now();f.read(reinterpret_cast<char*>(queries.data()),std::streamsize(take*4));require(bool(f),"short queries");m.io+=millis(t,Clock::now());
        t=Clock::now();index.plan(queries.data(),take);m.plan+=millis(t,Clock::now());
        for(size_t off=0;off<take;off+=results.size()){
            size_t len=std::min(results.size(),take-off);
            t=Clock::now();index.find_batch(queries.data()+off,len,results.data());
            // Identical output consumption is part of lookup time, avoiding dead-code removal.
            for(size_t j=0;j<len;++j)m.checksum+=uint64_t(results[j]+2)*(uint64_t(queries[off+j])+1);
            double elapsed=millis(t,Clock::now());if(expected_hit)m.hit+=elapsed;else m.miss+=elapsed;
            if(opt.verify){
                oracle.read(reinterpret_cast<char*>(answers.data()),std::streamsize(len*8));require(bool(oracle),"short oracle");
                for(size_t j=0;j<len;++j)if(results[j]!=answers[j] || (expected_hit!=(results[j]>=0)))++m.mismatches;
            }
        }
        done+=take;
    }
    if(expected_hit)m.qhit+=done;else m.qmiss+=done;
}

// Out-of-range integer tokens are legitimate misses, without integer overflow.
bool parse_key(const std::string& token,uint32_t& key,bool& in_range){
    if(token.empty())return false;
    size_t i=0;bool negative=false;if(token[0]=='-'||token[0]=='+'){negative=token[0]=='-';++i;}
    if(i==token.size())return false;
    uint64_t value=0;bool overflow=false;
    for(;i<token.size();++i){char c=token[i];if(c<'0'||c>'9')return false;
        if(!overflow){value=value*10+uint32_t(c-'0');if(value>UINT32_MAX)overflow=true;}}
    in_range=!overflow&&(!negative||value==0);key=uint32_t(value);return true;
}
template<class Index> int run(Index& index,const Options& opt){
    auto process_start=Clock::now();Metrics m;
    auto t=Clock::now();index.build(opt.data);m.initial=millis(t,Clock::now());
    if(opt.interactive){
        std::string token;
        while(std::cin>>token){uint32_t key=0;bool valid=false;
            require(parse_key(token,key,valid),"query token is not an integer");
            int64_t pos=valid?index.find(key):-1;
            std::cout<<(pos>=0&&opt.one_based?pos+1:pos)<<'\n';
        }
        return 0;
    }
    uint64_t half=opt.queries/2;
    if(opt.miss_first){measure_file(index,opt.miss,half,false,opt,m);measure_file(index,opt.hit,half,true,opt,m);}
    else {measure_file(index,opt.hit,half,true,opt,m);measure_file(index,opt.miss,half,false,opt,m);}
    m.build=m.initial+m.plan;
    PROCESS_MEMORY_COUNTERS_EX pm{};pm.cb=sizeof(pm);GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pm),sizeof(pm));
    std::cout<<std::fixed<<std::setprecision(6)<<"{\"backend\":\""<<opt.backend<<"\",\"n\":"<<index.n()
        <<",\"prefix_length\":"<<index.prefix()<<",\"index_committed_bytes\":"<<index.bytes()
        <<",\"q_hit\":"<<m.qhit<<",\"q_miss\":"<<m.qmiss
        <<",\"initial_build_ms\":"<<m.initial<<",\"plan_ms\":"<<m.plan<<",\"build_ms\":"<<m.build
        <<",\"hit_ms\":"<<m.hit<<",\"miss_ms\":"<<m.miss<<",\"lookup_ms\":"<<m.hit+m.miss
        <<",\"total_ms\":"<<m.build+m.hit+m.miss<<",\"query_io_ms\":"<<m.io
        <<",\"process_ms\":"<<millis(process_start,Clock::now())<<",\"peak_working_set_bytes\":"<<pm.PeakWorkingSetSize
        <<",\"private_bytes_end\":"<<pm.PrivateUsage<<",\"page_faults\":"<<pm.PageFaultCount
        <<",\"checksum\":"<<m.checksum<<",\"mismatches\":"<<m.mismatches
        <<",\"verified\":"<<(opt.verify?"true":"false")<<",\"trusted_input\":"<<(opt.trusted?"true":"false")
        <<",\"miss_first\":"<<(opt.miss_first?"true":"false");
    if constexpr(std::is_same_v<Index,SplineIndex>)std::cout<<",\"built_chunks\":"<<index.built_chunks<<",\"spline_points\":"<<index.point_count<<",\"fallbacks\":"<<index.fallbacks;
    std::cout<<"}\n";return m.mismatches?2:0;
}
int wmain(int argc,wchar_t** argv){
    try{
        Options opt;
        for(int i=1;i<argc;++i){std::wstring a=argv[i];
            auto value=[&](){require(i+1<argc,"missing option value");return std::wstring(argv[++i]);};
            if(a==L"--backend"){auto v=value();opt.backend.clear();for(wchar_t c:v){require(c<128,"backend must be ASCII");opt.backend+=char(c);}}
            else if(a==L"--data")opt.data=value();else if(a==L"--hit")opt.hit=value();else if(a==L"--miss")opt.miss=value();
            else if(a==L"--queries")opt.queries=std::stoull(value());
            else if(a==L"--verify")opt.verify=true;else if(a==L"--one-based")opt.one_based=true;
            else if(a==L"--trusted-input")opt.trusted=true;else if(a==L"--interactive")opt.interactive=true;
            else if(a==L"--miss-first")opt.miss_first=true;
            else if(a==L"--help"){std::cout<<"--data FILE --backend spline|spline_scalar|spline_lazy [--hit FILE --miss FILE --queries EVEN_COUNT --verify --miss-first] [--interactive --one-based] [--trusted-input]\n";return 0;}
            else throw std::runtime_error("unknown option");
        }
        require(!opt.data.empty(),"--data required");require(opt.queries%2==0,"queries must be even");
        if(opt.backend=="spline"||opt.backend=="spline_scalar"||opt.backend=="spline_lazy"){
            SplineIndex index(opt.backend=="spline",opt.queries,opt.backend=="spline_lazy"||opt.interactive,!opt.trusted);return run(index,opt);}
        throw std::runtime_error("unknown backend");
    }catch(const std::exception& e){std::cerr<<"ERROR: "<<e.what()<<'\n';return 1;}
}
