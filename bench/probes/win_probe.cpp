// win_probe: window shapes for the sampled model (ZBI v3 tier 3b, REPORT §7.4), batched and one at a time.
//   win_probe DATA HITFILE MISSFILE PER_CLASS REPS        (Linux: mmap; HITFILE/MISSFILE in the R8 query format
//                                                           [u64 n][(u32 key, i64 answer) x n], e.g. from zbi_r8bench gen)
// The model is built as in include/zbi.hpp (a key every 256, radix table over the samples); only the window
// around the interpolated position p inside the exact 256-key bracket differs:
//   S=0: 32 keys at p-16 (unaligned, ~2.94 lines), a miss bisects the bracket at once   (first v3 draft)
//   S=1: 32 keys at p-16, a miss looks at the adjacent line (deferred), then bisects
//   S=4: 16 keys at p-8  (unaligned, ~1.94 lines), deferred adjacent line
//   S=3: the one aligned cache line holding p, deferred adjacent line                    (v3)
//   (S=2, 5, 6, 7 are other variants tried during development; main() does not run them.)
// Prints ns per query, the share of queries that needed the adjacent line ("deferred") or a bisection, and the
// number of wrong answers ("bad", checked against the answers stored in the query files).
// Build: g++ -O2 -std=c++17 bench/probes/win_probe.cpp -o build/win_probe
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

struct Sam {
  const uint32_t* A; uint64_t n; uint32_t A0, An;
  std::vector<uint32_t> K, R; uint64_t mul = 0, J = 0; int rb = 0;
  uint64_t deferred = 0, bisected = 0;
  void build() {
    J = ((n - 1) >> 8) + 1;
    K.resize(J + 2);
    for (uint64_t j = 0; j < J; ++j) { pf(A + std::min<uint64_t>(n - 1, (j + 64) << 8)); K[j] = A[j << 8]; }
    K[J] = An; K[J + 1] = An;
    rb = 8; while (rb < 24 && (1ull << rb) < J) ++rb;
    const uint64_t ns = 1ull << rb; R.assign(ns + 2, 0);
    mul = (ns << 32) / ((uint64_t)An - A0 + 1);
    uint64_t j = 0;
    for (uint64_t t = 0; t <= ns; ++t) { while (j <= J && slot(K[j]) < t) ++j; R[t] = (uint32_t)j; }
    R[ns + 1] = (uint32_t)(J + 1);
  }
  uint32_t slot(uint32_t x) const { return (uint32_t)(((uint64_t)(x - A0) * mul) >> 32); }
  uint64_t below(uint32_t k, uint64_t j, uint64_t r1) const {
    if (r1 - j > 4) { uint64_t len = r1 - j; while (len > 1) { const uint64_t h = len >> 1; if (K[j + h] < k) { j += h; len -= h; } else len = h; } return j; }
    while (j + 1 < r1 && K[j + 1] < k) ++j;
    return j;
  }
  // bracket: A[lo-1] < k <= A[hi]; returns p (interpolated lb)
  uint64_t interp(uint32_t k, uint64_t s, uint64_t& lo, uint64_t& hi) const {
    const uint64_t pL = s << 8, pR = std::min<uint64_t>((s + 1) << 8, n - 1);
    lo = pL + 1; hi = pR;
    return pL + ((uint64_t)(k - K[s]) * (pR - pL)) / (uint64_t)(K[s + 1] - K[s]);
  }
  uint64_t interp_d(uint32_t k, uint64_t s, uint64_t& lo, uint64_t& hi) const {
    const uint64_t pL = s << 8, pR = std::min<uint64_t>((s + 1) << 8, n - 1);
    lo = pL + 1; hi = pR;
    return pL + (uint64_t)((double)(k - K[s]) * (double)(pR - pL) / (double)(K[s + 1] - K[s]));
  }
  int64_t bis(uint32_t k, uint64_t L, uint64_t H) {    // lb in [L, H], A[H] >= k
    ++bisected;
    while (L < H) { const uint64_t mid = L + ((H - L) >> 1); if (A[mid] < k) L = mid + 1; else H = mid; }
    return A[L] == k ? (int64_t)L : -1;
  }
  template <int S> uint64_t wstart(uint64_t p) const {
    if (S == 5) { const uint64_t P2 = (p + 2) >> 5; uint64_t ws = P2 * 32 >= 2 ? P2 * 32 - 2 : 0; return std::min(ws, n - 32); }
    if (S == 6) { const uint64_t L = (p + 2) >> 4; uint64_t ws = L * 16 >= 2 ? L * 16 - 2 : 0; return std::min(ws, n - 16); }
    if (S == 7) { const uint64_t L = (p + 2) >> 4, o = (p + 2) & 15; uint64_t L0 = (o <= 3 && L) ? L - 1 : L;
                  uint64_t ws = L0 * 16 >= 2 ? L0 * 16 - 2 : 0; return std::min(ws, n - 32); }
    if (S == 0 || S == 1) { uint64_t ws = p > 16 ? p - 16 : 0; return std::min(ws, n - 32); }
    if (S == 2) { const uint64_t L = (p + 2) >> 4, o = (p + 2) & 15; const uint64_t L0 = (o < 8 && L) ? L - 1 : L;
                  uint64_t ws = L0 * 16 >= 2 ? L0 * 16 - 2 : 0; return std::min(ws, n - 32); }
    if (S == 3) { const uint64_t L = (p + 2) >> 4; uint64_t ws = L * 16 >= 2 ? L * 16 - 2 : 0; return std::min(ws, n - 16); }
    uint64_t ws = p > 8 ? p - 8 : 0; return std::min(ws, n - 16);
  }
  template <int S> static constexpr uint64_t W() { return (S <= 2 || S == 5) ? 32 : 16; }
  template <int S> uint32_t cnt(const uint32_t* w, uint32_t k) const { return W<S>() == 32 ? lt16(w, k) + lt16(w + 16, k) : lt16(w, k); }
  // S=7: window width per query
  uint64_t w7(uint64_t p) const { const uint64_t o = (p + 2) & 15; return (o <= 3 || o >= 12) ? 32 : 16; }
  // resolve a window: 0 = answered (r set), -1 = go left (lb in [lo, ws]), +1 = go right (lb in [ws+W, hi])
  template <int S> int resolve(uint32_t k, uint64_t lo, uint64_t hi, uint64_t ws, uint64_t w, int64_t& r) const {
    const uint32_t c = (w == 32) ? lt16(A + ws, k) + lt16(A + ws + 16, k) : lt16(A + ws, k);
    if (c == 0 && ws > lo) return -1;
    if (c == w && ws + w < hi) return 1;
    const uint64_t lb = ws + c; r = A[lb] == k ? (int64_t)lb : -1; return 0;
  }
  // second chance: one 16-key line next to the window
  int64_t second(uint32_t k, uint64_t lo, uint64_t hi, uint64_t ws, uint64_t w, int dir) {
    if (dir < 0) {        // lb in [lo, ws]; scan [w2, w2+16) with w2 = max(lo, ws-16)
      const uint64_t w2 = ws >= lo + 16 ? ws - 16 : lo;
      const uint32_t c = lt16(A + w2, k);
      if (c == 0 && w2 > lo) return bis(k, lo, w2);
      const uint64_t lb = w2 + c; return A[lb] == k ? (int64_t)lb : -1;
    }
    uint64_t w2 = ws + w; if (w2 + 16 > n) w2 = n - 16;   // lb in [ws+w, hi]
    const uint32_t c = lt16(A + w2, k);
    if (c == 16 && w2 + 16 < hi) return bis(k, w2 + 16, hi);
    const uint64_t lb = w2 + c; return A[lb] == k ? (int64_t)lb : -1;
  }
  template <int S> void batch(const uint32_t* keys, int64_t* out, size_t m) {
    constexpr int G = 64;
    uint32_t idx[G], tv[G]; uint64_t jv[G], r1v[G], lov[G], hiv[G], wsv[G], wv[G]; int dv[G]; uint32_t dl[G];
    for (size_t g0 = 0; g0 < m; g0 += G) {
      const uint32_t g = (uint32_t)std::min<size_t>(G, m - g0);
      const uint32_t* gk = keys + g0; int64_t* go = out + g0; uint32_t np = 0;
      for (uint32_t i = 0; i < g; ++i) {
        const uint32_t k = gk[i];
        if ((uint32_t)(k - A0) > (uint32_t)(An - A0)) { go[i] = -1; continue; }
        if (k == A0) { go[i] = 0; continue; }
        tv[np] = slot(k); idx[np] = i; pf(&R[tv[np]]); ++np;
      }
      for (uint32_t j = 0; j < np; ++j) { const uint64_t r0 = R[tv[j]]; r1v[j] = R[tv[j] + 1]; jv[j] = r0 ? r0 - 1 : 0; pf(&K[jv[j]]); }
      for (uint32_t j = 0; j < np; ++j) {
        const uint32_t k = gk[idx[j]]; uint64_t lo, hi;
        const uint64_t p = S == 6 ? interp_d(k, below(k, jv[j], r1v[j]), lo, hi) : interp(k, below(k, jv[j], r1v[j]), lo, hi);
        const uint64_t ws = wstart<S>(p), w = S == 7 ? w7(p) : W<S>();
        lov[j] = lo; hiv[j] = hi; wsv[j] = ws; wv[j] = w;
        pf(A + ws); if (w == 32) { pf(A + ws + 16); pf(A + ws + 31); } else pf(A + ws + 15);
      }
      uint32_t nd = 0;
      for (uint32_t j = 0; j < np; ++j) {
        const uint32_t k = gk[idx[j]]; int64_t r = -1;
        const int d = resolve<S>(k, lov[j], hiv[j], wsv[j], wv[j], r);
        if (!d) { go[idx[j]] = r; continue; }
        if (S == 0) { go[idx[j]] = d < 0 ? bis(k, lov[j], wsv[j]) : bis(k, wsv[j] + wv[j], hiv[j]); continue; }
        dl[nd] = j; dv[nd] = d; ++nd;
        if (d < 0) { const uint64_t w2 = wsv[j] >= lov[j] + 16 ? wsv[j] - 16 : lov[j]; pf(A + w2); pf(A + w2 + 15); }
        else { uint64_t w2 = wsv[j] + wv[j]; if (w2 + 16 > n) w2 = n - 16; pf(A + w2); pf(A + w2 + 15); }
      }
      deferred += nd;
      for (uint32_t q = 0; q < nd; ++q) { const uint32_t j = dl[q];
        go[idx[j]] = second(gk[idx[j]], lov[j], hiv[j], wsv[j], wv[j], dv[q]); }
    }
  }
  template <int S> int64_t one(uint32_t k) {
    if ((uint32_t)(k - A0) > (uint32_t)(An - A0)) return -1;
    if (k == A0) return 0;
    const uint32_t t = slot(k); const uint64_t r0 = R[t];
    uint64_t lo, hi; const uint64_t s0 = below(k, r0 ? r0 - 1 : 0, R[t + 1]);
    const uint64_t p = S == 6 ? interp_d(k, s0, lo, hi) : interp(k, s0, lo, hi);
    const uint64_t ws = wstart<S>(p), w = S == 7 ? w7(p) : W<S>(); int64_t r = -1;
    const int d = resolve<S>(k, lo, hi, ws, w, r);
    if (!d) return r;
    ++deferred;
    if (S == 0) return d < 0 ? bis(k, lo, ws) : bis(k, ws + w, hi);
    return second(k, lo, hi, ws, w, d);
  }
};

static std::vector<uint8_t> slurp(const char* p) { FILE* f = fopen(p, "rb"); fseek(f, 0, SEEK_END); long s = ftell(f); fseek(f, 0, SEEK_SET); std::vector<uint8_t> b(s); if (fread(b.data(), 1, s, f) != (size_t)s) exit(3); fclose(f); return b; }

int main(int argc, char** argv) {
  if (argc < 6) { fprintf(stderr, "usage\n"); return 2; }
  const uint64_t per = strtoull(argv[4], 0, 10); const int reps = atoi(argv[5]);
  int fd = open(argv[1], O_RDONLY); struct stat sb; fstat(fd, &sb);
  const uint8_t* base = (const uint8_t*)mmap(nullptr, sb.st_size, PROT_READ, MAP_SHARED, fd, 0);
  Sam s; s.n = *(const uint64_t*)base; s.A = (const uint32_t*)(base + 8); s.A0 = s.A[0]; s.An = s.A[s.n - 1];
  double t0 = now_ns(); s.build(); double t1 = now_ns();
  printf("build %.1f ms  J=%llu rb=%d\n", (t1 - t0) / 1e6, (unsigned long long)s.J, s.rb);
  std::vector<uint32_t> keys; std::vector<int64_t> want;
  for (int f = 2; f <= 3; ++f) { auto b = slurp(argv[f]); for (uint64_t i = 0; i < per; ++i) { uint32_t k; int64_t a; memcpy(&k, b.data() + 8 + 12 * i, 4); memcpy(&a, b.data() + 8 + 12 * i + 4, 8); keys.push_back(k); want.push_back(a); } }
  const size_t m = keys.size(); std::vector<int64_t> out(m);
  auto runb = [&](auto tag) {
    constexpr int S = decltype(tag)::value;
    s.deferred = s.bisected = 0; std::fill(out.begin(), out.end(), -7);
    const double a = now_ns();
    for (size_t o = 0; o < m; o += 65536) s.batch<S>(keys.data() + o, out.data() + o, std::min<size_t>(65536, m - o));
    const double b = now_ns();
    uint64_t bad = 0; for (size_t i = 0; i < m; ++i) bad += out[i] != want[i];
    printf("batch  S=%d  %6.2f ns/q  deferred %5.2f%%  bisected %5.2f%%  bad %llu\n", S, (b - a) / m, 100.0 * s.deferred / m, 100.0 * s.bisected / m, (unsigned long long)bad);
  };
  auto runs = [&](auto tag) {
    constexpr int S = decltype(tag)::value;
    s.deferred = s.bisected = 0; std::fill(out.begin(), out.end(), -7);
    const double a = now_ns();
    for (size_t i = 0; i < m; ++i) out[i] = s.one<S>(keys[i]);
    const double b = now_ns();
    uint64_t bad = 0; for (size_t i = 0; i < m; ++i) bad += out[i] != want[i];
    printf("single S=%d  %6.2f ns/q  deferred %5.2f%%  bisected %5.2f%%  bad %llu\n", S, (b - a) / m, 100.0 * s.deferred / m, 100.0 * s.bisected / m, (unsigned long long)bad);
  };
  for (int r = 0; r < reps; ++r) {
    runb(std::integral_constant<int, 0>()); runb(std::integral_constant<int, 1>());
    runb(std::integral_constant<int, 4>()); runb(std::integral_constant<int, 3>());
    runs(std::integral_constant<int, 0>()); runs(std::integral_constant<int, 1>());
    runs(std::integral_constant<int, 4>()); runs(std::integral_constant<int, 3>());
  }
  return 0;
}
