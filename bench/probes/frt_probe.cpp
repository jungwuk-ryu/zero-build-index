// frt_probe: the fine radix table (tier 4: 2^r slots, <= 48 keys per slot on average) with the v2 window
// (16 keys at p-8, bisect the slot on a miss) against the v3 batch window (the one aligned cache line holding p,
// then the adjacent line only when its comparison says so).  REPORT §7.4.
//   frt_probe DATA HITFILE MISSFILE PER_CLASS REPS        (Linux: mmap; R8 query format, as for win_probe)
// Prints ns per query for batches of 65,536 ("batch v2", "batch v3") and one at a time ("single v2", "single v3"),
// the share of queries that needed the adjacent line ("deferred") or a bisection, and wrong answers ("bad").
// Build: g++ -O2 -std=c++17 bench/probes/frt_probe.cpp -o build/frt_probe
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <immintrin.h>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>
static double now_ns() { return (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static inline uint32_t lt16(const uint32_t* w, uint32_t k) {
  const __m128i bias = _mm_set1_epi32((int)0x80000000u), kb = _mm_set1_epi32((int)(k ^ 0x80000000u));
  const __m128i c0 = _mm_cmpgt_epi32(kb, _mm_xor_si128(_mm_loadu_si128((const __m128i*)w), bias));
  const __m128i c1 = _mm_cmpgt_epi32(kb, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(w + 4)), bias));
  const __m128i c2 = _mm_cmpgt_epi32(kb, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(w + 8)), bias));
  const __m128i c3 = _mm_cmpgt_epi32(kb, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(w + 12)), bias));
  const uint32_t m = (uint32_t)_mm_movemask_epi8(_mm_packs_epi16(_mm_packs_epi32(c0, c1), _mm_packs_epi32(c2, c3)));
  return (uint32_t)__builtin_popcount(m);
}
static inline void pf(const void* p) { _mm_prefetch((const char*)p, _MM_HINT_T0); }
struct Frt {
  const uint32_t* A; uint64_t n; uint32_t A0, An; int bits = 6; uint64_t fmul = 0, soff = 0; std::vector<uint32_t> P;
  uint64_t deferred = 0, bisected = 0;
  uint32_t fslot(uint32_t x) const { return (uint32_t)(((uint64_t)(x - A0) * fmul) >> 32); }
  void build() {
    while (bits < 24 && (n >> bits) > 48) ++bits;
    const uint64_t ns = 1ull << bits; P.assign(ns + 2, 0);
    fmul = (ns << 32) / ((uint64_t)An - A0 + 1);
    const uint64_t step0 = std::max<uint64_t>(1, n >> bits); uint64_t p = 0;
    for (uint64_t s = 1; s < ns; ++s) {
      pf(A + std::min(n - 1, p + 2048));
      uint64_t lo = p, hi = p, step = step0;
      while (hi < n && fslot(A[hi]) < s) { lo = hi + 1; hi += step; step <<= 1; }
      if (hi > n) hi = n;
      while (lo < hi) { const uint64_t mid = (lo + hi) >> 1; if (fslot(A[mid]) < s) lo = mid + 1; else hi = mid; }
      P[s] = (uint32_t)lo; p = lo;
    }
    P[ns] = P[ns + 1] = (uint32_t)n;
    soff = ((uintptr_t)A >> 2) & 15;
  }
  int64_t bis(uint32_t k, uint64_t L, uint64_t H) {   // lb in [L, H], A[H] >= k
    ++bisected;
    while (L < H) { const uint64_t mid = L + ((H - L) >> 1); if (A[mid] < k) L = mid + 1; else H = mid; }
    return A[L] == k ? (int64_t)L : -1;
  }
  // v2: window 16 keys at p - 8, bisect the slot on a miss
  int64_t slow2(uint32_t k, uint64_t lo, uint64_t hi) {
    ++bisected; uint64_t L = lo, len = hi - lo;
    while (len) { const uint64_t h = len >> 1; if (A[L + h] < k) { L += h + 1; len -= h + 1; } else len = h; }
    return (L < hi && A[L] == k) ? (int64_t)L : -1;
  }
  int64_t one_v2(uint32_t k) {
    const uint64_t x = (uint64_t)(k - A0) * fmul; const uint32_t s = (uint32_t)(x >> 32), frac = (uint32_t)x;
    const uint32_t lo = P[s], hi = P[s + 1];
    const uint64_t ws = (uint64_t)lo + (((uint64_t)frac * (hi - lo)) >> 32) - 8;
    if (ws > n - 16) return slow2(k, lo, hi);
    const uint32_t bad = (uint32_t)(ws > lo) | ((uint32_t)(ws + 16 < hi) << 16);
    const uint32_t* w = A + ws; const uint32_t cnt = lt16(w, k);
    if ((bad >> cnt) & 1) return slow2(k, lo, hi);
    return w[cnt & 15] == k ? (int64_t)(ws + cnt) : -1;
  }
  // one line: bracket lb in [lo, hi'] with hi' = min(P[s+1], n-1)
  uint64_t line(uint32_t k, uint64_t& lo, uint64_t& hi) const {
    const uint64_t x = (uint64_t)(k - A0) * fmul; const uint32_t s = (uint32_t)(x >> 32), frac = (uint32_t)x;
    lo = P[s]; const uint64_t h = P[s + 1]; hi = h < n ? h : n - 1;
    const uint64_t p = lo + (((uint64_t)frac * (h - lo)) >> 32);
    const uint64_t L = ((p + soff) >> 4) << 4; const uint64_t ws = L > soff ? L - soff : 0;
    return ws < n - 16 ? ws : n - 16;
  }
  int answer(uint32_t k, uint64_t lo, uint64_t hi, uint64_t ws, int64_t& r) const {
    const uint32_t c = lt16(A + ws, k);
    if (c == 0 && ws > lo) return -1;
    if (c == 16 && ws + 16 < hi) return 1;
    const uint64_t lb = ws + c; r = A[lb] == k ? (int64_t)lb : -1; return 0;
  }
  uint64_t next(uint64_t lo, uint64_t ws, int d) const { if (d < 0) return ws >= lo + 16 ? ws - 16 : lo; return ws + 32 <= n ? ws + 16 : n - 16; }
  int64_t second(uint32_t k, uint64_t lo, uint64_t hi, uint64_t ws, int d) {
    ++deferred; const uint64_t w = next(lo, ws, d); const uint32_t c = lt16(A + w, k);
    if (d < 0 && c == 0 && w > lo) return bis(k, lo, w);
    if (d > 0 && c == 16 && w + 16 < hi) return bis(k, w + 16, hi);
    const uint64_t lb = w + c; return A[lb] == k ? (int64_t)lb : -1;
  }
  int64_t one_v3(uint32_t k) {
    uint64_t lo, hi; int64_t r = -1; const uint64_t ws = line(k, lo, hi);
    const int d = answer(k, lo, hi, ws, r); return d ? second(k, lo, hi, ws, d) : r;
  }
  template <int V> void batch(const uint32_t* keys, int64_t* out, size_t m) {
    constexpr int G = 64; uint32_t idx[G], sv[G], fv[G], dq[G]; int8_t dv[G]; uint64_t lov[G], hiv[G], wsv[G];
    for (size_t g0 = 0; g0 < m; g0 += G) {
      const uint32_t g = (uint32_t)std::min<size_t>(G, m - g0); const uint32_t* gk = keys + g0; int64_t* go = out + g0; uint32_t np = 0;
      for (uint32_t i = 0; i < g; ++i) {
        const uint32_t k = gk[i];
        if ((uint32_t)(k - A0) > (uint32_t)(An - A0)) { go[i] = -1; continue; }
        const uint64_t x = (uint64_t)(k - A0) * fmul; sv[np] = (uint32_t)(x >> 32); fv[np] = (uint32_t)x; idx[np] = i; pf(&P[sv[np]]); ++np;
      }
      if (V == 2) {
        for (uint32_t j = 0; j < np; ++j) { const uint32_t lo = P[sv[j]], hi = P[sv[j] + 1];
          lov[j] = lo; hiv[j] = hi; wsv[j] = (uint64_t)lo + (((uint64_t)fv[j] * (hi - lo)) >> 32) - 8; pf(A + wsv[j]); pf(A + wsv[j] + 15); }
        for (uint32_t j = 0; j < np; ++j) {
          const uint32_t k = gk[idx[j]]; const uint64_t ws = wsv[j], lo = lov[j], hi = hiv[j];
          if (ws > n - 16) { go[idx[j]] = slow2(k, lo, hi); continue; }
          const uint32_t bad = (uint32_t)(ws > lo) | ((uint32_t)(ws + 16 < hi) << 16);
          const uint32_t* w = A + ws; const uint32_t cnt = lt16(w, k);
          if ((bad >> cnt) & 1) { go[idx[j]] = slow2(k, lo, hi); continue; }
          go[idx[j]] = w[cnt & 15] == k ? (int64_t)(ws + cnt) : -1;
        }
      } else {
        for (uint32_t j = 0; j < np; ++j) {
          const uint64_t lo = P[sv[j]], h = P[sv[j] + 1]; lov[j] = lo; hiv[j] = h < n ? h : n - 1;
          const uint64_t p = lo + (((uint64_t)fv[j] * (h - lo)) >> 32);
          const uint64_t L = ((p + soff) >> 4) << 4; uint64_t ws = L > soff ? L - soff : 0; if (ws > n - 16) ws = n - 16;
          wsv[j] = ws; pf(A + ws); if ((ws + soff) & 15) pf(A + ws + 15);
        }
        uint32_t nd = 0;
        for (uint32_t j = 0; j < np; ++j) { int64_t r = -1; const int d = answer(gk[idx[j]], lov[j], hiv[j], wsv[j], r);
          if (!d) { go[idx[j]] = r; continue; }
          dq[nd] = j; dv[nd] = (int8_t)d; ++nd; const uint64_t w = next(lov[j], wsv[j], d); pf(A + w); if ((w + soff) & 15) pf(A + w + 15); }
        for (uint32_t q = 0; q < nd; ++q) { const uint32_t j = dq[q]; go[idx[j]] = second(gk[idx[j]], lov[j], hiv[j], wsv[j], dv[q]); }
      }
    }
  }
};
int main(int argc, char** argv) {
  const uint64_t per = strtoull(argv[4], 0, 10); const int reps = atoi(argv[5]);
  int fd = open(argv[1], O_RDONLY); struct stat sb; fstat(fd, &sb);
  const uint8_t* base = (const uint8_t*)mmap(nullptr, sb.st_size, PROT_READ, MAP_SHARED, fd, 0);
  Frt f; f.n = *(const uint64_t*)base; f.A = (const uint32_t*)(base + 8); f.A0 = f.A[0]; f.An = f.A[f.n - 1];
  double t0 = now_ns(); f.build(); double t1 = now_ns();
  printf("build %.1f ms bits=%d\n", (t1 - t0) / 1e6, f.bits);
  std::vector<uint32_t> keys; std::vector<int64_t> want;
  for (int a = 2; a <= 3; ++a) { FILE* q = fopen(argv[a], "rb"); std::vector<uint8_t> b(8 + 12 * per); if (fread(b.data(), 1, b.size(), q) != b.size()) return 4; fclose(q);
    for (uint64_t i = 0; i < per; ++i) { uint32_t k; int64_t x; memcpy(&k, b.data() + 8 + 12 * i, 4); memcpy(&x, b.data() + 8 + 12 * i + 4, 8); keys.push_back(k); want.push_back(x); } }
  const size_t m = keys.size(); std::vector<int64_t> out(m);
  auto check = [&](const char* tag, double a, double b) { uint64_t bad = 0; for (size_t i = 0; i < m; ++i) bad += out[i] != want[i];
    printf("%-10s %6.2f ns/q  deferred %5.2f%%  bisected %5.2f%%  bad %llu\n", tag, (b - a) / m, 100.0 * f.deferred / m, 100.0 * f.bisected / m, (unsigned long long)bad); };
  for (int r = 0; r < reps; ++r) {
    double a, b;
    f.deferred = f.bisected = 0; a = now_ns(); for (size_t o = 0; o < m; o += 65536) f.batch<2>(keys.data() + o, out.data() + o, std::min<size_t>(65536, m - o)); b = now_ns(); check("batch v2", a, b);
    f.deferred = f.bisected = 0; a = now_ns(); for (size_t o = 0; o < m; o += 65536) f.batch<3>(keys.data() + o, out.data() + o, std::min<size_t>(65536, m - o)); b = now_ns(); check("batch v3", a, b);
    f.deferred = f.bisected = 0; a = now_ns(); for (size_t i = 0; i < m; ++i) out[i] = f.one_v2(keys[i]); b = now_ns(); check("single v2", a, b);
    f.deferred = f.bisected = 0; a = now_ns(); for (size_t i = 0; i < m; ++i) out[i] = f.one_v3(keys[i]); b = now_ns(); check("single v3", a, b);
  }
  return 0;
}
