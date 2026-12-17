#pragma once
#include "platform.hpp"
#include <xmmintrin.h>

namespace sosd {
class SplineIndex {
    static constexpr uint32_t C=65536, Stride=8, Error=16, Window=24, Threshold=512;
    struct Point{uint32_t key,pos;};
    struct Model{Point* points=nullptr;uint32_t* radix=nullptr;uint32_t count=0,buckets=0,shift=0,min=0;};
    std::unique_ptr<MappedData> file_;
    std::vector<uint32_t> first_,hits_;
    std::vector<Model> models_;
    Region pool_;
    size_t used_=0;
    bool grouped_=false,lazy_=false,validate_=true;
    uint64_t known_q_=0;
    void* alloc(size_t bytes){
        used_=(used_+7)&~size_t(7);pool_.ensure(used_+bytes);
        void* p=pool_.data+used_;used_+=bytes;return p;
    }
    uint32_t chunk(uint32_t q)const{
        uint32_t b=lower(first_.data(),0,uint32_t(first_.size()),q);
        return b?b-1:0;
    }
    void bounds(uint32_t c,uint32_t& lo,uint32_t& hi)const{
        lo=c*C;hi=uint32_t(std::min<uint64_t>(file_->n,uint64_t(c+1)*C+1));
    }
    void build_chunk(uint32_t c){
        if(models_[c].points)return;
        uint32_t lo,hi;bounds(c,lo,hi);
        const uint32_t* a=file_->keys;
        std::vector<Point> pts;pts.reserve(128);
        Point anchor{a[lo],lo},prev=anchor;pts.push_back(anchor);
        double low=-std::numeric_limits<double>::infinity(),high=std::numeric_limits<double>::infinity();
        auto add=[&](uint32_t i){
            Point cur{a[i],i};
            if(cur.key==prev.key)return; // duplicate runs are certified at lookup, never assumed bounded
            double dx=double(uint64_t(cur.key)-anchor.key),dy=double(cur.pos-anchor.pos);
            double slope=dy/dx;
            if(slope<low || slope>high){
                if(prev.key!=pts.back().key)pts.push_back(prev);
                anchor=prev;low=-std::numeric_limits<double>::infinity();high=std::numeric_limits<double>::infinity();
                dx=double(uint64_t(cur.key)-anchor.key);dy=double(cur.pos-anchor.pos);
            }
            low=std::max(low,(dy-Error)/dx);high=std::min(high,(dy+Error)/dx);prev=cur;
        };
        for(uint64_t i=uint64_t(lo)+Stride;i<hi;i+=Stride)add(uint32_t(i));
        if(hi>lo+1)add(hi-1);
        if(prev.key!=pts.back().key)pts.push_back(prev);
        Model& m=models_[c];m.count=uint32_t(pts.size());m.min=pts.front().key;
        m.points=static_cast<Point*>(alloc(pts.size()*sizeof(Point)));std::memcpy(m.points,pts.data(),pts.size()*sizeof(Point));
        uint32_t bits=0;while((1u<<bits)<m.count)++bits;
        uint32_t range=pts.back().key-m.min,magnitude=0;while((uint64_t(1)<<magnitude)<=range)++magnitude;
        m.shift=magnitude>bits?magnitude-bits:0;
        m.buckets=(range>>m.shift)+1;
        m.radix=static_cast<uint32_t*>(alloc(size_t(m.buckets+1)*4));
        uint32_t j=0;
        for(uint32_t b=0;b<=m.buckets;++b){while(j<m.count && ((m.points[j].key-m.min)>>m.shift)<b)++j;m.radix[b]=j;}
        ++built_chunks;point_count+=m.count;
    }
    uint32_t prediction(const Model& m,uint32_t q)const{
        if(m.count<2 || q<=m.min)return m.points[0].pos;
        if(q>=m.points[m.count-1].key)return m.points[m.count-1].pos;
        uint32_t b=(q-m.min)>>m.shift;
        uint32_t lo=m.radix[b]?m.radix[b]-1:0,hi=std::min(m.count,m.radix[b+1]+1);
        while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(m.points[mid].key<q)lo=mid+1;else hi=mid;}
        uint32_t right=std::clamp(lo,1u,m.count-1);const Point& a=m.points[right-1];const Point& z=m.points[right];
        double fraction=double(uint64_t(q)-a.key)/double(uint64_t(z.key)-a.key);
        return a.pos+uint32_t(fraction*double(z.pos-a.pos));
    }
    struct State{uint32_t lo=0,hi=0,window_hi=0,whole_lo=0,whole_hi=0,p=0;bool active=false,model=false;};
    State prepare(uint32_t q,bool prefetch,uint32_t cached_chunk=UINT32_MAX){
        State s;const auto* a=file_->keys;uint32_t n=file_->n;
        if(!n || q<a[0] || q>a[n-1])return s;
        s.active=true;s.hi=n;
        if(!first_.empty()){
            uint32_t c=cached_chunk==UINT32_MAX?chunk(q):cached_chunk;bounds(c,s.lo,s.hi);
            if(lazy_ && !models_[c].points && ++hits_[c]==Threshold)build_chunk(c);
            const Model& m=models_[c];
            if(m.points){
                s.model=true;s.whole_lo=s.lo;s.whole_hi=s.hi;s.p=prediction(m,q);
                s.lo=std::max(s.whole_lo,s.p>Window?s.p-Window:0);
                s.hi=uint32_t(std::min<uint64_t>(s.whole_hi,uint64_t(s.p)+Window+1));
            }
        }
        if(prefetch && s.lo<s.hi){
            if(s.model){for(uint32_t p=s.lo;p<s.hi;p+=16)_mm_prefetch(reinterpret_cast<const char*>(a+p),_MM_HINT_T0);}
            else _mm_prefetch(reinterpret_cast<const char*>(a+s.lo+(s.hi-s.lo)/2),_MM_HINT_T0);
        }
        s.window_hi=s.hi;return s;
    }
    int64_t finish(State& s,uint32_t q){
        const uint32_t* a=file_->keys;uint32_t i=s.lo;
        if(s.model && ((i>s.whole_lo && a[i-1]>=q) || (i==s.window_hi && i<s.whole_hi))){
            i=gallop_lower(a,s.whole_lo,s.whole_hi,s.p,q);++fallbacks;
        }
        return i<file_->n && a[i]==q?int64_t(i):-1;
    }
public:
    uint64_t built_chunks=0,point_count=0,fallbacks=0;
    SplineIndex(bool grouped,uint64_t q,bool lazy=false,bool validate=true):grouped_(grouped),lazy_(lazy),validate_(validate),known_q_(q){}
    void build(const std::filesystem::path& path){
        file_=std::make_unique<MappedData>(path);if(validate_)file_->validate();
        uint32_t chunks=uint32_t((uint64_t(file_->n)+C-1)/C);
        if(chunks && (lazy_ || known_q_>=chunks/2)){
            first_.resize(chunks);hits_.resize(chunks);models_.resize(chunks);
            for(uint32_t c=0;c<chunks;++c)first_[c]=file_->keys[c*C];
            pool_.reserve(400ull<<20); // reserve only; commit used pages, no moving buffers
        }
    }
    void plan(const uint32_t* q,size_t n){
        if(first_.empty()||lazy_)return;
        std::fill(hits_.begin(),hits_.end(),0);
        for(size_t i=0;i<n;++i)if(q[i]>=file_->keys[0]&&q[i]<=file_->keys[file_->n-1])++hits_[chunk(q[i])];
        for(uint32_t c=0;c<hits_.size();++c)if(hits_[c]>=Threshold)build_chunk(c);
    }
    int64_t find(uint32_t q){
        State s=prepare(q,false);if(!s.active)return -1;
        s.lo=lower(file_->keys,s.lo,s.hi,q);return finish(s,q);
    }
    void find_batch(const uint32_t* q,size_t n,int64_t* out){
        if(!grouped_){for(size_t i=0;i<n;++i)out[i]=find(q[i]);return;}
        // Stage 1: independent chunk/radix lookups. Stage 2: fetch model points.
        // Stage 3: compute windows and prefetch. Stage 4: interleave binary steps.
        for(size_t start=0;start<n;start+=16){
            const size_t m=std::min(size_t(16),n-start);State states[16];
            uint32_t chunks[16]{};
            for(size_t j=0;j<m;++j){
                uint32_t key=q[start+j];
                if(!first_.empty() && file_->n && key>=file_->keys[0] && key<=file_->keys[file_->n-1]){
                    chunks[j]=chunk(key);const Model& model=models_[chunks[j]];
                    if(model.points){uint32_t b=std::min(model.buckets-1,(key<=model.min?0:key-model.min)>>model.shift);
                        _mm_prefetch(reinterpret_cast<const char*>(model.radix+b),_MM_HINT_T0);}
                }
            }
            for(size_t j=0;j<m;++j)if(!first_.empty()){
                const Model& model=models_[chunks[j]];
                if(model.points){uint32_t key=q[start+j];uint32_t b=std::min(model.buckets-1,(key<=model.min?0:key-model.min)>>model.shift);
                    uint32_t k=model.radix[b];if(k) --k;
                    _mm_prefetch(reinterpret_cast<const char*>(model.points+k),_MM_HINT_T0);}
            }
            for(size_t j=0;j<m;++j){states[j]=prepare(q[start+j],true,chunks[j]);out[start+j]=-1;}
            bool work=true;
            while(work){work=false;for(size_t j=0;j<m;++j){State& s=states[j];if(!s.active||s.lo>=s.hi)continue;
                work=true;uint32_t mid=s.lo+(s.hi-s.lo)/2;
                if(file_->keys[mid]<q[start+j])s.lo=mid+1;else s.hi=mid;
                if(s.lo<s.hi)_mm_prefetch(reinterpret_cast<const char*>(file_->keys+s.lo+(s.hi-s.lo)/2),_MM_HINT_T0);
            }}
            for(size_t j=0;j<m;++j)if(states[j].active)out[start+j]=finish(states[j],q[start+j]);
        }
    }
    uint32_t n()const{return file_->n;}
    uint32_t prefix()const{return 0;}
    uint64_t bytes()const{return pool_.committed+first_.capacity()*4+hits_.capacity()*4+models_.capacity()*sizeof(Model);}
};
}
