// =============================================================================
//  Baselines re-implemented from the team's mid-term report (Windows -> Linux):
//
//  BinarySearch : build = open + map + full pass (sortedness check + checksum),
//                 query  = std::lower_bound over the mapped array.
//  ChunkedRS    : the report's RadixSpline variant
//                 - same full-pass build, plus a chunk-boundary key array
//                   (chunk = 65,536 rows, first key of every chunk)
//                 - query bundles: per-chunk lookup counts are accumulated and a
//                   chunk model is built once a chunk reaches 512 lookups
//                   (planning + model building are charged to build time)
//                 - chunk model: every 8th row sampled, greedy spline corridor
//                   with error 16, radix table over the chunk's key range
//                 - search: predicted position +-24 first; on a boundary miss,
//                   galloping + lower_bound; chunks without a model use binary
//                   search; 16 queries interleaved with software prefetch.
//  Semantics identical to ZBI: first occurrence, -1 if absent.
// =============================================================================
#pragma once
#include "../include/zbi.hpp"
#include <vector>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <chrono>

namespace base {

// Common full-pass "build" of the report: map + sortedness check + checksum.
struct FullPass {
  zbi::KeyFile f;
  const uint32_t* A = nullptr;
  uint64_t n = 0, checksum = 0;
  bool sorted = true;
  bool open(const char* path, std::string* err) {
    if (!f.open(path, err)) return false;
    A = f.map(err);
    if (!A) return false;
    n = f.size();
    uint64_t s = 0; bool ok = true; uint32_t prev = 0;
    for (uint64_t i = 0; i < n; ++i) { const uint32_t x = A[i]; ok &= (x >= prev); prev = x; s += x; }
    checksum = s; sorted = ok;
    if (!ok && err) *err = "data not sorted";
    return ok;
  }
};

class BinarySearch {
 public:
  uint64_t rows() const { return d_.n; }
  bool build(const char* path, std::string* err) { return d_.open(path, err); }
  int64_t find(int64_t key) {
    if (key < 0 || key > 0xFFFFFFFFll) return -1;
    const uint32_t k = (uint32_t)key;
    const uint32_t* it = std::lower_bound(d_.A, d_.A + d_.n, k);
    return (it != d_.A + d_.n && *it == k) ? (int64_t)(it - d_.A) : -1;
  }
  void find_batch(const uint32_t* keys, int64_t* out, size_t m) {
    for (size_t i = 0; i < m; ++i) out[i] = find(keys[i]);
  }
  void plan(const uint32_t*, size_t) {}
 private:
  FullPass d_;
};

class ChunkedRS {
 public:
  uint64_t rows() const { return d_.n; }
  uint64_t core_bytes() const {
    uint64_t bytes = (first_.capacity() + counts_.capacity()) * sizeof(uint32_t) +
                     models_.capacity() * sizeof(Model);
    for (const auto& m : models_)
      bytes += (m.table.capacity() + m.skey.capacity()) * sizeof(uint32_t) +
               m.spos.capacity() * sizeof(uint64_t);
    return bytes;
  }
  static constexpr uint64_t kChunk = 65536, kSample = 8, kErr = 16, kWin = 24;
  static constexpr uint32_t kModelThreshold = 512;
  static constexpr int kRadixBits = 8, kLanes = 16;

  bool build(const char* path, std::string* err) {
    if (!d_.open(path, err)) return false;
    A_ = d_.A; n_ = d_.n;
    nchunks_ = (n_ + kChunk - 1) / kChunk;
    first_.resize(nchunks_);
    for (uint64_t c = 0; c < nchunks_; ++c) first_[c] = A_[c * kChunk];
    counts_.assign(nchunks_, 0);
    models_.assign(nchunks_, Model());
    return true;
  }
  // Query planning for one bundle (charged to build time by the harness).
  void plan(const uint32_t* keys, size_t m) {
    for (size_t i = 0; i < m; ++i) {
      const uint32_t k = keys[i];
      if (k < A_[0] || k > A_[n_ - 1]) continue;
      const uint64_t c = chunk_of(k);
      if (++counts_[c] == kModelThreshold && !models_[c].built) build_model(c);
    }
  }
  int64_t find(int64_t key) {
    if (key < 0 || key > 0xFFFFFFFFll) return -1;
    int64_t r; const uint32_t k = (uint32_t)key;
    find_batch(&k, &r, 1);
    return r;
  }
  void find_batch(const uint32_t* keys, int64_t* out, size_t m) {
    // 16-lane interleaving: each lane runs a lower_bound over its predicted
    // window (model chunk) or over its whole chunk (no model), one step at a
    // time with a prefetch of its next probe; window edges are validated at
    // the end and corrected by galloping + lower_bound when the model missed.
    struct Lane { uint64_t lo, len, wlo, whi; size_t idx; uint32_t k; int state; bool model; };
    Lane L[kLanes];
    size_t next = 0, active = 0;
    auto admit = [&](Lane& z) -> bool {
      while (next < m) {
        const size_t i = next++;
        const uint32_t k = keys[i];
        if (k < A_[0] || k > A_[n_ - 1]) { out[i] = -1; continue; }
        z.k = k; z.idx = i;
        setup(z);
        z.state = 1;
        zbi::prefetch(A_ + z.lo + z.len / 2);
        return true;
      }
      z.state = 0; return false;
    };
    for (int j = 0; j < kLanes; ++j) if (admit(L[j])) ++active;
    while (active) {
      for (int j = 0; j < kLanes; ++j) {
        Lane& z = L[j];
        if (!z.state) continue;
        if (z.len > 0) {                                // one lower_bound step
          const uint64_t half = z.len >> 1;
          if (A_[z.lo + half] < z.k) { z.lo += half + 1; z.len -= half + 1; } else z.len = half;
          if (z.len > 0) zbi::prefetch(A_ + z.lo + (z.len >> 1));
          continue;
        }
        uint64_t lb = z.lo;
        if (z.model) {
          if (lb == z.whi + 1 && lb < n_ && A_[lb] < z.k) lb = gallop_right(z.k, z.whi);
          else if (lb == z.wlo && z.wlo > 0 && A_[z.wlo - 1] >= z.k) lb = gallop_left(z.k, z.wlo);
        }
        out[z.idx] = (lb < n_ && A_[lb] == z.k) ? (int64_t)lb : -1;
        if (!admit(z)) --active;
      }
    }
  }
  uint64_t models_built() const { uint64_t c = 0; for (auto& m : models_) c += m.built; return c; }

 private:
  struct Model {
    bool built = false;
    uint32_t kmin = 0, shift = 0;
    std::vector<uint32_t> table;                 // radix table
    std::vector<uint32_t> skey;                  // spline keys
    std::vector<uint64_t> spos;                  // spline positions (global)
  };
  uint64_t chunk_of(uint32_t k) const {
    // last chunk whose first key is < k (lower_bound(k) lies in [start, next start])
    const uint64_t c = (uint64_t)(std::lower_bound(first_.begin(), first_.end(), k) - first_.begin());
    return c ? c - 1 : 0;
  }
  template <class Lane> void setup(Lane& z) {
    const uint32_t k = z.k;
    const uint64_t c = chunk_of(k);
    const uint64_t cs = c * kChunk, ce = std::min(n_, cs + kChunk + 1);   // include next chunk's first row
    const Model& md = models_[c];
    z.model = md.built;
    if (!md.built) { z.lo = cs; z.len = ce - cs; return; }
    uint64_t p;                                     // radix table -> spline segment -> interpolation
    if (k <= md.skey.front()) p = md.spos.front();
    else if (k >= md.skey.back()) p = md.spos.back();
    else {
      const uint64_t pre = (uint64_t)(k - md.kmin) >> md.shift;
      const uint32_t b = md.table[pre], e = md.table[pre + 1];
      const uint32_t* it = std::lower_bound(md.skey.data() + b, md.skey.data() + std::min<uint64_t>(e + 1, md.skey.size()), k);
      const size_t i = (size_t)(it - md.skey.data());
      const double x0 = md.skey[i - 1], x1 = md.skey[i];
      const double y0 = (double)md.spos[i - 1], y1 = (double)md.spos[i];
      p = (uint64_t)(y0 + (k - x0) * (y1 - y0) / (x1 - x0));
    }
    z.wlo = p > cs + kWin ? p - kWin : cs;
    z.whi = std::min(ce - 1, p + kWin);
    z.lo = z.wlo; z.len = z.whi - z.wlo + 1;        // lower_bound over [wlo, whi+1)
  }
  uint64_t gallop_right(uint32_t k, uint64_t from) const {   // A[from] < k
    uint64_t a = from, step = kWin, b = std::min(n_ - 1, from + step);
    while (A_[b] < k && b < n_ - 1) { a = b; step <<= 1; b = std::min(n_ - 1, b + step); }
    return (uint64_t)(std::lower_bound(A_ + a, A_ + b + 1, k) - A_);
  }
  uint64_t gallop_left(uint32_t k, uint64_t from) const {    // A[from-1] >= k
    uint64_t b = from, step = kWin, a = from > step ? from - step : 0;
    while (a > 0 && A_[a] >= k) { b = a; step <<= 1; a = a > step ? a - step : 0; }
    return (uint64_t)(std::lower_bound(A_ + a, A_ + b, k) - A_);
  }
  void build_model(uint64_t c) {
    Model& md = models_[c];
    const uint64_t cs = c * kChunk, ce = std::min(n_, cs + kChunk);
    // greedy spline corridor over every 8th row (error kErr in positions)
    std::vector<uint32_t> xs; std::vector<uint64_t> ys;
    for (uint64_t i = cs; i < ce; i += kSample) {
      const uint32_t x = A_[i];
      if (!xs.empty() && x == xs.back()) continue;          // keep first occurrence
      xs.push_back(x); ys.push_back(i);
    }
    if (xs.back() != A_[ce - 1]) { xs.push_back(A_[ce - 1]); ys.push_back(ce - 1); }
    auto cross = [](double ax, double ay, double bx, double by) { return ax * by - ay * bx; };
    md.skey.clear(); md.spos.clear();
    md.skey.push_back(xs[0]); md.spos.push_back(ys[0]);
    if (xs.size() > 1) {
      double ux = 0, uy = 0, lx = 0, ly = 0;  // corridor limits relative to the last knot
      size_t prev = 0; bool fresh = true;
      for (size_t i = 1; i < xs.size(); ++i) {
        const double bx = md.skey.back(), by = (double)md.spos.back();
        const double dx = (double)xs[i] - bx, dy = (double)ys[i] - by;
        if (fresh) { ux = dx; uy = dy + kErr; lx = dx; ly = dy - kErr; fresh = false; prev = i; continue; }
        // outside the corridor: point above upper or below lower slope
        if (cross(ux, uy, dx, dy) > 0 || cross(lx, ly, dx, dy) < 0) {
          md.skey.push_back(xs[prev]); md.spos.push_back(ys[prev]);
          const double nbx = xs[prev], nby = (double)ys[prev];
          const double ndx = (double)xs[i] - nbx, ndy = (double)ys[i] - nby;
          ux = ndx; uy = ndy + kErr; lx = ndx; ly = ndy - kErr;
        } else {
          if (cross(ux, uy, dx, dy + kErr) < 0) { ux = dx; uy = dy + kErr; }
          if (cross(lx, ly, dx, dy - kErr) > 0) { lx = dx; ly = dy - kErr; }
        }
        prev = i;
      }
      if (md.skey.back() != xs.back()) { md.skey.push_back(xs.back()); md.spos.push_back(ys.back()); }
    }
    // radix table over [kmin, kmax]
    md.kmin = md.skey.front();
    const uint64_t range = (uint64_t)md.skey.back() - md.kmin + 1;
    int bits = 0; while ((1ull << bits) < range) ++bits;
    md.shift = bits > kRadixBits ? (uint32_t)(bits - kRadixBits) : 0;
    const uint64_t T = ((range - 1) >> md.shift) + 2;
    md.table.assign(T + 1, 0);
    size_t si = 0;
    for (uint64_t pre = 0; pre <= T; ++pre) {       // table[pre] = first spline idx with prefix >= pre
      while (si < md.skey.size() && ((uint64_t)(md.skey[si] - md.kmin) >> md.shift) < pre) ++si;
      md.table[pre] = (uint32_t)si;
    }
    md.built = true;
  }
  FullPass d_;
  const uint32_t* A_ = nullptr;
  uint64_t n_ = 0, nchunks_ = 0;
  std::vector<uint32_t> first_, counts_;
  std::vector<Model> models_;
};

}  // namespace base
