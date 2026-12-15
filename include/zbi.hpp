// =============================================================================
//  ZBI — Zero-Build Index  (제로-빌드 자기정제 보간 인덱스)
//
//  A lazily-materialised learned index over a sorted SOSD key file.
//
//   * Build  : O(1).  Open the file and read three words: n, A[0], A[n-1].
//              The two endpoints already form a valid 2-knot linear model.
//              Nothing is copied, scanned, sorted or verified up front.
//   * Model  : every data access yields exact knots (pos, A[pos]).  Knots are
//              kept in a radix directory of up to 2^18 slots with a 3-level
//              64-ary occupancy bitmap (O(1) predecessor / successor), so the model
//              converges to a RadixSpline-like index only where queries go.
//   * Search : interpolation inside the tightest known knot bracket, with the
//              read/probe width sized by the model's own error estimate
//              (binomial bridge: sigma = sqrt(a*b/span)), then a branchless
//              lower_bound over the few keys that remain.
//   * Answer : certified by the data itself (A[lb-1] < k <= A[lb]); the model
//              only changes speed, never correctness.
//   * One structure for dense and sparse.  Dense is the degenerate case where
//              the 2-knot model is exact: a present key costs one 64-byte read,
//              an out-of-range key costs no data access at all.
//
//  Access: rent or buy per 64 KiB block, with optional global models.
//  A bounded sample of the first requests measures the cost of renting
//  and the coverage of a mapping. Wide coverage can repay mapping early.
//    rent   positioned read (pread / ReadFile) of a small window: no page
//           fault, nothing kept.  Every block starts here.
//    buy    after ~8 reads' worth of demand the block is read through a
//           read-only file mapping: group-prefetched first probes (64
//           queries per round), then 16 interleaved queries with software
//           prefetch for the rest (memory-level parallelism).
//    certify  after 256 more queries the block is scanned once; if its
//           keys are consecutive integers it is answered by arithmetic from
//           then on, with no data access.  Adjacent certified blocks merge
//           into one run answered by a subtraction and a comparison.
//           Sparse blocks fail at their first cache line.
//    anchors  once mapping pays, one first key per 64 KiB block gives
//           an exact bracket. A second prediction corrects the first
//           from the error at the edge of the observed cache line.
//    samples  a denser directory brackets queries within 256 keys.
//    table  (global) once the queries that still needed probing have paid
//           for it, one sweep of the file builds a fine radix table:
//           P[s] = first position whose key lies in slot s of 2^r equal
//           key-space slots (r: <= 48 keys per slot; 2^22 slots = 16.8 MB for
//           n = 200M).  [P[s], P[s+1]) is an exact bracket for any data.  A
//           query is then one table word, one 16-key window at the
//           interpolated position and one SIMD comparison (SSE2 / AVX2 /
//           AVX-512F, chosen at run time); a window that misses its answer
//           (1.4% on uniform sparse 200M) bisects the bracket.
//    packed  for sustained demand, the radix leaves store exact groups of
//           low bytes copied from the keys. One 64-byte leaf holds the
//           base position, group boundaries and 56 low bytes. Unrepresented
//           groups are searched in the original mapped bracket.
//    The sampled model and both radix formats are bought only after
//    observing prediction misses. An optional declared query count moves
//    the purchase points, never the answers.
//
//  Semantics: 0-based position of the FIRST occurrence of the key, or -1.
//  Portable: Windows (ReadFile / MapViewOfFile) and POSIX (pread / mmap).
//  Single-threaded. For n = 200M, peak index storage including a live
//  sampled model during a packed build is below 371 MB (decimal).
// =============================================================================
#pragma once
#define ZBI_COVERAGE_POLICY 1
#define ZBI_PACKED_TABLE 1
#define ZBI_SAMPLED_MODEL 1   // v3: Index::set_sampled_model() exists (tier 3b)
#include <cstdint>
#include <cstddef>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <algorithm>
#include <vector>
#include <chrono>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <unistd.h>
#  include <sys/mman.h>
#  include <sys/stat.h>
#  if defined(__linux__)
#    include <sys/resource.h>
#  endif
#endif
#if defined(_MSC_VER)
#  include <intrin.h>
#  define ZBI_NOINLINE __declspec(noinline)
#  define ZBI_FORCEINLINE __forceinline
#elif defined(__GNUC__)
#  define ZBI_NOINLINE __attribute__((noinline))
#  define ZBI_FORCEINLINE inline __attribute__((always_inline))
#else
#  define ZBI_NOINLINE
#  define ZBI_FORCEINLINE inline
#endif
#if defined(__x86_64__) || defined(_M_X64)
#  include <immintrin.h>
#  if defined(__GNUC__) && !defined(_MSC_VER)
#    include <cpuid.h>
#    define ZBI_AVX2 __attribute__((target("avx2")))
#    define ZBI_AVX512 __attribute__((target("avx512f")))
#  else
#    define ZBI_AVX2
#    define ZBI_AVX512
#  endif
#  define ZBI_X86 1
#else
#  define ZBI_X86 0
#endif

namespace zbi {

// ----------------------------------------------------------------- utilities
inline int clz64(uint64_t x) {  // x != 0
#if defined(_MSC_VER)
  unsigned long i; _BitScanReverse64(&i, x); return 63 - (int)i;
#else
  return __builtin_clzll(x);
#endif
}
inline int ctz64(uint64_t x) {  // x != 0
#if defined(_MSC_VER)
  unsigned long i; _BitScanForward64(&i, x); return (int)i;
#else
  return __builtin_ctzll(x);
#endif
}
inline void prefetch(const void* p) {
#if ZBI_X86
  _mm_prefetch((const char*)p, _MM_HINT_T0);
#elif defined(__GNUC__)
  __builtin_prefetch(p);
#else
  (void)p;
#endif
}
// Zero-filled memory obtained lazily from the OS: O(1) at allocation time.
inline void* zalloc(size_t bytes) {
#if defined(_WIN32)
  return VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
  return std::calloc(1, bytes);
#endif
}
inline void zfree(void* p) {
  if (!p) return;
#if defined(_WIN32)
  VirtualFree(p, 0, MEM_RELEASE);
#else
  std::free(p);
#endif
}
// A table read at random by every query: on Linux ask for transparent huge
// pages (fewer TLB misses); elsewhere the same as zalloc.  Free with zfree.
inline void* zalloc_table(size_t bytes) {
#if !defined(_WIN32) && defined(MADV_HUGEPAGE)
  void* p = nullptr;
  if (bytes >= (4u << 20) && posix_memalign(&p, 2u << 20, bytes) == 0) {
    madvise(p, bytes, MADV_HUGEPAGE);
    std::memset(p, 0, bytes);                      // the build writes every entry anyway
    return p;
  }
#endif
  return zalloc(bytes);
}
// First index i in [0, len) with a[i] >= k, given that one exists at len-1.
inline uint32_t lower_bound_last_ge(const uint32_t* a, uint32_t len, uint32_t k) {
  uint32_t lo = 0;
  while (len > 1) {
    const uint32_t half = len >> 1;
    lo += half & (0u - (uint32_t)(a[lo + half - 1] < k));
    len -= half;
  }
  return lo;
}

// ------------------------------------------------- 16-key window comparison
// Number of the 16 sorted keys at w that are < k (0..16).  The "less" lanes
// form a prefix, so the count is the number of trailing ones of the lane
// mask.  Three equivalent kernels; the widest one the CPU supports is chosen
// at run time (one call per query: fewer instructions waiting on the cache
// miss let more independent queries overlap in the out-of-order window).
#if ZBI_X86
inline uint32_t lt16_sse2(const uint32_t* w, uint32_t k) {      // x86-64 baseline
  const __m128i bias = _mm_set1_epi32((int)0x80000000u);
  const __m128i kb = _mm_set1_epi32((int)(k ^ 0x80000000u));    // unsigned order via the sign bit
  const __m128i c0 = _mm_cmpgt_epi32(kb, _mm_xor_si128(_mm_loadu_si128((const __m128i*)w), bias));
  const __m128i c1 = _mm_cmpgt_epi32(kb, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(w + 4)), bias));
  const __m128i c2 = _mm_cmpgt_epi32(kb, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(w + 8)), bias));
  const __m128i c3 = _mm_cmpgt_epi32(kb, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(w + 12)), bias));
  const uint32_t m = (uint32_t)_mm_movemask_epi8(_mm_packs_epi16(_mm_packs_epi32(c0, c1), _mm_packs_epi32(c2, c3)));
  return (uint32_t)ctz64(~(uint64_t)m);
}
ZBI_AVX2 inline uint32_t lt16_avx2(const uint32_t* w, uint32_t k) {
  const __m256i bias = _mm256_set1_epi32((int)0x80000000u);
  const __m256i kb = _mm256_set1_epi32((int)(k ^ 0x80000000u));
  const __m256i c0 = _mm256_cmpgt_epi32(kb, _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)w), bias));
  const __m256i c1 = _mm256_cmpgt_epi32(kb, _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(w + 8)), bias));
  const uint32_t m = (uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(c0)) |
                     ((uint32_t)_mm256_movemask_ps(_mm256_castsi256_ps(c1)) << 8);
  return (uint32_t)ctz64(~(uint64_t)m);
}
ZBI_AVX512 inline uint32_t lt16_avx512(const uint32_t* w, uint32_t k) {
  const uint32_t m = (uint32_t)_mm512_cmplt_epu32_mask(_mm512_loadu_si512((const void*)w), _mm512_set1_epi32((int)k));
  return (uint32_t)ctz64(~(uint64_t)m);
}
// 0 = SSE2, 1 = AVX2, 2 = AVX-512F: what the CPU and the OS support.
inline int simd_level() {
  unsigned r[4];                                                   // eax, ebx, ecx, edx
#  if defined(_MSC_VER)
  int t[4];
  __cpuid(t, 0); if (t[0] < 7) return 0;
  __cpuid(t, 1); r[2] = (unsigned)t[2];
#  else
  if (__get_cpuid_max(0, nullptr) < 7) return 0;
  __cpuid(1, r[0], r[1], r[2], r[3]);
#  endif
  if (!((r[2] >> 27) & 1) || !((r[2] >> 28) & 1)) return 0;      // OSXSAVE, AVX
#  if defined(_MSC_VER)
  const unsigned long long xcr0 = _xgetbv(0);
  __cpuidex(t, 7, 0); r[1] = (unsigned)t[1];
#  else
  unsigned lo, hi;
  __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
  const unsigned long long xcr0 = ((unsigned long long)hi << 32) | lo;
  __cpuid_count(7, 0, r[0], r[1], r[2], r[3]);
#  endif
  if ((xcr0 & 6) != 6) return 0;                                   // XMM and YMM state
  if (((r[1] >> 16) & 1) && (xcr0 & 0xE6) == 0xE6) return 2;       // AVX-512F + opmask/ZMM state
  return ((r[1] >> 5) & 1) ? 1 : 0;                                // AVX2
}
#else
inline uint32_t lt16_sse2(const uint32_t* w, uint32_t k) {      // portable fallback
  uint32_t c = 0;
  for (int j = 0; j < 16; ++j) c += w[j] < k;
  return c;
}
inline uint32_t lt16_avx2(const uint32_t* w, uint32_t k) { return lt16_sse2(w, k); }
inline uint32_t lt16_avx512(const uint32_t* w, uint32_t k) { return lt16_sse2(w, k); }
inline int simd_level() { return 0; }
#  define ZBI_AVX2
#  define ZBI_AVX512
#endif

// ================================================================== key file
// Owns the SOSD file: header n, then n little-endian uint32 keys.
class KeyFile {
 public:
  KeyFile() = default;
  KeyFile(const KeyFile&) = delete;
  KeyFile& operator=(const KeyFile&) = delete;
  ~KeyFile() { close(); }

  bool open(const char* path, std::string* err) {
    close();
#if defined(_WIN32)
    file_ = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {  // retry the path as UTF-8
      wchar_t w[4096];
      if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 4096) > 0)
        file_ = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    }
    if (file_ == INVALID_HANDLE_VALUE) return fail(err, "cannot open file");
#else
    fd_ = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd_ < 0) return fail(err, "cannot open file");
#endif
    // Two positioned reads and nothing else: no stat call, no allocation,
    // and the buffers are members (no fresh stack or heap page).  The header
    // gives n and A[0]; then 8 bytes are asked for at the last key: a file of
    // exactly 8 + 4n bytes returns 4 of them, so the same read that fetches
    // A[n-1] also checks the length (a longer file returns 8, a shorter < 4).
    if (read_some(head_, 12, 0) != 12) return fail(err, "cannot read header");
    std::memcpy(&n_, head_, 8);
    if (n_ == 0) return fail(err, "not a SOSD uint32 file (size/header mismatch)");
    if (n_ >= (1ull << 32)) return fail(err, "header claims 2^32 or more keys (not supported, or not a SOSD uint32 file)");
    first_ = head_[2];
    if (read_some(tail_, 8, 8 + 4 * (n_ - 1)) != 4) return fail(err, "not a SOSD uint32 file (size/header mismatch)");
    last_ = tail_[0];
    bytes_ = 8 + 4 * n_;
    return true;
  }
  void close() {
    unmap();
#if defined(_WIN32)
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
#else
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
#endif
    n_ = 0;
  }
  uint64_t size() const { return n_; }
  uint32_t first() const { return first_; }
  uint32_t last() const { return last_; }

  // Positioned read of keys [i, i+cnt) — one system call.
  bool read(uint64_t i, uint32_t cnt, uint32_t* out) {
    ++reads_;
    return pread_bytes(out, 4ull * cnt, 8 + 4 * i);
  }
  uint64_t reads() const { return reads_; }

  // Lazily created read-only mapping (used by large batches only).
  const uint32_t* map(std::string* err) {
    if (keys_) return keys_;
#if defined(_WIN32)
    map_ = CreateFileMappingA(file_, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!map_) { if (err) *err = "CreateFileMapping failed"; return nullptr; }
    base_ = MapViewOfFile(map_, FILE_MAP_READ, 0, 0, 0);
    if (!base_) { if (err) *err = "MapViewOfFile failed"; CloseHandle(map_); map_ = nullptr; return nullptr; }
#else
    void* hint = nullptr;
#if defined(__linux__) && defined(MAP_ANONYMOUS)
    // A file-backed PMD mapping needs the same 2 MiB alignment as
    // offset zero. Ask the kernel for a suitable address, then pass it
    // as a non-binding hint. No existing mapping can be replaced.
    constexpr size_t huge = 2u << 20;
    if (bytes_ >= huge) {
      const size_t span = bytes_ + huge;
      void* space = mmap(nullptr, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (space != MAP_FAILED) {
        hint = reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(space) + huge - 1) & ~(huge - 1));
        munmap(space, span);
      }
    }
#endif
    base_ = mmap(hint, bytes_, PROT_READ, MAP_SHARED, fd_, 0);
    if (base_ == MAP_FAILED) { base_ = nullptr; if (err) *err = "mmap failed"; return nullptr; }
#endif
    keys_ = reinterpret_cast<const uint32_t*>(static_cast<const char*>(base_) + 8);
    return keys_;
  }
  void unmap() {
    if (!base_) return;
#if defined(_WIN32)
    UnmapViewOfFile(base_);
    if (map_) CloseHandle(map_);
    map_ = nullptr;
#else
    munmap(base_, bytes_);
#endif
    base_ = nullptr; keys_ = nullptr;
  }
  bool mapped() const { return keys_ != nullptr; }

 private:
  bool pread_bytes(void* buf, uint64_t len, uint64_t off) {
#if defined(_WIN32)
    OVERLAPPED ov; std::memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0;
    return ReadFile(file_, buf, (DWORD)len, &got, &ov) && got == len;
#else
    char* p = static_cast<char*>(buf);
    while (len) {
      const ssize_t r = ::pread(fd_, p, len, (off_t)off);
      if (r <= 0) return false;
      p += r; len -= (uint64_t)r; off += (uint64_t)r;
    }
    return true;
#endif
  }
  // Bytes read at off before the end of the file (one call: a regular file
  // returns fewer bytes than asked only at its end).
  uint64_t read_some(void* buf, uint64_t len, uint64_t off) {
#if defined(_WIN32)
    OVERLAPPED ov; std::memset(&ov, 0, sizeof ov);
    ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0;
    if (!ReadFile(file_, buf, (DWORD)len, &got, &ov)) return 0;   // ERROR_HANDLE_EOF: nothing at off
    return got;
#else
    for (;;) {
      const ssize_t r = ::pread(fd_, buf, len, (off_t)off);
      if (r >= 0) return (uint64_t)r;
      if (errno != EINTR) return 0;
    }
#endif
  }
  bool fail(std::string* err, const char* m) { if (err) *err = m; close(); return false; }

  uint64_t n_ = 0, bytes_ = 0, reads_ = 0;
  uint32_t first_ = 0, last_ = 0;
  uint32_t head_[3] = {0, 0, 0}, tail_[2] = {0, 0};   // read buffers of open()
  void* base_ = nullptr;
  const uint32_t* keys_ = nullptr;
#if defined(_WIN32)
  HANDLE file_ = INVALID_HANDLE_VALUE, map_ = nullptr;
#else
  int fd_ = -1;
#endif
};

// ============================================================ knot directory
// A radix directory over the key range [A0, An] with 2^b slots, b = 8..18
// (64^3 = 2^18 slots: exactly what a 3-level 64-ary bitmap covers).
// Slot s keeps the leftmost and rightmost exact knot (pos, key) observed with
// slot(key) == s.  slot() is monotone, so a knot in a slot left of slot(k) has
// key < k and a knot right of it has key > k: together they always form a
// valid bracket for k.  Occupancy is a 3-level 64-ary bitmap, so predecessor /
// successor of an occupied slot is O(1) (at most three word scans).
// The directory is a dynamic table: when a quarter of the slots are occupied
// it grows x4 (b += 2) and re-inserts its knots, so its memory tracks the
// number of knots actually stored (amortised O(1) per insertion).
// It is not even allocated until it holds more than kInline knots: the first
// ones live in a small sorted array inside the object (binary search), so a
// short run allocates nothing (a fresh page costs ~1 us, as much as 2 reads).
class KnotDirectory {
 public:
  static constexpr int kMinBits = 8, kMaxBits = 18;
  static constexpr uint32_t kInline = 64;
  struct Slot { uint32_t lo_pos, lo_key, hi_pos, hi_key; };

  KnotDirectory() = default;
  KnotDirectory(const KnotDirectory&) = delete;
  KnotDirectory& operator=(const KnotDirectory&) = delete;
  ~KnotDirectory() { zfree(mem_); }

  // O(1), no allocation: the table is created with the (kInline+1)-th knot.
  bool init(uint32_t A0, uint32_t An) {
    zfree(mem_); mem_ = nullptr; slots_ = nullptr;
    A0_ = A0;
    span_ = (uint64_t)An - A0 + 1;                           // 1 .. 2^32
    knots_ = 0; count_ = 0; ni_ = 0; nslots_ = 0; bits_ = 0; bytes_ = 0;
    return true;
  }
  uint32_t slot_of(uint32_t k) const {
    const uint64_t s = ((uint64_t)(k - A0_) * mul_) >> 32;
    return s < nslots_ ? (uint32_t)s : nslots_ - 1;
  }
  bool occupied(uint32_t s) const { return (b0_[s >> 6] >> (s & 63)) & 1; }
  uint64_t occupied_slots() const { return count_; }
  uint64_t knots_inserted() const { return knots_; }
  int bits() const { return bits_; }
  uint64_t bytes() const { return bytes_; }
  const void* slot_addr(uint32_t k) const { return mem_ ? (const void*)(slots_ + slot_of(k)) : (const void*)this; }

  void insert(uint64_t pos, uint32_t key) {
    ++knots_;
    if (!mem_) {
      if (ni_ < kInline) { put_inline((uint32_t)pos, key); return; }
      if (!alloc(kMinBits)) return;                          // out of memory: keep the inline knots
      for (uint32_t i = 0; i < ni_; ++i) put(ipos_[i], ikey_[i]);
      ni_ = 0;
    }
    if (4 * (count_ + 1) > nslots_ && bits_ < kMaxBits) grow();
    put(pos, key);
  }

  // Tighten a bracket A[pL] = kL < k <= kR = A[pR] using stored knots.
  void bracket(uint32_t k, uint64_t& pL, uint32_t& kL, uint64_t& pR, uint32_t& kR) const {
    if (!mem_) {                     // inline knots, sorted by (key, pos): the last with key < k
      uint32_t lo = 0, len = ni_;    // has the largest position below k, the next the smallest at or above
      while (len) { const uint32_t h = len >> 1; if (ikey_[lo + h] < k) { lo += h + 1; len -= h + 1; } else len = h; }
      if (lo > 0) { pL = ipos_[lo - 1]; kL = ikey_[lo - 1]; }
      if (lo < ni_) { pR = ipos_[lo]; kR = ikey_[lo]; }
      return;
    }
    if (!count_) return;
    const uint32_t s = slot_of(k);
    bool haveL = false, haveR = false;
    if (occupied(s)) {
      const Slot& z = slots_[s];
      if (z.hi_key < k) {
        pL = z.hi_pos; kL = z.hi_key; haveL = true;
      } else {
        if (z.lo_key < k) { pL = z.lo_pos; kL = z.lo_key; haveL = true; pR = z.hi_pos; kR = z.hi_key; }
        else              { pR = z.lo_pos; kR = z.lo_key; }
        haveR = true;
      }
    }
    if (!haveL && s > 0) {
      const int t = pred((int)s - 1);
      if (t >= 0) { pL = slots_[t].hi_pos; kL = slots_[t].hi_key; }
    }
    if (!haveR && s + 1 < nslots_) {
      const int t = succ((int)s + 1);
      if (t >= 0) { pR = slots_[t].lo_pos; kR = slots_[t].lo_key; }
    }
  }

 private:
  void put_inline(uint32_t pos, uint32_t key) {
    uint32_t i = ni_;
    while (i > 0 && (ikey_[i - 1] > key || (ikey_[i - 1] == key && ipos_[i - 1] > pos))) --i;
    if (i > 0 && ikey_[i - 1] == key && ipos_[i - 1] == pos) return;   // known already
    for (uint32_t j = ni_; j > i; --j) { ikey_[j] = ikey_[j - 1]; ipos_[j] = ipos_[j - 1]; }
    ikey_[i] = key; ipos_[i] = pos; ++ni_;
  }
  bool alloc(int bits) {
    bits_ = bits;
    nslots_ = 1u << bits;
    w0_ = nslots_ / 64;
    const uint32_t w1 = w0_ / 64 ? w0_ / 64 : 1;
    bytes_ = sizeof(Slot) * nslots_ + 8ull * (w0_ + w1 + 1);
    mem_ = zalloc(bytes_);
    if (!mem_) return false;
    slots_ = static_cast<Slot*>(mem_);
    b0_ = reinterpret_cast<uint64_t*>(slots_ + nslots_);
    b1_ = b0_ + w0_;
    b2_ = b1_ + w1;
    mul_ = ((uint64_t)nslots_ << 32) / span_;               // slot = (k-A0)*mul >> 32
    count_ = 0;
    return true;
  }
  void grow() {
    void* old_mem = mem_;
    const Slot* old_slots = slots_;
    const uint64_t* old_b0 = b0_;
    const uint32_t old_w0 = w0_;
    if (!alloc(std::min(bits_ + 2, kMaxBits))) {            // keep the old table on failure
      mem_ = old_mem; return;
    }
    for (uint32_t w = 0; w < old_w0; ++w) {
      for (uint64_t m = old_b0[w]; m; m &= m - 1) {
        const Slot& z = old_slots[(w << 6) + (uint32_t)ctz64(m)];
        put(z.lo_pos, z.lo_key);
        if (z.hi_pos != z.lo_pos) put(z.hi_pos, z.hi_key);
      }
    }
    zfree(old_mem);
  }
  void put(uint64_t pos, uint32_t key) {
    const uint32_t s = slot_of(key);
    Slot& z = slots_[s];
    if (!occupied(s)) {
      z.lo_pos = z.hi_pos = (uint32_t)pos; z.lo_key = z.hi_key = key;
      b0_[s >> 6] |= 1ull << (s & 63);
      b1_[s >> 12] |= 1ull << ((s >> 6) & 63);
      *b2_ |= 1ull << (s >> 12);
      ++count_;
    } else if (pos < z.lo_pos) {
      z.lo_pos = (uint32_t)pos; z.lo_key = key;
    } else if (pos > z.hi_pos) {
      z.hi_pos = (uint32_t)pos; z.hi_key = key;
    }
  }
  int pred(int t) const {  // largest occupied slot <= t, or -1
    const int w = t >> 6;
    uint64_t m = b0_[w] & (~0ull >> (63 - (t & 63)));
    if (m) return (w << 6) + 63 - clz64(m);
    const int w1 = w >> 6, bw = w & 63;
    m = bw ? (b1_[w1] & (~0ull >> (64 - bw))) : 0;
    if (m) { const int ww = (w1 << 6) + 63 - clz64(m); return (ww << 6) + 63 - clz64(b0_[ww]); }
    m = w1 ? (*b2_ & (~0ull >> (64 - w1))) : 0;
    if (m) {
      const int x1 = 63 - clz64(m);
      const int ww = (x1 << 6) + 63 - clz64(b1_[x1]);
      return (ww << 6) + 63 - clz64(b0_[ww]);
    }
    return -1;
  }
  int succ(int t) const {  // smallest occupied slot >= t, or -1
    const int w = t >> 6;
    uint64_t m = b0_[w] & (~0ull << (t & 63));
    if (m) return (w << 6) + ctz64(m);
    const int w1 = w >> 6, bw = (w & 63) + 1;
    m = bw < 64 ? (b1_[w1] & (~0ull << bw)) : 0;
    if (m) { const int ww = (w1 << 6) + ctz64(m); return (ww << 6) + ctz64(b0_[ww]); }
    const int b2s = w1 + 1;
    m = b2s < 64 ? (*b2_ & (~0ull << b2s)) : 0;
    if (m) {
      const int x1 = ctz64(m);
      const int ww = (x1 << 6) + ctz64(b1_[x1]);
      return (ww << 6) + ctz64(b0_[ww]);
    }
    return -1;
  }
  void* mem_ = nullptr;
  Slot* slots_ = nullptr;
  uint64_t *b0_ = nullptr, *b1_ = nullptr, *b2_ = nullptr;
  uint32_t A0_ = 0, nslots_ = 0, w0_ = 0;
  int bits_ = 0;
  uint64_t span_ = 1, mul_ = 0, count_ = 0, knots_ = 0, bytes_ = 0;
  uint32_t ni_ = 0;                                   // inline knots (before the table exists)
  uint32_t ikey_[kInline] = {}, ipos_[kInline] = {};
};

// ===================================================================== index
struct Stats {
  uint64_t queries = 0;        // all lookups
  uint64_t out_of_range = 0;   // answered with zero data access
  uint64_t found = 0;
  uint64_t reads = 0;          // positioned reads ("rent")
  uint64_t probes = 0;         // cache-line probes through the mapping
  uint64_t blocks_mapped = 0;  // 64 KB blocks switched to the mapping ("buy")
  uint64_t rented = 0;         // queries answered with positioned reads
  uint64_t blocks_certified = 0;  // 64 KB blocks certified arithmetic ("buy the model")
  uint64_t certified = 0;      // queries answered by a certificate (no data access)
  uint64_t anchor = 0, anchor_second = 0, anchor_bisect = 0;
  uint64_t anchor_samples = 0;
  uint64_t price_trials = 0;   // number of measured page pairs
  uint64_t fast_neighbors = 0;
  uint64_t group_after = 0;   // observed break-even demand (zero if coverage was insufficient)
  uint64_t group_purchases = 0;
  uint64_t direct = 0;         // confirmed by the two adjacent mapped keys
  uint64_t packed = 0;         // queries on lossless radix leaves
  uint64_t packed_fallbacks = 0;
  double packed_build_ms = 0;
  uint64_t frt = 0;            // queries answered by the fine radix table
  uint64_t frt_fallbacks = 0;  // ... of which needed a search beyond the 16-key window
  double frt_build_ms = 0;     // time spent building the fine radix table
  uint64_t frt_wide_keys = 0;  // keys in table slots wider than kWideSlot (skewed data)
  uint64_t frt_second = 0;     // batched table answers found in the neighbour cache line
  uint64_t sam = 0;            // queries answered through the sampled model
  uint64_t sam_fallbacks = 0;  // ... of which were not in the predicted cache line
  uint64_t sam_bisected = 0;   // ... of which were not in its neighbour line either (bisection)
  double sam_build_ms = 0;     // time spent building the sampled model
};

class Index {
 public:
  static constexpr uint32_t kProbeHalf = 8;     // a "probe" read: 17 keys around the prediction
  static constexpr uint32_t kMaxHalf = 256;     // widest window read: 513 keys (~2 KB)
  static constexpr double kCover = 2.0;         // a window covers +-2 sigma of the model error
  static constexpr int kLanes = 16;             // interleaved queries over the mapping
  static constexpr int kGroup = 64;             // queries per group-prefetch round (phase 1)
  static constexpr int kBlockShift = 16;        // 64 KB file blocks: unit of the rent-or-buy decision
  static constexpr int kUnit = 4;               // block counters count quarter reads
  static constexpr int kBuyReads = 8;           // buy price / rent price = soft page fault / positioned read
  static constexpr uint8_t kOwned = 255;        // block state: mapped
#ifndef ZBI_GUARD
#define ZBI_GUARD 4
#endif
  static constexpr int kGuard = ZBI_GUARD;      // after 4 rounds, every other round bisects
#ifndef ZBI_CERT
#define ZBI_CERT 256
#endif
  static constexpr int kCertQueries = ZBI_CERT; // certify a bought block after this many queries
  static constexpr uint64_t kFirstTouch = 4;    // declared queries per 64 KB block that buy it at its first access
  static constexpr int kSlotKeys = 48;          // fine radix table: at most 48 keys per slot on average
  static constexpr uint64_t kWideSlot = 256;    // a slot this wide defeats the 16-key window (skew)

  Index() = default;
  Index(const Index&) = delete;
  Index& operator=(const Index&) = delete;
  ~Index() { zfree(anchors_); zfree(blk_); zfree(cmem_); zfree(P_); zfree(sam_mem_); zfree(leaves_); }

  // ---- the entire "build": O(1) ----------------------------------------
  // Open the file, read n, A[0], A[n-1].  The two endpoints are the initial
  // 2-knot model; the directory and the block table start empty (lazily
  // zero-filled pages: nothing is touched until it is used).
  bool open(const char* path, std::string* err = nullptr) {
    if (!f_.open(path, err)) return false;
    n_ = f_.size(); A0_ = f_.first(); An_ = f_.last();
    dir_.init(A0_, An_);                                 // no allocation (see KnotDirectory)
    zfree(blk_); blk_ = nullptr;                         // block counters: inline until 64 blocks are touched
    std::memset(hkey_, 0, sizeof hkey_); hcount_ = 0;
    nblk_ = ((7 + 4 * n_) >> kBlockShift) + 1;
    A_ = nullptr; map_failed_ = false; direct_miss_ = false;
    zfree(cmem_); cmem_ = nullptr; cst_ = nullptr; cdem_ = nullptr; ck_ = nullptr;
    any_cert_ = false; any_run_ = false; whole_run_ = false; sweep_ = false; swept_ = false;
    run_hits_ = 0; oor_hits_ = 0;
    cert_after_ = cert_queries_; buy_after_ = buy_units_;
    pscale_ = An_ > A0_ ? (double)(n_ - 1) / (double)(An_ - A0_) : 0.0;
    zfree(P_); P_ = nullptr; simd_ = 0; frt_ = false; frt_tried_ = false; gen_q_ = 0; gen_units_ = 0;
    zfree(leaves_); leaves_ = nullptr; pack_tried_ = false;
    release_samples(); sam_tried_ = false; sam_single_ = 0; tick_ = kTick;
    past_decl_ = false; rent0_ = 0; save0_ = pack_save0_ = 0;
    frt_bits_ = 6;
    while (frt_bits_ < 24 && (n_ >> frt_bits_) > (uint64_t)kSlotKeys) ++frt_bits_;
    pred_q_ = 0;
    trial_count_ = 0;
    release_anchors(); anchor_tried_ = false;
    st_ = Stats();
    return true;
  }
  uint64_t size() const { return n_; }
  uint32_t min_key() const { return A0_; }
  uint32_t max_key() const { return An_; }
  const Stats& stats() const {          // the O(1) paths of find() count in their own registers
    view_ = st_;
    view_.queries += run_hits_ + oor_hits_; view_.out_of_range += oor_hits_;
    view_.found += run_hits_; view_.certified += run_hits_;
    return view_;
  }
  const KnotDirectory& directory() const { return dir_; }
  uint64_t private_bytes() const {
    return (anchors_ ? 4 * (nblk_ + 1) : 0) + (leaves_ ? kLeafBytes : 0) + dir_.bytes() + (blk_ ? nblk_ : 0) + (cmem_ ? 7 * nblk_ : 0) +
           (P_ ? 4 * ((1ull << frt_bits_) + 2) : 0) +
           (sam_mem_ ? 4 * (sJ_ + 2 + (1ull << srb_) + 2) : 0);
  }
  bool fine_table() const { return frt_; }
  void set_anchors(bool enabled) { anchor_allowed_ = enabled; }
  void set_coverage_policy(bool enabled) { coverage_policy_ = enabled; }
  bool packed_table() const { return leaves_ != nullptr; }
  // Keep only the smaller models if the caller caps private memory.
  void set_packed_table(bool allowed) { pack_allowed_ = allowed; }
  int simd() const { return simd_; }
  // Rent-or-buy price ratio in reads (default kBuyReads).  0 = always map,
  // 63 = practically never map; only for experiments.
  void set_buy_reads(int r) { buy_after_ = buy_units_ = (uint8_t)(std::max(0, std::min(63, r)) * kUnit); }
  // false = never map (positioned reads only); only for experiments/tests.
  void set_mapping(bool allowed) { map_failed_ = !allowed; }
  // Queries a bought block must receive before it is certified (default
  // kCertQueries); 0 = never certify.  Only for experiments.
  void set_cert_queries(int q) { cert_after_ = cert_queries_ = (uint16_t)std::max(0, std::min(65535, q)); }
  // false = never build the fine radix table (tier 4); kept across open().
  // Only for experiments/tests and for callers that cap private memory.
  void set_fine_table(bool allowed) { frt_allowed_ = allowed; }
  // false = never build the sampled model (tier 3b); kept across open().
  // Only for experiments (the v2 ladder: probing -> table).
  void set_sampled_model(bool allowed) { sam_allowed_ = allowed; }
  bool sampled_model() const { return sam_; }
  // Optional prediction: the total number of queries the caller expects
  // (e.g. a declared benchmark size).  It only moves buy points, never
  // answers (learning-augmented ski rental).  Per 64 KB block it promises
  // q / blocks queries; a tier buys at its first opportunity when that is
  // at least its break-even, with a 2x margin where the price is uncertain
  // (the margin absorbs e.g. half the queries being absent):
  //   >= kFirstTouch (4): a block is mapped at its very first access: one
  //     fault (~0.7 us per 64 KB region, measured) costs less than renting
  //     those queries (>= 4 x ~0.25 us);
  //   >= 2 x 256: a mapped block is certified at its first query instead of
  //     after 256.
  // It also picks the model to build, if any (buy_model()).  A wrong
  // prediction costs at most one fault and one scan per block it overrated
  // (one file scan in all), a sampled model and one radix build.
  void expect_queries(uint64_t q) {
    cert_after_ = cert_queries_; buy_after_ = buy_units_; pred_q_ = q; sweep_ = false;
    past_decl_ = false; rent0_ = gen_units_; save0_ = sam_regret(); pack_save0_ = pack_regret();
    if (!nblk_) return;
    const uint64_t per_block = q / nblk_;
    // Every block will want its certificate at its first query: take them in
    // file order, in one sequential sweep, instead of in query order.
    if (cert_queries_ && per_block >= 2u * cert_queries_) { cert_after_ = 1; sweep_ = true; }
    if (buy_units_ && per_block >= 2u * (buy_units_ / kUnit)) buy_after_ = kUnit;
    if (buy_units_ && buy_units_ <= kUnit * kBuyReads && per_block >= kFirstTouch) buy_after_ = 0;
  }

  // ---- queries ---------------------------------------------------------
  // Any 64-bit integer is accepted; values outside [0, 2^32-1] are absent.
  ZBI_FORCEINLINE int64_t find(int64_t key) {
    // O(1) answers first: out of [A0, An] (one unsigned comparison covers
    // negative keys, keys >= 2^32 and both sides), or inside the certified run.
    if ((uint64_t)key - A0_ > (uint64_t)(An_ - A0_)) { ++oor_hits_; return -1; }
    const uint32_t k = (uint32_t)key;
    if (any_run_ && (uint32_t)(k - run_key_) <= run_span_) { ++run_hits_; return (int64_t)(run_pos_ + (k - run_key_)); }
    // The table answers inline too: behind the out-of-line call below, the
    // same kernel cost ~8 ns more per query (one at a time, sparse, 10M
    // queries: 1,142 vs 1,060 ms, measured; the extra call level was the
    // only difference).
    if (leaves_) { ++st_.queries; ++st_.packed; return packed_one(k); }
    if (frt_) {
      ++st_.queries; ++st_.frt;
      switch (simd_) {
        case 2: return frt_one_avx512(k);
        case 1: return frt_one_avx2(k);
        default: return frt_one_sse2(k);
      }
    }
    return find_rest(k);
  }
  // out[i] = position of the first occurrence of keys[i], or -1.
  void find_batch(const uint32_t* keys, int64_t* out, size_t m) {
    if (whole_run_) { answer_run(keys, out, m); return; }
    if (m < (size_t)kLanes) {
      for (size_t i = 0; i < m; ++i) out[i] = find(keys[i]);
      return;
    }
    // A command can start with a long stretch of out-of-range keys.
    // They contribute no probe demand. Consume them before planning,
    // without mapping the file or repeatedly checking the buy points.
    if (keys[0] - A0_ > An_ - A0_) {
      size_t prefix = 1;
      while (prefix < m && keys[prefix] - A0_ > An_ - A0_) ++prefix;
      std::fill_n(out, prefix, (int64_t)-1);
      oor_hits_ += prefix;
      keys += prefix; out += prefix; m -= prefix;
    }
    // This command alone can justify first-touch mapping, even when
    // the caller cannot predict the length of the whole stream.
    if (buy_after_ && buy_units_ == kUnit * kBuyReads && !map_failed_ && m >= kFirstTouch * nblk_)
      buy_after_ = 0;
    while (m) {
      // Buy only when another query needs answering. A policy check at
      // the end of the final batch could pay for a model never used.
      if (gen_q_ >= 1024 && !leaves_ && !frt_) buy_model(false, m);
      if (leaves_) { run_packed(keys, out, m); return; }
      if (frt_) { run_frt(keys, out, m); return; }
      if (sam_) { run_sam(keys, out, m); return; }
      if (!anchors_) consider_anchors(m);
      if (anchors_) { run_anchors(keys, out, m); return; }
      // Decide within the first large command, as soon as the policy has
      // enough evidence. Avoid splitting short runs of positioned reads.
      size_t take = m;
      if (buy_after_ == 0 && gen_q_ < 4096)
        take = std::min<size_t>(m, gen_q_ < 1024 ? 1024 : 3072);
      if (!A_ && buy_after_ && (take <= nblk_ || gen_q_ < kTrialEnd)) {
        // Return to the batch executor as soon as the first probes
        // justify a mapping. The unconsumed suffix is known demand.
        size_t i = 0;
        do {
          out[i] = find(keys[i]);
          ++i;
          if (st_.group_after && buy_after_ && m - i >= st_.group_after) buy_group();
          if (gen_q_ == 1024 && pred_q_ >= 2 * nblk_ && dir_.knots_inserted() >= 64) break;
        } while (i < take && !A_ && buy_after_ && !(take > nblk_ && gen_q_ >= kTrialEnd));
        take = i;
      } else {
        const size_t done = direct_ready() ? direct_batch(keys, out, take) : 0;
        if (done < take) run_g<kGroup>(keys + done, out + done, take - done);
        policy_tick(take, false);
      }
      keys += take; out += take; m -= take;
      if (whole_run_) { answer_run(keys, out, m); return; }
    }
  }

 private:
  // The model and probing, out of line (the table never gets here).
  ZBI_NOINLINE int64_t find_rest(uint32_t k) {
    int64_t r;
    if (sam_) {
      ++st_.queries; ++st_.sam; ++sam_single_;
      r = sam_one(k);
      if (r >= 0) ++st_.found;
    } else if (k == A0_) {
      ++st_.queries; ++st_.found; return 0;
    } else if (anchors_) {
      AnchorProbe z;
      anchor_first(k, z);
      if (!anchor_try(z, r)) r = anchor_finish(z);
      ++st_.queries; ++st_.anchor; st_.found += r >= 0;
      ++gen_q_; gen_units_ += 2;  // cheaper than single-key probing
    } else {
      const bool read_done = !A_ && buy_after_ && try_read(k, r);
      if (!read_done && (!direct_ready() || !direct_one(k, r))) run_g<1>(&k, &r, 1);
    }
    policy_tick(1, true);
    return r;
  }
  // Check demand every 64 single queries or after a batch of probes.
  // A batch checks model prices when it has pending work.
  static constexpr uint32_t kTick = 64;
  void policy_tick(size_t m, bool single) {
    if (m < tick_) { tick_ -= (uint32_t)m; return; }
    tick_ = kTick;
    // A stream of individual commands can also pay for mapping and
    // certification. Count only in-range probes, never out-of-range keys.
    if (buy_after_ && !sam_ && !map_failed_ && buy_units_ == kUnit * kBuyReads) {
      if (st_.group_after && std::max(gen_q_, pred_q_) >= st_.group_after) buy_group();
      else if (gen_q_ >= 2 * nblk_) buy_after_ = 0;
    }
    if (!swept_ && !sweep_ && cert_queries_ && !direct_miss_ && !dir_.knots_inserted() &&
        gen_q_ >= nblk_ * (single ? std::max(1, cert_queries_ / 4) : cert_queries_)) {
      sweep_ = true;
      cert_after_ = 1;
    }
    if (single) {
      buy_model(true);
      if (!anchors_) consider_anchors(0);
    }
  }
  // The whole file is one certified arithmetic run (A[i] = A0 + i): every
  // answer is k - A0 or -1, four keys per SSE2 step, no data access.
  void answer_run(const uint32_t* keys, int64_t* out, size_t m) {
    const uint32_t a0 = A0_, span = An_ - A0_;
    uint64_t outside = 0;
    size_t i = 0;
#if ZBI_X86
    const __m128i bias = _mm_set1_epi32((int)0x80000000u), va0 = _mm_set1_epi32((int)a0);
    const __m128i vspan = _mm_set1_epi32((int)(span ^ 0x80000000u));
    __m128i cnt = _mm_setzero_si128();
    for (; i + 4 <= m; i += 4) {
      const __m128i d = _mm_sub_epi32(_mm_loadu_si128((const __m128i*)(keys + i)), va0);
      const __m128i o = _mm_cmpgt_epi32(_mm_xor_si128(d, bias), vspan);   // d > span: all ones
      cnt = _mm_sub_epi32(cnt, o);
      const __m128i r = _mm_or_si128(d, o);                                 // -> 64 bits: d, or all ones (-1)
      _mm_storeu_si128((__m128i*)(out + i), _mm_unpacklo_epi32(r, o));
      _mm_storeu_si128((__m128i*)(out + i + 2), _mm_unpackhi_epi32(r, o));
    }
    uint32_t c4[4];
    _mm_storeu_si128((__m128i*)c4, cnt);
    outside = (uint64_t)c4[0] + c4[1] + c4[2] + c4[3];
#endif
    for (; i < m; ++i) {
      const uint32_t d = keys[i] - a0;
      if (d <= span) out[i] = (int64_t)d; else { out[i] = -1; ++outside; }
    }
    st_.queries += m; st_.out_of_range += outside;
    st_.found += m - outside; st_.certified += m - outside;
  }
  // A query in flight.  Invariant: A[pL] = kL < k <= kR = A[pR].
  struct Lane {
    uint64_t pL, pR, lo, hi;  // bracket; pending cache line [lo, hi]
    uint64_t c1;              // first probe (becomes a knot if the model missed)
    size_t idx;
    uint32_t k, kL, kR, x1;
    int state;                // 0 done/empty, 1 fresh (directory slot pending), 2 cache line pending, 3 seeded with a tightened bracket
    int rounds;               // probes issued so far (worst-case guard)
  };

  // Batch executor: plan (rent-or-buy with the batch's own future), then per
  // group of 64 queries a group-prefetched first probe (phase 1) and
  // interleaved lanes for the queries it did not finish (phase 2).
  template <uint32_t G>
  void run_g(const uint32_t* keys, int64_t* out, size_t m) {
    // A batch announces its future: before executing, every block is
    // credited with the reads its keys are expected to cost (keys x observed
    // reads per rented query), so a block that will be hot is bought at its
    // first access instead of after paying the rent first (offline
    // rent-or-buy).  Unplanned calls (single queries, batches of fewer than
    // 16) follow the online rule instead.
    planned_ = m >= (size_t)kLanes && !map_failed_;
    if (planned_) {
      const double rho = (double)(st_.reads + 2 * 16) / (double)(st_.rented + 16);
      const int w = std::max(1, std::min((int)buy_after_, (int)(kUnit * rho + 0.5)));
      for (size_t i = 0; i < m; ++i) {
        const uint32_t k = keys[i];
        if (any_run_ && (uint32_t)(k - run_key_) <= run_span_) continue;   // answered by the run below
        if ((uint32_t)(k - A0_ - 1) >= (uint32_t)(An_ - A0_)) continue;   // k <= A0 or k > An
        const uint64_t b = block_of(estimate(k));
        uint8_t& s = bref(b);
        if (s < buy_after_) { s = (uint8_t)std::min<int>(s + w, buy_after_); continue; }
        // The block is (or will be) bought: from now on its queries are
        // demand for a certificate, the next tier of the same rule.
        if (cert_queries_ && cert_ready() && !cst_[b] && ++cdem_[b] >= cert_after_) {
          certify(b);
          if (whole_run_) break;
        }
      }
    }
    if (whole_run_) { planned_ = false; answer_run(keys, out, m); return; }
    // Phase 1, per group of 64 queries (group prefetching): (a) compute every
    // query's bracket and first cache line and prefetch it, (b) inspect the
    // lines.  A query whose first line brackets its key is answered there
    // (the model was right: every present key of an exact region such as a
    // dense key set); no state machine, and the 64 misses overlap.  Phase 2:
    // queries whose line missed continue in the interleaved lanes from the
    // tightened bracket; queries whose block is still rented start there.
    Lane seed[G];
    uint32_t nseed = 0;
    // The certified run (adjacent certified blocks merged into one
    // arithmetic stretch A[i] = rkey + (i - rpos)) answers its keys with one
    // subtraction and one comparison: no block lookup, no data access.
    const bool hr = any_run_;
    const uint32_t rkey = run_key_, rspan = run_span_, span0 = An_ - A0_;
    const uint64_t rpos = run_pos_;
    uint64_t nrun = 0, ngen = 0, noor = 0, neq = 0;      // counted in registers, added to st_ once
    for (size_t g0 = 0; g0 < m; g0 += G) {
      const uint32_t g = (uint32_t)std::min<size_t>(G, m - g0);
      const uint32_t* gk = keys + g0;
      int64_t* go = out + g0;
      Lane* pf[G];
      uint32_t npf = 0;
      nseed = 0;
      for (uint32_t i = 0; i < g; ++i) {                 // (a) predict and prefetch
        const uint32_t k = gk[i];
        if (hr && (uint32_t)(k - rkey) <= rspan) { go[i] = (int64_t)(rpos + (k - rkey)); ++nrun; continue; }
        if ((uint32_t)(k - A0_) > span0) { go[i] = -1; ++noor; continue; }   // k < A0 or k > An: no data access
        if (k == A0_) { go[i] = 0; ++neq; continue; }
        if (any_cert_ && certified(estimate(k), k, go[i])) continue;
        ++ngen;
        Lane& z = seed[nseed++];
        z.k = k; z.idx = i; z.c1 = UINT64_MAX; z.rounds = 0;
        z.pL = 0; z.kL = A0_; z.pR = n_ - 1; z.kR = An_;
        dir_.bracket(k, z.pL, z.kL, z.pR, z.kR);
        if (z.pR - z.pL == 1) { finish(z, z.pR, z.kR, go); --nseed; continue; }
        const uint64_t p = predict(z.pL, z.kL, z.pR, z.kR, k, 1);
        if (any_cert_ && certified(p, k, go[i])) { --nseed; continue; }
        const uint64_t pb = block_of(p);
        if (!bought(pb)) { z.state = 1; continue; }            // rented: the lanes read it
        // An unplanned call (single queries, small batches) has no pre-pass:
        // its queries that land in a bought block are demand for that block's
        // certificate all the same, counted here, by the same rule, so one
        // query at a time reaches the same certificates.
        if (!planned_ && cert_queries_ && cert_ready() && !cst_[pb] && ++cdem_[pb] >= cert_after_) {
          certify(pb);
          if (certified(p, k, go[i])) { --nseed; continue; }
        }
        uint64_t lo = line_start(p), hi = lo + 15;
        if (lo <= z.pL) lo = z.pL + 1;
        if (hi > z.pR) hi = z.pR;
        z.lo = lo; z.hi = hi; z.rounds = 1; z.state = 2;
        touch_mapped(lo);
        prefetch(A_ + lo);
        pf[npf++] = &z;
      }
      for (uint32_t q = 0; q < npf; ++q) {                 // (b) inspect the lines
        Lane& z = *pf[q];
        ++st_.probes;
        const uint32_t* a = A_ + z.lo;
        const uint32_t cnt = (uint32_t)(z.hi - z.lo + 1);
        z.c1 = z.lo; z.x1 = a[0];
        if (a[0] >= z.k && z.lo > z.pL + 1) { z.pR = z.lo; z.kR = a[0]; z.state = 3; }
        else if (a[cnt - 1] < z.k) { z.pL = z.hi; z.kL = a[cnt - 1]; z.state = 3; }
        else {
          const uint32_t j = lower_bound_last_ge(a, cnt, z.k);
          finish(z, z.lo + j, a[j], go);
          z.state = 0;
        }
      }
      uint32_t live = 0;                                   // phase 2: the rest
      for (uint32_t q = 0; q < nseed; ++q) if (seed[q].state) seed[live++] = seed[q];
      if (live) lanes<(G < (uint32_t)kLanes ? (int)G : kLanes)>(go, seed, live);
    }
    st_.queries += m; st_.out_of_range += noor; st_.found += nrun + neq; st_.certified += nrun;
    gen_q_ += ngen; gen_units_ += planned_ ? ngen : 4 * ngen;    // one-at-a-time queries cost ~4x a batched one
    planned_ = false;
  }

  // Before the mapping exists there are no cache misses to overlap with
  // other lanes: positioned reads are synchronous. Prepare the bracket
  // once, and let the very next query use any newly learned knots.
  bool try_read(uint32_t k, int64_t& result) {
    Lane z;
    z.k = k; z.idx = 0; z.c1 = UINT64_MAX;
    z.pL = 0; z.kL = A0_; z.pR = n_ - 1; z.kR = An_;
    dir_.bracket(k, z.pL, z.kL, z.pR, z.kR);
    if (z.pR == z.pL + 1) finish(z, z.pR, z.kR, &result);
    else {
      const uint64_t p = predict(z.pL, z.kL, z.pR, z.kR, k, 1);
      if (bought(block_of(p))) return false;
      if (gen_q_ >= kTrialEnd - 2 * kTrials && gen_q_ < kTrialEnd && trial_count_ < kTrials &&
          coverage_policy_ && !map_failed_ && buy_units_ == kUnit * kBuyReads)
        price_read(z, result, p);
      else search_read(z, &result, p);
    }
    ++st_.queries; ++gen_q_; gen_units_ += 4;
    return true;
  }

  static constexpr unsigned kTrials = 8, kTrialEnd = 128;
  bool coverage_policy_ = true;
  unsigned trial_count_ = 0;
  uint32_t trial_group_[kTrials];
  double fault_ns_[kTrials], rent_ns_[kTrials];

  // Learn whether a first touch covers adjacent blocks. Use a bounded
  // sample of actual in-range requests, never a scan at open. The extra
  // timed loads affect prices only, never answers or certification.
  ZBI_NOINLINE void price_read(Lane& z, int64_t& result, uint64_t p) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    search_read(z, &result, p);
    const auto stop = Clock::now();
    const uint64_t word = p + 2;  // include the two-word file header
    const uint64_t other = word ^ (1u << 18);  // 1 MiB away, same 2 MiB group
    if (other < 2 || other - 2 >= n_ || trial_count_ >= kTrials) return;
    const uint32_t g = (uint32_t)(word >> 19);
    for (unsigned i = 0; i < trial_count_; ++i) if (trial_group_[i] == g) return;
    const volatile uint32_t* a = f_.map(nullptr);
    if (!a) { map_failed_ = true; return; }
    const auto t0 = Clock::now();
    (void)a[p];
    const auto t1 = Clock::now();
#if defined(__linux__)
    struct rusage before{}, after{};
    const bool ok = getrusage(RUSAGE_THREAD, &before) == 0;
    (void)a[other - 2];
    const bool covered = ok && getrusage(RUSAGE_THREAD, &after) == 0 &&
                         before.ru_minflt == after.ru_minflt && before.ru_majflt == after.ru_majflt;
#else
    (void)a[other - 2];
    const auto t2 = Clock::now();
    const bool covered = (t2 - t1) * 2 < t1 - t0 && t2 - t1 < stop - start;
#endif
    const unsigned i = trial_count_++;
    trial_group_[i] = g;
    const double rent = std::chrono::duration<double, std::nano>(stop - start).count();
    const double fault = std::chrono::duration<double, std::nano>(t1 - t0).count();
    rent_ns_[i] = rent;
    fault_ns_[i] = fault;
    ++st_.price_trials;
    if (covered) ++st_.fast_neighbors;
    if (trial_count_ != kTrials || st_.fast_neighbors < 6) return;
    std::sort(fault_ns_, fault_ns_ + kTrials);
    std::sort(rent_ns_, rent_ns_ + kTrials);
    const double ratio = fault_ns_[kTrials / 2] / std::max(1.0, rent_ns_[kTrials / 2]);
    const uint64_t groups = (nblk_ + 31) / 32;
    st_.group_after = (uint64_t)std::ceil(groups * std::max(1.0, std::min(8.0, ratio)));
  }
  void buy_group() { buy_after_ = 0; ++st_.group_purchases; }

  // While the endpoint model still predicts exact lower bounds, check
  // the two adjacent words directly. A miss disables this shortcut and
  // retries that query with the ordinary guarded search.
  bool direct_ready() {
    if (direct_miss_ || buy_after_ || sweep_ || map_failed_ || any_cert_ || dir_.knots_inserted()) return false;
    if (!A_ && !(A_ = f_.map(nullptr))) { map_failed_ = true; return false; }
    return true;
  }
  bool direct_one(uint32_t k, int64_t& result) {
    const uint64_t p = std::max<uint64_t>(1, estimate(k));
    if (A_[p - 1] >= k || A_[p] < k) { direct_miss_ = true; return false; }
    touch_mapped(p);
    result = A_[p] == k ? (int64_t)p : -1;
    st_.found += result >= 0;
    ++st_.queries; ++st_.probes; ++st_.direct; ++gen_q_; gen_units_ += 4;
    return true;
  }

  size_t direct_batch(const uint32_t* keys, int64_t* out, size_t m) {
    const uint32_t span = An_ - A0_;
    const uint32_t* a = A_;
    uint64_t found = 0, outside = 0, eq = 0;
    size_t i = 0;
    for (; i < m; ++i) {
      if (i + 32 < m) {
        const uint32_t d = keys[i + 32] - A0_;
        if (d <= span) prefetch(a + estimate(keys[i + 32]));
      }
      const uint32_t k = keys[i], d = k - A0_;
      if (d > span) { ++outside; out[i] = -1; continue; }
      if (!d) { ++eq; out[i] = 0; continue; }
      const uint64_t p = std::max<uint64_t>(1, estimate(k));
      if (a[p - 1] >= k || a[p] < k) { direct_miss_ = true; break; }
      touch_mapped(p);
      out[i] = a[p] == k ? (int64_t)p : -1;
      found += a[p] == k;
    }
    const uint64_t probes = i - outside - eq;
    st_.queries += i; st_.found += found + eq; st_.out_of_range += outside;
    st_.probes += probes; st_.direct += probes; gen_q_ += probes; gen_units_ += probes;
    return i;
  }

  // Interleaved (AMAC-style) executor over seeded queries.  Up to 16 are in
  // flight; each step of a query ends with a prefetch and yields to the next
  // lane, so the memory latencies of different queries overlap.  A fresh
  // query's first access is a rent-or-buy decision on its block (start()).
  template <int NL>
  void lanes(int64_t* out, const Lane* seed, uint32_t ns) {
    Lane L[NL];
    uint32_t next = 0;
    int active = 0;
    auto admit = [&](Lane& z) -> bool {
      while (next < ns) {
        z = seed[next++];
        if (z.state == 1) { prefetch(dir_.slot_addr(z.k)); return true; }
        if (!plan(z, out)) return true;                  // state 3: next line of a tightened bracket
      }
      z.state = 0;
      return false;
    };
    const int lanes = ns < (uint32_t)NL ? (int)ns : NL;
    for (int j = 0; j < lanes; ++j) if (admit(L[j])) ++active;
    while (active) {
      for (int j = 0; j < lanes; ++j) {
        Lane& z = L[j];
        if (z.state == 0) continue;
        bool done;
        if (z.state == 1) {
          z.pL = 0; z.kL = A0_; z.pR = n_ - 1; z.kR = An_;
          dir_.bracket(z.k, z.pL, z.kL, z.pR, z.kR);
          done = start(z, out);
        } else {                                         // the line [lo, hi] is cached now
          ++st_.probes;
          const uint32_t* a = A_ + z.lo;
          const uint32_t cnt = (uint32_t)(z.hi - z.lo + 1);
          if (z.c1 == UINT64_MAX) { z.c1 = z.lo; z.x1 = a[0]; }
          if (a[0] >= z.k && z.lo > z.pL + 1) {          // answer <= lo
            z.pR = z.lo; z.kR = a[0]; done = plan(z, out);
          } else if (a[cnt - 1] < z.k) {                // answer > hi
            z.pL = z.hi; z.kL = a[cnt - 1]; done = plan(z, out);
          } else {                                       // answer inside [lo, hi]
            const uint32_t i = lower_bound_last_ge(a, cnt, z.k);
            finish(z, z.lo + i, a[i], out);
            done = true;
          }
        }
        if (done && !admit(z)) --active;
      }
    }
  }

  // Next probe position inside the open bracket (pL, pR): interpolation, or
  // the midpoint on guarded rounds.  Worst-case guard: after kGuard rounds,
  // every other round bisects, so the bracket at least halves every two
  // rounds whatever the data (O(log n) worst case); on smooth data the
  // guard is never reached (O(log log n) expected, interpolation search).
  static uint64_t predict(uint64_t pL, uint32_t kL, uint64_t pR, uint32_t kR, uint32_t k, int round) {
    uint64_t p;
    if (round > kGuard && (round & 1)) p = pL + (pR - pL) / 2;
    else p = pL + ((uint64_t)(k - kL) * (pR - pL)) / (uint64_t)(kR - kL);
    if (p <= pL) p = pL + 1; else if (p >= pR) p = pR - 1;
    return p;
  }
  static uint64_t block_of(uint64_t i) { return (8 + 4 * i) >> kBlockShift; }
  // Position estimate of the initial 2-knot model (only used for planning).
  uint64_t estimate(uint32_t k) const {
    const uint64_t p = (uint64_t)((double)(k - A0_) * pscale_);
    return p < n_ ? p : n_ - 1;
  }

  // ---- rent or buy -------------------------------------------------------
  // Two ways to touch the file: rent = a positioned read (one system call,
  // nothing kept), buy = map the 64 KB block (one soft page fault, after
  // which every probe in it is a plain memory access).  A block is bought
  // once it has been rented kBuy times, the deterministic ski-rental rule:
  // in isolation, each block costs at most ~2x the better choice in
  // hindsight, for any query sequence.  Counters are in quarter reads; the
  // price ratio kBuyReads = (soft fault ~3 us) / (positioned read ~0.4 us).
  bool bought(uint64_t b) {
    const uint8_t s = bget(b);
    if (s == kOwned) return true;
    if (s < buy_after_ || map_failed_) return false;
    if (!A_ && !(A_ = f_.map(nullptr))) { map_failed_ = true; return false; }
    bref(b) = kOwned; ++st_.blocks_mapped;
    return true;
  }
  void touch_mapped(uint64_t i) {
    uint8_t& s = bref(block_of(i));
    if (s != kOwned) { s = kOwned; ++st_.blocks_mapped; }
  }
  void read(uint64_t i, uint32_t cnt, uint32_t* out) {
    if (!planned_) {
      uint8_t& s = bref(block_of(i));
      if (s < buy_after_) s = (uint8_t)std::min<int>(s + kUnit, buy_after_);
    }
    ++st_.reads;
    f_.read(i, cnt, out);
  }
  // Block counters.  The first kHashBlocks blocks touched are kept in a small
  // open-addressed table inside the object; the full table (one byte per
  // 64 KB block, 12 KB for 200M keys) is allocated when more are touched, so
  // a short run allocates nothing.  Same counts either way.
  static uint32_t bhash(uint64_t b) { return ((uint32_t)b * 0x9E3779B1u) >> (32 - kHashBits); }
  uint8_t bget(uint64_t b) const {
    if (blk_) return blk_[b];
    for (uint32_t h = bhash(b);; h = (h + 1) & (kHashSlots - 1)) {
      if (hkey_[h] == (uint32_t)b + 1) return hval_[h];
      if (!hkey_[h]) return 0;
    }
  }
  uint8_t& bref(uint64_t b) {
    if (blk_) return blk_[b];
    uint32_t h = bhash(b);
    for (; hkey_[h]; h = (h + 1) & (kHashSlots - 1)) if (hkey_[h] == (uint32_t)b + 1) return hval_[h];
    if (hcount_ < kHashBlocks) { hkey_[h] = (uint32_t)b + 1; hval_[h] = 0; ++hcount_; return hval_[h]; }
    if (!block_table()) return hval_spare_;              // out of memory: counts are lost, answers are not
    return blk_[b];
  }
  bool block_table() {
    if (blk_) return true;
    uint8_t* t = static_cast<uint8_t*>(zalloc(nblk_));
    if (!t) { map_failed_ = true; return false; }       // stay on positioned reads
    for (uint32_t h = 0; h < kHashSlots; ++h) if (hkey_[h]) t[hkey_[h] - 1] = hval_[h];
    blk_ = t;
    return true;
  }

  // First access of a query.  Returns true if the query is finished.
  bool start(Lane& z, int64_t* out) {
    if (z.pR - z.pL == 1) { finish(z, z.pR, z.kR, out); return true; }
    const uint64_t p = predict(z.pL, z.kL, z.pR, z.kR, z.k, 1);
    if (any_cert_ && certified(p, z.k, out[z.idx])) return true;
    if (bought(block_of(p))) return plan(z, out);
    search_read(z, out, p);
    return true;
  }

  // ---- buy the model: block certificates -----------------------------------
  // Third tier of the same rent-or-buy rule.  A bought block that keeps
  // receiving queries is scanned once, sequentially (64 KB, the price of a few
  // hundred random probes).  If its keys are consecutive integers,
  // A[i] = A[s] + (i - s), and A[s-1] < A[s], the block is certified: every key
  // in [A[s], A[e]] is answered by arithmetic, s + (k - A[s]), with no data
  // access ever again (first occurrence is exact: no key < A[s] lies after
  // s-1, and the run has no duplicates).  A block that is not arithmetic
  // fails at its first cache line and is never tried again, so sparse data
  // pays one line per hot block.
  bool cert_ready() {
    if (cst_) return true;
    cmem_ = zalloc(7 * nblk_ + 8);
    if (!cmem_) { cert_queries_ = 0; return false; }
    ck_ = static_cast<uint32_t*>(cmem_);
    cdem_ = reinterpret_cast<uint16_t*>(ck_ + nblk_);
    cst_ = reinterpret_cast<uint8_t*>(cdem_ + nblk_);
    return true;
  }
  static uint64_t block_first(uint64_t b) { return b ? (b << (kBlockShift - 2)) - 2 : 0; }
  uint64_t block_last(uint64_t b) const {
    const uint64_t e = ((b + 1) << (kBlockShift - 2)) - 3;
    return e < n_ ? e : n_ - 1;
  }
  // Under a declared demand that certifies every block at its first query
  // (expect_queries), the first certificate wanted starts one sweep over all
  // untried blocks in file order: the same blocks, read sequentially (the
  // hardware prefetchers stream across block boundaries) instead of in the
  // random order the queries arrive in.  A sparse file costs one line per
  // block, as before; a dense file becomes one run in one pass.
  void certify(uint64_t b) {
    if (sweep_ && !swept_) {
      swept_ = true;
      // A failed first certificate is evidence against a full sweep.
      certify_block(b);
      if (cst_[b] != 1) return;
      for (uint64_t x = 0; x < nblk_ && !map_failed_; ++x) if (!cst_[x]) certify_block(x);
      return;
    }
    certify_block(b);
  }
  void certify_block(uint64_t b) {
    uint8_t state = 2;                                   // 2 = not arithmetic
    if (A_ || (!map_failed_ && (A_ = f_.map(nullptr)))) {
      const uint64_t s = block_first(b), len = block_last(b) - s + 1;
      const uint32_t* a = A_ + s;
      const uint32_t base = a[0];
      touch_mapped(s);
      if (s) touch_mapped(s - 1);
      if ((s == 0 || A_[s - 1] < base) && arithmetic(a, len, base)) {
        state = 1; ck_[b] = base; any_cert_ = true; ++st_.blocks_certified;
      }
    } else {
      map_failed_ = true;
    }
    cst_[b] = state;
    if (state == 1) extend_run(b);
  }
  // a[i] == base + i for all i < len?  Fails fast, a 64-byte line at a time,
  // prefetching 2 KB ahead inside the block.
  static bool arithmetic(const uint32_t* a, uint64_t len, uint32_t base) {
    uint64_t i = 0;
#if ZBI_X86
    __m128i v = _mm_add_epi32(_mm_set1_epi32((int)base), _mm_setr_epi32(0, 1, 2, 3));
    const __m128i c4 = _mm_set1_epi32(4), c8 = _mm_set1_epi32(8), c12 = _mm_set1_epi32(12), c16 = _mm_set1_epi32(16);
    for (; i + 16 <= len; i += 16) {
      if (i + 512 < len) prefetch(a + i + 512);
      __m128i x = _mm_xor_si128(_mm_loadu_si128((const __m128i*)(a + i)), v);
      x = _mm_or_si128(x, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(a + i + 4)), _mm_add_epi32(v, c4)));
      x = _mm_or_si128(x, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(a + i + 8)), _mm_add_epi32(v, c8)));
      x = _mm_or_si128(x, _mm_xor_si128(_mm_loadu_si128((const __m128i*)(a + i + 12)), _mm_add_epi32(v, c12)));
      if (_mm_movemask_epi8(_mm_cmpeq_epi32(x, _mm_setzero_si128())) != 0xFFFF) return false;
      v = _mm_add_epi32(v, c16);
    }
#endif
    for (; i < len; ++i) if (a[i] != base + (uint32_t)i) return false;
    return true;
  }
  // Two adjacent certified blocks a, a+1 form one arithmetic stretch iff
  // their bases differ by the distance of their first positions.
  bool continues(uint64_t a) const {
    return ck_[a + 1] - ck_[a] == (uint32_t)(block_first(a + 1) - block_first(a));
  }
  // The run starts at the first certified block and grows only by
  // adjacency; each block joins it at most once (amortized O(1)).
  void extend_run(uint64_t b) {
    if (!any_run_) { run_b0_ = run_b1_ = b; any_run_ = true; }
    else if (b == run_b1_ + 1 && continues(run_b1_)) run_b1_ = b;
    else if (b + 1 == run_b0_ && continues(b)) run_b0_ = b;
    else return;
    while (run_b1_ + 1 < nblk_ && cst_[run_b1_ + 1] == 1 && continues(run_b1_)) ++run_b1_;
    while (run_b0_ > 0 && cst_[run_b0_ - 1] == 1 && continues(run_b0_ - 1)) --run_b0_;
    run_pos_ = block_first(run_b0_);
    run_key_ = ck_[run_b0_];
    run_span_ = (uint32_t)(block_last(run_b1_) - run_pos_);
    whole_run_ = run_pos_ == 0 && (uint64_t)run_span_ == n_ - 1;   // then A[i] = A0 + i for every i
  }
  // Answers k from the certificate of the block holding position p, if any.
  bool certified(uint64_t p, uint32_t k, int64_t& out) {
    const uint64_t b = block_of(p);
    if (cst_[b] != 1) return false;
    const uint32_t off = k - ck_[b];
    const uint64_t s = block_first(b);
    if ((uint64_t)off > block_last(b) - s) return false;
    out = (int64_t)(s + off);
    ++st_.found; ++st_.certified;
    return true;
  }

  // ---- rent path: positioned reads ----------------------------------------
  // Interpolation search with windows sized by the model's own error
  // estimate (binomial bridge between the knots: sigma = sqrt(a*b/span)).
  // Until the directory has learned 64 knots, use a short probe for
  // oversized windows. Afterwards cap them at one half-page.
  void search_read(Lane& z, int64_t* out, uint64_t first) {
    ++st_.rented;
    const uint32_t k = z.k;
    uint64_t pL = z.pL, pR = z.pR;
    uint32_t kL = z.kL, kR = z.kR;
    uint32_t buf[2 * kMaxHalf + 8];
    uint64_t lb; uint32_t v;
    int rounds = 0;
    for (;;) {
      ++rounds;
      const uint64_t span = pR - pL;
      if (span <= 2 * kMaxHalf) {                  // read what is left of the bracket
        const uint32_t cnt = (uint32_t)span;       // keys pL+1 .. pR
        read(pL + 1, cnt, buf);
        const uint32_t i = lower_bound_last_ge(buf, cnt, k);
        lb = pL + 1 + i; v = buf[i];
        break;
      }
      const uint64_t c = rounds == 1 ? first : predict(pL, kL, pR, kR, k, rounds);
      const bool guarded = rounds > kGuard && (rounds & 1);
      const double sigma = std::sqrt((double)(c - pL) * (double)(pR - c) / (double)span);
      uint64_t h = (uint64_t)(kCover * sigma) + 1;
      if (h > kMaxHalf) h = dir_.knots_inserted() >= 64 ? kMaxHalf : kProbeHalf;
      if (h < kProbeHalf || guarded) h = kProbeHalf;
      // Keep a wide first probe within one 4 KiB page, including on
      // the last page. A clipped window still contains c, so guarded
      // rounds retain the same worst-case bound.
      const uint64_t page = (c + 2) & ~1023ull;
      const uint64_t lo = std::max({pL + 1, c - std::min(c, h), page ? page - 2 : 0});
      const uint64_t hi = std::min({pR - 1, c + h, page + 1021});
      const uint32_t cnt = (uint32_t)(hi - lo + 1);
      read(lo, cnt, buf);
      if (c > lo && buf[c - lo] == k && buf[c - lo - 1] < k) {
        lb = c; v = k; break;
      }
      if (rounds == 1) { z.c1 = c; z.x1 = buf[c - lo]; }
      if (buf[0] >= k) { pR = lo; kR = buf[0]; continue; }           // answer <= lo
      if (buf[cnt - 1] < k) { pL = hi; kL = buf[cnt - 1]; continue; } // answer > hi
      const uint32_t i = 1 + lower_bound_last_ge(buf + 1, cnt - 1, k);
      lb = lo + i; v = buf[i];
      break;
    }
    if (rounds == 1) z.c1 = UINT64_MAX;            // the model was right: nothing to learn
    finish(z, lb, v, out);
  }

  // ---- buy path: cache-line probes through the mapping ------------------
  // Choose the lane's next cache line: the 64-byte line around the
  // interpolated position, clipped to the open bracket.  The answer lies in
  // (pL, pR] and A[pR] = kR is known, so the probe stays inside [pL+1, pR-1]
  // and every probe shrinks the bracket.  Returns true if the lane finished.
  bool plan(Lane& z, int64_t* out) {
    if (z.pR - z.pL == 1) { finish(z, z.pR, z.kR, out); return true; }
    const uint64_t p = predict(z.pL, z.kL, z.pR, z.kR, z.k, ++z.rounds);
    uint64_t lo = line_start(p), hi = lo + 15;
    if (lo <= z.pL) lo = z.pL + 1;
    if (hi > z.pR) hi = z.pR;
    z.lo = lo; z.hi = hi;
    touch_mapped(lo);
    prefetch(A_ + lo);
    z.state = 2;
    return false;
  }
  // First index of the 64-byte line holding key i (keys start at file byte 8).
  static uint64_t line_start(uint64_t i) { return ((i + 2) & ~(uint64_t)15) - ((i + 2) >= 16 ? 2 : 0); }

  // Information-driven refinement: the model is extended only when it was
  // wrong (the first access missed the answer by more than a cache line).
  // Exact regions, e.g. all of a dense key set, never add knots, and the
  // directory stops growing by itself once predictions land inside a line.
  void finish(Lane& z, uint64_t lb, uint32_t v, int64_t* out) {
    if (z.c1 != UINT64_MAX && (lb > z.c1 + 16 || z.c1 > lb + 16)) {
      dir_.insert(z.c1, z.x1);
      dir_.insert(lb, v);
    }
    if (v == z.k) { ++st_.found; out[z.idx] = (int64_t)lb; } else out[z.idx] = -1;
  }

  void release_samples() {
    zfree(sam_mem_); sam_mem_ = nullptr; K_ = R_ = nullptr; sam_ = false;
  }

  // A directory of the first keys of mapped 64 KiB blocks. Under wide
  // mapping coverage, sampling one word per block is much cheaper than
  // sampling one per KiB. Store the last key as an upper sentinel.
  uint32_t* anchors_ = nullptr;
  bool anchor_allowed_ = true, anchor_tried_ = false;
  void release_anchors() { zfree(anchors_); anchors_ = nullptr; }
  void consider_anchors(size_t pending) {
    if (anchor_tried_ || sam_ || leaves_ || frt_ || map_failed_ || !anchor_allowed_ ||
        n_ < 65536 || dir_.knots_inserted() < 64) return;
    // Let the denser models have the first bid on a long declaration.
    if (!st_.group_purchases && gen_q_ < 1024) return;
    const uint64_t demand = std::max<uint64_t>(gen_q_, std::max<uint64_t>(pred_q_, pending));
    if (demand < (st_.group_purchases ? nblk_ / 4 : 2 * nblk_)) return;
    if (buy_after_ && buy_units_ != kUnit * kBuyReads) return;
    anchor_tried_ = true;
    if (!A_ && !(A_ = f_.map(nullptr))) { map_failed_ = true; return; }
    anchors_ = static_cast<uint32_t*>(zalloc(4 * (nblk_ + 1)));
    if (!anchors_) return;
    for (uint64_t b = 0; b < nblk_; ++b) {
      if (b + 32 < nblk_) prefetch(A_ + block_first(b + 32));
      anchors_[b] = A_[block_first(b)];
    }
    anchors_[nblk_] = An_;
    buy_after_ = 0;
    st_.anchor_samples = nblk_;
    st_.blocks_mapped = nblk_;
    aoff_ = ((uintptr_t)A_ >> 2) & 15;
  }
  struct AnchorProbe { uint32_t k; uint64_t lo, hi, ws; };
  void anchor_first(uint32_t k, AnchorProbe& z) const {
    const uint32_t* t = anchors_;
    // A0 < k <= An. Even at either end, the sentinel prevents
    // incrementing past the last block or decrementing below zero.
    uint64_t b = block_of(estimate(k));
    b += t[b + 1] < k;
    b -= t[b] >= k;
    if (t[b] >= k || t[b + 1] < k)
      b = (uint64_t)(std::lower_bound(t + 1, t + nblk_ + 1, k) - t) - 1;
    const uint64_t p = block_first(b), q = b + 1 < nblk_ ? block_first(b + 1) : n_ - 1;
    // Strict on the left, inclusive on the right, including runs
    // spanning multiple blocks. In particular the denominator is positive.
    const uint64_t c = p + (uint64_t)(k - t[b]) * (q - p) / (t[b + 1] - t[b]);
    z = {k, p + 1, q, line_of(c)};
  }
  bool anchor_try(AnchorProbe& z, int64_t& r) {
    const uint64_t w = z.ws;
    const int d = line_answer(z.k, z.lo, z.hi, w, r);
    if (!d) return true;
    ++st_.anchor_second;
    if (d < 0) z.hi = w;
    else z.lo = w + 16;
    // Project from the measured edge. Only the bracket, not this
    // estimate, is used to certify the next window or to bisect.
    const uint64_t a = d < 0 ? w : w + 15;
    const double p = (double)a + ((double)z.k - A_[a]) * pscale_;
    const uint64_t c = (uint64_t)std::max<double>(z.lo, std::min<double>(z.hi, p));
    z.ws = std::min<uint64_t>(n_ - 32, c > 16 ? c - 16 : 0);
    return false;
  }
  int64_t anchor_finish(const AnchorProbe& z) {
    const uint32_t* a = A_ + z.ws;
    const uint64_t count = lt16_sse2(a, z.k) + lt16_sse2(a + 16, z.k);
    const uint64_t lb = z.ws + count;
    if ((!count && z.ws > z.lo) || (count == 32 && lb < z.hi)) {
      ++st_.anchor_bisect;
      return line_bisect(z.k, z.lo, z.hi);
    }
    return A_[lb] == z.k ? (int64_t)lb : -1;
  }
  void run_anchors(const uint32_t* keys, int64_t* out, size_t m) {
    AnchorProbe probes[kGroup];
    uint32_t ids[kGroup], second[kGroup];
    uint64_t outside = 0, found = 0, probes_used = 0;
    for (size_t g = 0; g < m; g += kGroup) {
      const uint32_t n = (uint32_t)std::min<size_t>(m - g, kGroup);
      uint32_t live = 0, next = 0;
      for (uint32_t i = 0; i < n; ++i) {
        const uint32_t k = keys[g + i];
        if (k - A0_ > An_ - A0_) { ++outside; out[g + i] = -1; continue; }
        if (k == A0_) { ++found; out[g + i] = 0; continue; }
        anchor_first(k, probes[live]);
        prefetch(A_ + probes[live].ws);
        ids[live++] = i;
      }
      for (uint32_t i = 0; i < live; ++i) {
        int64_t& r = out[g + ids[i]];
        if (anchor_try(probes[i], r)) { found += r >= 0; continue; }
        prefetch(A_ + probes[i].ws);
        prefetch(A_ + probes[i].ws + 31);
        second[next++] = i;
      }
      for (uint32_t i = 0; i < next; ++i) {
        const uint32_t j = second[i];
        const int64_t r = anchor_finish(probes[j]);
        out[g + ids[j]] = r;
        found += r >= 0;
      }
      probes_used += live;
    }
    st_.queries += m; st_.out_of_range += outside; st_.found += found;
    st_.anchor += probes_used; gen_q_ += probes_used; gen_units_ += probes_used;
  }

  // ---- tier 3b: the sampled model ----------------------------------------------
  // K[j] = A[min(j*256, n-1)], j = 0..J (one key per KB of the file), and a
  // radix table over them: R[t] = first j with slot(K[j]) >= t, about one
  // sample per slot.  For a key k of slot t, every sample left of R[t] is < k
  // and every sample from R[t+1] on is > k, so the last sample below k, j*,
  // is among the few in between, and the answer lies in the exact bracket
  // (pos(j*), pos(j*+1)] of 256 keys.  Inside it the position is
  // interpolated: on uniform data the interior keys of a bracket are uniform
  // order statistics given its two ends, so linear interpolation is the best
  // estimate there is (samples further out add nothing), with an error of
  // sqrt(255 f (1 - f)) <= 8 keys.
  //   The window is the one cache line (16 keys) holding the prediction: the
  // answer is in it ~2/3 of the time; otherwise its comparison says which
  // neighbour line holds it (~1/3), and ~0.4% need a bisection of the
  // bracket.  Measured, one line plus a deferred neighbour (1.34 lines per
  // query) beats every wider window: 32 keys (3 lines) cost 40% more per
  // batched query and 35% more one at a time.  In batches the neighbour
  // lines of a group are prefetched together, in a second round.
  //   The point is the build: it reads n/256 keys (one line per KB, ~25 ms
  // for 200M keys) where the fine table reads all n (~126 ms).  So it is the
  // cheap model between probing and either radix layout.
  static constexpr int kSamShift = 8;                  // a sample every 256 keys
  uint32_t sslot(uint32_t x) const { return (uint32_t)(((uint64_t)(x - A0_) * smul_) >> 32); }
  void build_sam() {
    const auto t0 = std::chrono::steady_clock::now();
    struct Clock { Stats& st; std::chrono::steady_clock::time_point t;
      ~Clock() { st.sam_build_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } timer{st_, t0};
    sam_tried_ = true;
    if (!A_ && !(A_ = f_.map(nullptr))) { map_failed_ = true; return; }
    const uint64_t J = ((n_ - 1) >> kSamShift) + 1;   // samples at 0, 256, ..., then A[n-1]
    int rb = 8;
    while (rb < 24 && (1ull << rb) < J) ++rb;
    const uint64_t ns = 1ull << rb;
    uint32_t* mem = static_cast<uint32_t*>(zalloc_table(4 * (J + 2 + ns + 2)));
    if (!mem) return;
    uint32_t* K = mem;
    uint32_t* R = mem + J + 2;
    const uint32_t* A = A_;
    for (uint64_t j = 0; j < J; ++j) {
      prefetch(A + std::min<uint64_t>(n_ - 1, (j + 64) << kSamShift));   // 64 samples ahead
      K[j] = A[j << kSamShift];
    }
    K[J] = An_; K[J + 1] = An_;                         // pos(J) = n - 1; one sentinel
    smul_ = (ns << 32) / ((uint64_t)An_ - A0_ + 1);
    uint64_t j = 0;
    for (uint64_t t = 0; t <= ns; ++t) {
      while (j <= J && sslot(K[j]) < t) ++j;
      R[t] = (uint32_t)j;
    }
    R[ns + 1] = (uint32_t)(J + 1);
    if (block_table()) std::memset(blk_, kOwned, nblk_);   // the sampling touched every block
    st_.blocks_mapped = nblk_;
    sam_mem_ = mem; K_ = K; R_ = R; sJ_ = J; srb_ = rb;
    aoff_ = ((uintptr_t)A_ >> 2) & 15;                   // A[0]'s place in its cache line, in keys
    release_anchors();
    sam_ = true;
  }
  // Last sample below k (K[j] < k <= K[j+1]), searched from j (known below k)
  // up to r1 (known above): a few steps on uniform data, bisection on skew.
  uint64_t sam_below(uint32_t k, uint64_t j, uint64_t r1) const {
    // A single sample in the slot is common; use a conditional move.
    if (r1 - j <= 2) return j + (K_[j + 1] < k);
    if (r1 - j > 4) {
      uint64_t len = r1 - j;
      while (len > 1) { const uint64_t h = len >> 1; if (K_[j + h] < k) { j += h; len -= h; } else len = h; }
      return j;
    }
    j += (K_[j + 1] < k) + (K_[j + 2] < k);
    if (j + 1 < r1 && K_[j + 1] < k) ++j;
    return j;
  }
  // The bracket of k: lo = pos(s) + 1, hi = pos(s+1), so A[lo-1] < k <= A[hi];
  // returns the first key of the cache line holding the interpolated answer
  // (16 keys, kept inside the file: n >= 2^16 here).
  uint64_t sam_line(uint32_t k, uint64_t s, uint64_t& lo, uint64_t& hi) const {
    const uint64_t pL = s << kSamShift, pR = std::min<uint64_t>((s + 1) << kSamShift, n_ - 1);
    lo = pL + 1; hi = pR;
    const uint32_t a = K_[s], b = K_[s + 1];             // A[pL] = a < k <= b = A[pR]
    return line_of(pL + ((uint64_t)(k - a) * (pR - pL)) / (uint64_t)(b - a));
  }
  // ---- one cache line, then its neighbour (the sampled model, and the table's batches)
  // The answer lb lies in [lo, hi] with A[hi] >= k, and ws starts the line
  // holding its prediction.  c = keys < k in the line: 0 < c < 16 places lb
  // in it; c = 0 is exact only at lo, c = 16 only at hi (then lb = hi).
  // Returns 0 (answered: r), -1 (lb is in [lo, ws]) or +1 (in [ws+16, hi]).
  int line_answer(uint32_t k, uint64_t lo, uint64_t hi, uint64_t ws, int64_t& r) const {
    const uint32_t c = lt16_sse2(A_ + ws, k);
    if (c == 0 && ws > lo) return -1;
    if (c == 16 && ws + 16 < hi) return 1;
    const uint64_t lb = ws + c;
    r = A_[lb] == k ? (int64_t)lb : -1;
    return 0;
  }
  // The neighbour line on side d, inside [lo, ...] and the file.
  uint64_t line_next(uint64_t lo, uint64_t ws, int d) const {
    if (d < 0) return ws >= lo + 16 ? ws - 16 : lo;
    return ws + 32 <= n_ ? ws + 16 : n_ - 16;
  }
  // Second chance: the neighbour line decides (its keys between the first
  // line and the bracket edge), else bisect the rest (counted in nbis).
  int64_t line_second(uint32_t k, uint64_t lo, uint64_t hi, uint64_t ws, int d, uint64_t& nbis) const {
    const uint64_t w = line_next(lo, ws, d);
    const uint32_t c = lt16_sse2(A_ + w, k);
    if (d < 0 && c == 0 && w > lo) { ++nbis; return line_bisect(k, lo, w); }
    if (d > 0 && c == 16 && w + 16 < hi) { ++nbis; return line_bisect(k, w + 16, hi); }
    const uint64_t lb = w + c;
    return A_[lb] == k ? (int64_t)lb : -1;
  }
  int64_t line_bisect(uint32_t k, uint64_t L, uint64_t H) const {   // lb in [L, H], A[H] >= k
    while (L < H) { const uint64_t mid = L + ((H - L) >> 1); if (A_[mid] < k) L = mid + 1; else H = mid; }
    return A_[L] == k ? (int64_t)L : -1;
  }
  // First key of the cache line holding position p, kept inside the file.
  uint64_t line_of(uint64_t p) const {
    const uint64_t L = ((p + aoff_) >> 4) << 4;
    const uint64_t ws = L > aoff_ ? L - aoff_ : 0;
    return ws < n_ - 16 ? ws : n_ - 16;
  }
  int64_t sam_one(uint32_t k) {                          // A0 <= k <= An
    if (k == A0_) return 0;
    const uint32_t t = sslot(k);
    const uint64_t r0 = R_[t], s = sam_below(k, r0 ? r0 - 1 : 0, R_[t + 1]);
    uint64_t lo, hi;
    int64_t r = -1;
    const uint64_t ws = sam_line(k, s, lo, hi);
    const int d = line_answer(k, lo, hi, ws, r);
    if (!d) return r;
    ++st_.sam_fallbacks;
    return line_second(k, lo, hi, ws, d, st_.sam_bisected);
  }
  // Batches: per group of 64, prefetch the radix words, then the samples,
  // then the predicted lines, then compare; the queries whose answer is in a
  // neighbour line get it prefetched and compared in a second round (the
  // misses of each round overlap).
  void run_sam(const uint32_t* keys, int64_t* out, size_t m) {
    const bool hr = any_run_;
    const uint32_t rkey = run_key_, rspan = run_span_, span0 = An_ - A0_;
    const uint64_t rpos = run_pos_;
    uint32_t idx[kGroup], tv[kGroup], dq[kGroup];
    int8_t dv[kGroup];
    uint64_t jv[kGroup], r1v[kGroup], lov[kGroup], hiv[kGroup], wsv[kGroup];
    uint64_t nrun = 0, nsam = 0, nfound = 0, noor = 0, neq = 0;
    for (size_t g0 = 0; g0 < m; g0 += kGroup) {
      const uint32_t g = (uint32_t)std::min<size_t>(kGroup, m - g0);
      const uint32_t* gk = keys + g0;
      int64_t* go = out + g0;
      uint32_t np = 0;
      for (uint32_t i = 0; i < g; ++i) {
        const uint32_t k = gk[i];
        if (hr && (uint32_t)(k - rkey) <= rspan) { go[i] = (int64_t)(rpos + (k - rkey)); ++nrun; continue; }
        if ((uint32_t)(k - A0_) > span0) { go[i] = -1; ++noor; continue; }
        if (k == A0_) { go[i] = 0; ++neq; continue; }
        tv[np] = sslot(k); idx[np] = i;
        prefetch(R_ + tv[np]);
        ++np;
      }
      for (uint32_t j = 0; j < np; ++j) {
        const uint64_t r0 = R_[tv[j]];
        r1v[j] = R_[tv[j] + 1];
        jv[j] = r0 ? r0 - 1 : 0;
        prefetch(K_ + jv[j]);
      }
      for (uint32_t j = 0; j < np; ++j) {
        const uint64_t ws = sam_line(gk[idx[j]], sam_below(gk[idx[j]], jv[j], r1v[j]), lov[j], hiv[j]);
        wsv[j] = ws;
        prefetch(A_ + ws);
        if ((ws + aoff_) & 15) prefetch(A_ + ws + 15);    // a clamped window spans two lines
      }
      uint32_t nd = 0;
      for (uint32_t j = 0; j < np; ++j) {
        int64_t r = -1;
        const int d = line_answer(gk[idx[j]], lov[j], hiv[j], wsv[j], r);
        if (!d) { nfound += r >= 0; go[idx[j]] = r; continue; }
        dq[nd] = j; dv[nd] = (int8_t)d; ++nd;
        const uint64_t w = line_next(lov[j], wsv[j], d);
        prefetch(A_ + w);
        if ((w + aoff_) & 15) prefetch(A_ + w + 15);
      }
      for (uint32_t q = 0; q < nd; ++q) {
        const uint32_t j = dq[q];
        const int64_t r = line_second(gk[idx[j]], lov[j], hiv[j], wsv[j], dv[q], st_.sam_bisected);
        nfound += r >= 0;
        go[idx[j]] = r;
      }
      st_.sam_fallbacks += nd;
      nsam += np;
    }
    st_.queries += m; st_.out_of_range += noor; st_.found += nrun + neq + nfound; st_.certified += nrun; st_.sam += nsam;
  }

  // Cost estimates in ns for the shared policy (see REPORT 7.10).
  // Compare build + remaining lookups when demand is declared. Otherwise
  // accrue the estimated cost of probing, then the extra cost of using
  // samples over either radix layout. Only a populated knot directory
  // can trigger a purchase. Prices affect speed, never correctness.
  static constexpr double kAnchorNs[2] = {90, 250};
  static constexpr double kProbeNs[2] = {130, 390}, kSamNs[2] = {29, 90}, kFrtNs[2] = {22, 73};
  static constexpr double kSamBuildNs = 14, kFrtBuildNs = 30;
  static constexpr double kPackNs[2] = {15, 42}, kLeafBuildNs = 32;
  static constexpr double kBisectNs = 300;   // a bisection of a 256-key bracket: ~5 dependent misses
  // What the table would have saved on the model's queries so far (its
  // bisections included: on skewed data the model is dearer).
  double sam_regret() const {
    return (double)(st_.sam - sam_single_) * (kSamNs[0] - kFrtNs[0]) + (double)sam_single_ * (kSamNs[1] - kFrtNs[1]) +
           (double)st_.sam_bisected * kBisectNs;
  }
  double pack_regret() const {
    return (double)(st_.sam - sam_single_) * (kSamNs[0] - kPackNs[0]) +
           (double)sam_single_ * (kSamNs[1] - kPackNs[1]);
  }
  void buy_model(bool single, size_t pending = 0) {
    if (leaves_ || frt_tried_ || map_failed_ || n_ < 64 || n_ > 0xFFFFFFF0ull || dir_.knots_inserted() < 64) return;
    const bool can_sam = !sam_ && !sam_tried_ && sam_allowed_ && n_ >= 65536, can_frt = frt_allowed_;
    if (!can_sam && !can_frt) return;
    const double bs = kSamBuildNs * (double)(((n_ - 1) >> kSamShift) + 1), bf = kFrtBuildNs * (double)(1ull << frt_bits_);
    const bool can_pack = can_frt && pack_allowed_ && !pack_tried_;
    const double bp = kLeafBuildNs * kLeaves;
    const int md = single ? 1 : 0;
    const uint64_t done = st_.queries + run_hits_ + oor_hits_;
    if (pred_q_ > done || pending) {
      // The current batch is a lower bound on remaining demand. If
      // even that repays a build, there is no need to wait for rent.
      const double r = (double)std::max<uint64_t>(pending, pred_q_ > done ? pred_q_ - done : 0), never = 1e300;
      // the model's price as observed: + its bisections (skewed data)
      const double sp = kSamNs[md] + (st_.sam >= 4096 ? kBisectNs * (double)st_.sam_bisected / (double)st_.sam : 0.0);
      const double stay = r * (sam_ ? sp : anchors_ ? kAnchorNs[md] : kProbeNs[md]);
      const double cs = can_sam ? bs + r * kSamNs[md] : never;
      const double cf = can_frt ? bf + r * kFrtNs[md] : never;
      const double cp = can_pack ? bp + r * kPackNs[md] : never;
      if (cp < stay && cp <= cs && cp <= cf) {
        if (gen_q_ >= 1024) build_packed();
        return;
      }
      if (cf < stay && cf <= cs) { if (sam_ || gen_q_ >= 4096) build_frt(); return; }
      if (cs < stay && gen_q_ >= 1024) { build_sam(); return; }
      if (pred_q_ > done) return;
    }
    // Past the declaration the rent starts from zero: the declared queries
    // were already settled by the choice above.
    if (pred_q_ && !past_decl_) { past_decl_ = true; rent0_ = gen_units_; save0_ = sam_regret(); pack_save0_ = pack_regret(); }
    const double rent = (double)(gen_units_ - rent0_) * kProbeNs[0];
    if (sam_) {
      if (can_pack && pack_regret() - pack_save0_ >= bp) build_packed();
      else if (can_frt && sam_regret() - save0_ >= bf) build_frt();
      return;
    }
    if (can_sam) { if (gen_q_ >= 1024 && rent >= bs) build_sam(); return; }
    if (can_frt && gen_q_ >= 4096 && rent >= bf) build_frt();       // no model possible: probing -> table
  }

  // Materialise the data in the radix leaves only when repeated lookups
  // can amortise the copy. Each leaf covers three consecutive 256-key
  // prefixes. The high 24 bits are implicit in (leaf, group); the low
  // bytes, including duplicates, are copied in original position order.
  struct Leaf {
    uint32_t base;
    uint8_t edge[4];   // cumulative group ends, 57 means "past this leaf"
    uint8_t low[56];
  };
  static_assert(sizeof(Leaf) == 64, "one cache line per leaf");
  static constexpr size_t kLeaves = ((1u << 24) + 2) / 3;
  static constexpr size_t kLeafBytes = (kLeaves + 1) * sizeof(Leaf);

  // Pack 16 low bytes and the corresponding prefix distances, saturated
  // at 127. No key precedes the current leaf, so unsigned subtraction
  // followed by a logical shift gives a non-negative distance.
#if ZBI_X86
  static __m128i pack16(const uint32_t* a, __m128i base, uint8_t* dst) {
    const __m128i x0 = _mm_loadu_si128((const __m128i*)(a + 0));
    const __m128i x1 = _mm_loadu_si128((const __m128i*)(a + 4));
    const __m128i x2 = _mm_loadu_si128((const __m128i*)(a + 8));
    const __m128i x3 = _mm_loadu_si128((const __m128i*)(a + 12));
    const __m128i mask = _mm_set1_epi32(255);
    const __m128i lo = _mm_packs_epi32(_mm_and_si128(x0, mask), _mm_and_si128(x1, mask));
    const __m128i hi = _mm_packs_epi32(_mm_and_si128(x2, mask), _mm_and_si128(x3, mask));
    _mm_storeu_si128((__m128i*)dst, _mm_packus_epi16(lo, hi));
    const __m128i m0 = _mm_srli_epi32(_mm_sub_epi32(x0, base), 8);
    const __m128i m1 = _mm_srli_epi32(_mm_sub_epi32(x1, base), 8);
    const __m128i m2 = _mm_srli_epi32(_mm_sub_epi32(x2, base), 8);
    const __m128i m3 = _mm_srli_epi32(_mm_sub_epi32(x3, base), 8);
    return _mm_packs_epi16(_mm_packs_epi32(m0, m1), _mm_packs_epi32(m2, m3));
  }
  static uint32_t group_end(__m128i a, __m128i b, __m128i c, char j) {
    const __m128i v = _mm_set1_epi8(j);
    const uint64_t x = _mm_movemask_epi8(_mm_cmpgt_epi8(v, a));
    const uint64_t y = _mm_movemask_epi8(_mm_cmpgt_epi8(v, b));
    const uint64_t z = _mm_movemask_epi8(_mm_cmpgt_epi8(v, c));
    return (uint32_t)ctz64(~(x | (y << 16) | (z << 32)));
  }
#endif
  uint32_t fill_leaf(Leaf& l, uint32_t prefix, uint32_t p) const {
    uint32_t j = 0;
#if ZBI_X86
    if (n_ - p >= 48) {
      const __m128i start = _mm_set1_epi32((int)(prefix << 8));
      const __m128i a = pack16(A_ + p, start, l.low);
      const __m128i b = pack16(A_ + p + 16, start, l.low + 16);
      const __m128i c = pack16(A_ + p + 32, start, l.low + 32);
      l.edge[1] = (uint8_t)group_end(a, b, c, 1);
      l.edge[2] = (uint8_t)group_end(a, b, c, 2);
      l.edge[3] = (uint8_t)group_end(a, b, c, 3);
      if (l.edge[3] < 48) return p + l.edge[3];
      j = (l.edge[1] < 48) + (l.edge[2] < 48);
      p += 48;
    }
#endif
    for (; j < 3; ++j) {
      while (p < n_ && (A_[p] >> 8) == prefix + j) {
        if (p - l.base < 56) l.low[p - l.base] = (uint8_t)A_[p];
        ++p;
      }
      l.edge[j + 1] = (uint8_t)std::min(57u, p - l.base);
    }
    return p;
  }

  void build_packed() {
    pack_tried_ = true;
    const auto start = std::chrono::steady_clock::now();
    if (!A_ && !(A_ = f_.map(nullptr))) { map_failed_ = true; return; }
    Leaf* leaves = static_cast<Leaf*>(zalloc_table(kLeafBytes));
    if (!leaves) return;   // keep the live model on allocation failure
    uint32_t p = 0;
    for (uint32_t s = 0; s < kLeaves; ++s) {
      Leaf& l = leaves[s];
      l.base = p;
      if (p == n_ || (A_[p] >> 8) / 3 != s) continue;  // zero ends from zalloc_table
      prefetch(A_ + std::min<uint64_t>(n_ - 1, (uint64_t)p + 2048));
      p = fill_leaf(l, 3 * s, p);
    }
    leaves[kLeaves].base = p;
    release_anchors();
    leaves_ = leaves;
    release_samples();
    st_.blocks_mapped = nblk_;
    st_.packed_build_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  }

  // Match all low bytes in parallel, retaining only the exact group.
  // The first set bit gives the first occurrence even for repeated bytes.
  ZBI_FORCEINLINE int64_t packed_one(uint32_t k) {
    const uint32_t prefix = k >> 8, s = prefix / 3, j = prefix % 3;
    const Leaf& l = leaves_[s];
    const uint32_t begin = l.edge[j], end = l.edge[j + 1];
    // An overflow implies a nonempty original interval.
    // Search the complete original interval, including any duplicate
    // run straddling the last copied byte.
    if (end > 56) {
      ++st_.packed_fallbacks;
      const uint32_t hi = leaves_[s + 1].base;
      const int64_t r = line_bisect(k, l.base, std::min<uint64_t>(hi, n_ - 1));
      st_.found += r >= 0;
      return r;
    }
#if ZBI_X86
    const __m128i v = _mm_set1_epi8((char)k);
    const auto* a = reinterpret_cast<const uint8_t*>(&l);
    const auto matches = [v](const uint8_t* p) -> uint64_t {
      return (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_loadu_si128((const __m128i*)p), v));
    };
    const uint64_t bits = (matches(a) | (matches(a + 16) << 16) |
                          (matches(a + 32) << 32) | (matches(a + 48) << 48)) >> 8;
    const uint64_t valid = bits & ((1ull << end) - (1ull << begin));
    const int offset = ctz64(valid | (1ull << 56));
    st_.found += valid != 0;
    return ((int64_t)l.base + offset) | -(int64_t)(valid == 0);
#else
    for (uint32_t i = begin; i < end; ++i)
      if (l.low[i] == (uint8_t)k) { ++st_.found; return (int64_t)l.base + i; }
    return -1;
#endif
  }
  void run_packed(const uint32_t* keys, int64_t* out, size_t m) {
    uint64_t outside = 0;
    for (size_t i = 0; i < m; ++i) {
      if (i + 64 < m) prefetch(leaves_ + ((keys[i + 64] >> 8) / 3));
      const uint32_t k = keys[i];
      if (k - A0_ > An_ - A0_) { out[i] = -1; ++outside; }
      else out[i] = packed_one(k);
    }
    st_.queries += m; st_.out_of_range += outside; st_.packed += m - outside;
  }

  // ---- tier 4: the fine radix table ------------------------------------------
  // P[s] = first position whose key has slot >= s, slot(x) = ((x - A0) * fmul) >> 32
  // over 2^r slots with at most 48 keys per slot on average (r = 22 for 200M
  // keys: 16.8 MB).  A key k of slot s can only lie in [P[s], P[s+1]): the
  // bracket is exact for any data (no error bound to trust).  A query reads
  // two table words, interpolates inside the bracket and compares 16 keys
  // centred on the prediction with one SIMD pass: one cache-resident read
  // and one window read, the floor of any exact structure that does not copy
  // the keys.  If the answer lies beyond the window (the window edge is not a
  // bracket edge) a binary search inside the bracket finishes it.
  //   Built once, when buy_model() decides that the demand repays it.
  uint32_t fslot(uint32_t x) const { return (uint32_t)(((uint64_t)(x - A0_) * fmul_) >> 32); }
  void build_frt() {
    const auto t0 = std::chrono::steady_clock::now();
    struct Clock { Stats& st; std::chrono::steady_clock::time_point t;
      ~Clock() { st.frt_build_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } timer{st_, t0};
    frt_tried_ = true;
    if (!A_ && !(A_ = f_.map(nullptr))) { map_failed_ = true; return; }
    const uint64_t ns = 1ull << frt_bits_;
    uint32_t* P = static_cast<uint32_t*>(zalloc_table(4 * (ns + 2)));
    if (!P) return;
    fmul_ = (ns << 32) / ((uint64_t)An_ - A0_ + 1);
    // Gallop from the previous boundary: the slots are visited in key order,
    // so the reads sweep the file once, front to back.
    const uint32_t* A = A_;
    const uint64_t n = n_, step0 = std::max<uint64_t>(1, n >> frt_bits_);
    uint64_t p = 0, wide = 0;
    P[0] = 0;
    for (uint64_t s = 1; s < ns; ++s) {
      prefetch(A + std::min(n - 1, p + 2048));            // 8 KB ahead
      uint64_t lo = p, hi = p, step = step0;
      while (hi < n && fslot(A[hi]) < s) { lo = hi + 1; hi += step; step <<= 1; }
      if (hi > n) hi = n;
      while (lo < hi) { const uint64_t mid = (lo + hi) >> 1; if (fslot(A[mid]) < s) lo = mid + 1; else hi = mid; }
      if (lo - p > kWideSlot) wide += lo - p;
      P[s] = (uint32_t)lo; p = lo;
    }
    if (n - p > kWideSlot) wide += n - p;
    P[ns] = P[ns + 1] = (uint32_t)n;
    if (block_table()) std::memset(blk_, kOwned, nblk_); // the sweep has mapped every block
    st_.blocks_mapped = nblk_;
    st_.frt_wide_keys = wide;   // no gate: measured, the table beats probing even on skewed files
    P_ = P;
    aoff_ = ((uintptr_t)A_ >> 2) & 15;
    simd_ = simd_level();
    if (const char* e = std::getenv("ZBI_SIMD")) simd_ = std::min(simd_, std::atoi(e));   // experiments only
    release_samples();
    release_anchors();
    frt_ = true;
  }
  // Answer beyond the window: bisect the exact bracket [lo, hi).  (Measured:
  // galloping out from the window is slower on skewed files: there the
  // interpolation is far off, and the bracket's first bisection points are
  // shared by all its queries, so they stay in cache.)
  int64_t frt_slow(uint32_t k, uint64_t lo, uint64_t hi) {
    ++st_.frt_fallbacks;
    uint64_t L = lo, len = hi - lo;
    while (len) {
      const uint64_t h = len >> 1;
      if (A_[L + h] < k) { L += h + 1; len -= h + 1; } else len = h;
    }
    if (L < hi && A_[L] == k) { ++st_.found; return (int64_t)L; }
    return -1;
  }
  // One query, k in [A0, An].  Window [ws, ws+16), ws = prediction - 8.
  // cnt = #keys < k in it.  0 < cnt < 16: lb = ws + cnt.  cnt == 0 is exact
  // only if ws is the bracket start, cnt == 16 only if ws+16 is the bracket
  // end (then lb = hi, an absent key: w[0] < k is read, never equal).  "bad"
  // marks the window edges that are not bracket edges.
#ifdef ZBI_NO_HOT_STATS
#  define ZBI_FOUND(h)
#else
#  define ZBI_FOUND(h) st_.found += (h)
#endif
#define ZBI_FRT_ONE(NAME, ATTR, KERNEL)                                                \
  ATTR int64_t NAME(uint32_t k) {                                                      \
    const uint64_t x = (uint64_t)(k - A0_) * fmul_;                                    \
    const uint32_t s = (uint32_t)(x >> 32), frac = (uint32_t)x;                        \
    const uint32_t lo = P_[s], hi = P_[s + 1];                                         \
    const uint64_t ws = (uint64_t)lo + (((uint64_t)frac * (hi - lo)) >> 32) - 8;       \
    if (ws > n_ - 16) return frt_slow(k, lo, hi);       /* also lo + offset < 8 */     \
    const uint32_t bad = (uint32_t)(ws > lo) | ((uint32_t)(ws + 16 < hi) << 16);       \
    const uint32_t* w = A_ + ws;                                                       \
    const uint32_t cnt = KERNEL(w, k);                                                 \
    if ((bad >> cnt) & 1) return frt_slow(k, lo, hi);                                  \
    ZBI_FOUND(w[cnt & 15] == k);                                                       \
    return w[cnt & 15] == k ? (int64_t)(ws + cnt) : -1;                                \
  }
  ZBI_FRT_ONE(frt_one_sse2, , lt16_sse2)
  ZBI_FRT_ONE(frt_one_avx2, ZBI_AVX2, lt16_avx2)
  ZBI_FRT_ONE(frt_one_avx512, ZBI_AVX512, lt16_avx512)
#undef ZBI_FRT_ONE
#undef ZBI_FOUND
  // Batches through the table: per group of 64, prefetch the table words,
  // then the cache line holding each prediction, then compare; answers in a
  // neighbour line get it prefetched and compared in a second round, as in
  // the sampled model.  Batched, the cost is lines moved: one line plus ~17%
  // neighbours beats the two lines of a 16-key window at p - 8 (measured 28
  // vs 33 ns per query).  One at a time the parallel two-line window stays
  // (frt_one_*): there a neighbour costs a dependent miss and a mispredicted
  // branch (74 vs 78 ns).
  void run_frt(const uint32_t* keys, int64_t* out, size_t m) {
    const bool hr = any_run_;
    const uint32_t rkey = run_key_, rspan = run_span_, span0 = An_ - A0_;
    const uint64_t rpos = run_pos_;
    uint32_t idx[kGroup], sv[kGroup], fr[kGroup], dq[kGroup];
    int8_t dv[kGroup];
    uint64_t lov[kGroup], hiv[kGroup], wsv[kGroup];
    uint64_t nrun = 0, nfrt = 0, nfound = 0, noor = 0, neq = 0;
    for (size_t g0 = 0; g0 < m; g0 += kGroup) {
      const uint32_t g = (uint32_t)std::min<size_t>(kGroup, m - g0);
      const uint32_t* gk = keys + g0;
      int64_t* go = out + g0;
      uint32_t np = 0;
      for (uint32_t i = 0; i < g; ++i) {
        const uint32_t k = gk[i];
        if (hr && (uint32_t)(k - rkey) <= rspan) { go[i] = (int64_t)(rpos + (k - rkey)); ++nrun; continue; }
        if ((uint32_t)(k - A0_) > span0) { go[i] = -1; ++noor; continue; }
        if (k == A0_) { go[i] = 0; ++neq; continue; }
        const uint64_t x = (uint64_t)(k - A0_) * fmul_;
        sv[np] = (uint32_t)(x >> 32); fr[np] = (uint32_t)x; idx[np] = i;
        prefetch(P_ + sv[np]);
        ++np;
      }
      for (uint32_t j = 0; j < np; ++j) {             // lb in [P[s], min(P[s+1], n-1)]
        const uint64_t lo = P_[sv[j]], h = P_[sv[j] + 1];
        lov[j] = lo; hiv[j] = h < n_ ? h : n_ - 1;
        const uint64_t ws = line_of(lo + (((uint64_t)fr[j] * (h - lo)) >> 32));
        wsv[j] = ws;
        prefetch(A_ + ws);
        if ((ws + aoff_) & 15) prefetch(A_ + ws + 15);
      }
      uint32_t nd = 0;
      for (uint32_t j = 0; j < np; ++j) {
        int64_t r = -1;
        const int d = line_answer(gk[idx[j]], lov[j], hiv[j], wsv[j], r);
        if (!d) { nfound += r >= 0; go[idx[j]] = r; continue; }
        dq[nd] = j; dv[nd] = (int8_t)d; ++nd;
        const uint64_t w = line_next(lov[j], wsv[j], d);
        prefetch(A_ + w);
        if ((w + aoff_) & 15) prefetch(A_ + w + 15);
      }
      for (uint32_t q = 0; q < nd; ++q) {
        const uint32_t j = dq[q];
        const int64_t r = line_second(gk[idx[j]], lov[j], hiv[j], wsv[j], dv[q], st_.frt_fallbacks);
        nfound += r >= 0;
        go[idx[j]] = r;
      }
      st_.frt_second += nd;
      nfrt += np;
    }
    st_.queries += m; st_.out_of_range += noor; st_.found += nrun + neq + nfound; st_.certified += nrun; st_.frt += nfrt;
  }


  static constexpr uint32_t kHashBits = 7, kHashSlots = 1u << kHashBits, kHashBlocks = kHashSlots / 2;
  KeyFile f_;
  KnotDirectory dir_;
  const uint32_t* A_ = nullptr;   // the mapping, created at the first "buy"
  uint8_t* blk_ = nullptr;        // per 64 KB block: quarter reads paid or planned, or kOwned (created lazily)
  uint32_t hkey_[kHashSlots] = {};  // before blk_ exists: block + 1 (0 = empty) ...
  uint8_t hval_[kHashSlots] = {};   // ... and its counter
  uint8_t hval_spare_ = 0;
  uint32_t hcount_ = 0;
  uint64_t nblk_ = 0, n_ = 0;
  uint32_t A0_ = 0, An_ = 0;
  bool map_failed_ = false, planned_ = false, direct_miss_ = false;
  double pscale_ = 0.0;           // (n-1) / (An-A0)
  uint8_t buy_units_ = kUnit * kBuyReads;
  uint8_t buy_after_ = kUnit * kBuyReads;  // = buy_units_, or /8 under expect_queries()
  // certificates (allocated with the first bought block of a planned batch)
  void* cmem_ = nullptr;
  uint32_t* ck_ = nullptr;        // certified block: A[first]
  uint16_t* cdem_ = nullptr;      // queries sent to the block since it was bought
  uint8_t* cst_ = nullptr;        // 0 untried, 1 arithmetic, 2 not arithmetic
  uint16_t cert_queries_ = kCertQueries;
  uint16_t cert_after_ = kCertQueries;  // = cert_queries_, or /8 under expect_queries()
  bool any_cert_ = false;
  // the certified run: adjacent certified blocks [run_b0_, run_b1_] with
  // A[i] = run_key_ + (i - run_pos_) for i in [run_pos_, run_pos_ + run_span_]
  bool any_run_ = false, whole_run_ = false;
  bool sweep_ = false, swept_ = false;  // certify all blocks in one sweep (declared demand)
  uint64_t run_b0_ = 0, run_b1_ = 0, run_pos_ = 0;
  uint32_t run_key_ = 0, run_span_ = 0;
  // counters of find()'s O(1) paths; a type that int64_t answers cannot alias
  unsigned long long run_hits_ = 0, oor_hits_ = 0;
  mutable Stats view_;
  Leaf* leaves_ = nullptr;
  bool pack_allowed_ = true, pack_tried_ = false;
  // the fine radix table (tier 4)
  uint64_t pred_q_ = 0;           // declared query count (0 = none)
  uint32_t* P_ = nullptr;         // 2^r + 2 positions
  int frt_bits_ = 6, simd_ = 0;
  uint64_t fmul_ = 0;
  bool frt_ = false, frt_tried_ = false, frt_allowed_ = true;
  uint64_t gen_q_ = 0, gen_units_ = 0;  // batch = 1 unit, single probe = 4, single anchor = 2
  // the sampled model (tier 3b)
  void* sam_mem_ = nullptr;
  const uint32_t* K_ = nullptr;   // samples
  const uint32_t* R_ = nullptr;   // radix table over the samples
  uint64_t sJ_ = 0, smul_ = 0;
  uint64_t aoff_ = 0;             // A[0]'s place in its 64-byte line, in keys (set with the mapping)
  int srb_ = 0;
  bool sam_ = false, sam_tried_ = false, sam_allowed_ = true;
  uint64_t sam_single_ = 0;       // the model's queries made one at a time
  uint32_t tick_ = kTick;         // queries until the policy runs again
  bool past_decl_ = false;        // the declared count has been used up (buy_model)
  uint64_t rent0_ = 0;            // probing units, ...
  double save0_ = 0, pack_save0_ = 0;              // ... and table savings at that moment
  Stats st_;
};

}  // namespace zbi
