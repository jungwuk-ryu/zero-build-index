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
//  Access: one rent-or-buy rule (ski rental) per 64 KB block, three tiers:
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
//    A batch announces its demand before it runs (offline decision); single
//    queries and small batches count it online, by the same rule.  An
//    optional declared query count (expect_queries) is used as a prediction
//    that moves both buy points to the first opportunity (learning-augmented
//    ski rental: map after 1 read, certify at the first query on a mapped
//    block), never correctness.
//
//  Semantics: 0-based position of the FIRST occurrence of the key, or -1.
//  Portable: Windows (ReadFile / MapViewOfFile) and POSIX (pread / mmap).
//  Single-threaded.  Private memory: directory <= 4.3 MB (grows from 4 KB,
//  only as far as queries miss) + 1 byte per 64 KB block (+7 once
//  certificates are used): <= 4.4 MB for n = 200M.
// =============================================================================
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <string>
#include <algorithm>
#include <vector>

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
#endif
#if defined(_MSC_VER)
#  include <intrin.h>
#endif
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#  include <xmmintrin.h>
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
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(file_, &sz)) return fail(err, "cannot stat file");
    bytes_ = (uint64_t)sz.QuadPart;
#else
    fd_ = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd_ < 0) return fail(err, "cannot open file");
    struct stat st;
    if (fstat(fd_, &st) != 0) return fail(err, "cannot stat file");
    bytes_ = (uint64_t)st.st_size;
#endif
    uint32_t head[3];  // n (8 bytes) + A[0]
    if (bytes_ < 12 || !pread_bytes(head, 12, 0)) return fail(err, "cannot read header");
    std::memcpy(&n_, head, 8);
    if (n_ == 0 || bytes_ != 8 + 4 * n_) return fail(err, "not a SOSD uint32 file (size/header mismatch)");
    if (n_ >= (1ull << 32)) return fail(err, "more than 2^32-1 keys is not supported");
    first_ = head[2];
    if (!pread_bytes(&last_, 4, 8 + 4 * (n_ - 1))) return fail(err, "cannot read last key");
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
    base_ = mmap(nullptr, bytes_, PROT_READ, MAP_SHARED, fd_, 0);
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
  bool fail(std::string* err, const char* m) { if (err) *err = m; close(); return false; }

  uint64_t n_ = 0, bytes_ = 0, reads_ = 0;
  uint32_t first_ = 0, last_ = 0;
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
class KnotDirectory {
 public:
  static constexpr int kMinBits = 8, kMaxBits = 18;
  struct Slot { uint32_t lo_pos, lo_key, hi_pos, hi_key; };

  KnotDirectory() = default;
  KnotDirectory(const KnotDirectory&) = delete;
  KnotDirectory& operator=(const KnotDirectory&) = delete;
  ~KnotDirectory() { zfree(mem_); }

  bool init(uint32_t A0, uint32_t An) {
    zfree(mem_); mem_ = nullptr;
    A0_ = A0;
    span_ = (uint64_t)An - A0 + 1;                           // 1 .. 2^32
    knots_ = 0;
    return alloc(kMinBits);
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
  const void* slot_addr(uint32_t k) const { return slots_ + slot_of(k); }

  void insert(uint64_t pos, uint32_t key) {
    if (4 * (count_ + 1) > nslots_ && bits_ < kMaxBits) grow();
    ++knots_;
    put(pos, key);
  }

  // Tighten a bracket A[pL] = kL < k <= kR = A[pR] using stored knots.
  void bracket(uint32_t k, uint64_t& pL, uint32_t& kL, uint64_t& pR, uint32_t& kR) const {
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

  Index() = default;
  Index(const Index&) = delete;
  Index& operator=(const Index&) = delete;
  ~Index() { zfree(blk_); zfree(cmem_); }

  // ---- the entire "build": O(1) ----------------------------------------
  // Open the file, read n, A[0], A[n-1].  The two endpoints are the initial
  // 2-knot model; the directory and the block table start empty (lazily
  // zero-filled pages: nothing is touched until it is used).
  bool open(const char* path, std::string* err = nullptr) {
    if (!f_.open(path, err)) return false;
    n_ = f_.size(); A0_ = f_.first(); An_ = f_.last();
    if (!dir_.init(A0_, An_)) { if (err) *err = "out of memory"; return false; }
    zfree(blk_);
    nblk_ = ((8 + 4 * n_) >> kBlockShift) + 1;
    blk_ = static_cast<uint8_t*>(zalloc(nblk_));
    if (!blk_) { if (err) *err = "out of memory"; return false; }
    A_ = nullptr; map_failed_ = false;
    zfree(cmem_); cmem_ = nullptr; cst_ = nullptr; cdem_ = nullptr; ck_ = nullptr;
    any_cert_ = false; any_run_ = false; cert_after_ = cert_queries_; buy_after_ = buy_units_;
    pscale_ = An_ > A0_ ? (double)(n_ - 1) / (double)(An_ - A0_) : 0.0;
    st_ = Stats();
    return true;
  }
  uint64_t size() const { return n_; }
  uint32_t min_key() const { return A0_; }
  uint32_t max_key() const { return An_; }
  const Stats& stats() const { return st_; }
  const KnotDirectory& directory() const { return dir_; }
  uint64_t private_bytes() const { return dir_.bytes() + nblk_ + (cmem_ ? 7 * nblk_ : 0); }
  // Rent-or-buy price ratio in reads (default kBuyReads).  0 = always map,
  // 63 = practically never map; only for experiments.
  void set_buy_reads(int r) { buy_after_ = buy_units_ = (uint8_t)(std::max(0, std::min(63, r)) * kUnit); }
  // false = never map (positioned reads only); only for experiments/tests.
  void set_mapping(bool allowed) { map_failed_ = !allowed; }
  // Queries a bought block must receive before it is certified (default
  // kCertQueries); 0 = never certify.  Only for experiments.
  void set_cert_queries(int q) { cert_after_ = cert_queries_ = (uint16_t)std::max(0, std::min(65535, q)); }
  // Optional prediction: the total number of queries the caller expects
  // (e.g. a declared benchmark size).  It only moves the buy points of the
  // two tiers (learning-augmented ski rental): if it promises every block at
  // least twice a tier's break-even (the margin absorbs a 2x error, e.g. half
  // the queries being absent), that tier buys at its first opportunity: a
  // block is mapped after 1 read instead of 8, and certified at its first
  // query once mapped instead of after 256.  A wrong prediction costs at most
  // one fault and one scan per block it overrated (one file scan in all),
  // whatever the buy point.
  void expect_queries(uint64_t q) {
    cert_after_ = cert_queries_; buy_after_ = buy_units_;
    if (!nblk_) return;
    const uint64_t per_block = q / nblk_;
    if (cert_queries_ && per_block >= 2u * cert_queries_) cert_after_ = 1;
    if (buy_units_ && per_block >= 2u * (buy_units_ / kUnit)) buy_after_ = kUnit;
  }

  // ---- queries ---------------------------------------------------------
  // Any 64-bit integer is accepted; values outside [0, 2^32-1] are absent.
  int64_t find(int64_t key) {
    if (key < 0 || key > 0xFFFFFFFFll) { ++st_.queries; ++st_.out_of_range; return -1; }
    const uint32_t k = (uint32_t)key;
    // O(1) answers first: out of [A0, An] (one unsigned comparison covers both
    // sides), or inside the certified run.
    if ((uint32_t)(k - A0_) > (uint32_t)(An_ - A0_)) { ++st_.queries; ++st_.out_of_range; return -1; }
    if (any_run_ && (uint32_t)(k - run_key_) <= run_span_) {
      ++st_.queries; ++st_.found; ++st_.certified;
      return (int64_t)(run_pos_ + (k - run_key_));
    }
    int64_t r;
    run(&k, &r, 1);
    return r;
  }
  // out[i] = position of the first occurrence of keys[i], or -1.
  void find_batch(const uint32_t* keys, int64_t* out, size_t m) { run(keys, out, m); }

 private:
  // A query in flight.  Invariant: A[pL] = kL < k <= kR = A[pR].
  struct Lane {
    uint64_t pL, pR, lo, hi;  // bracket; pending cache line [lo, hi]
    uint64_t c1;              // first probe (becomes a knot if the model missed)
    size_t idx;
    uint32_t k, kL, kR, x1;
    int state;                // 0 done/empty, 1 fresh (directory slot pending), 2 cache line pending, 3 seeded with a tightened bracket
    int rounds;               // probes issued so far (worst-case guard)
  };

  // Answers keys that need no data access: out of [A0, An], or equal to A0.
  bool trivial(uint32_t k, int64_t& out) {
    ++st_.queries;
    if ((uint32_t)(k - A0_) > (uint32_t)(An_ - A0_)) { ++st_.out_of_range; out = -1; return true; }   // k < A0 or k > An
    if (k == A0_) { ++st_.found; out = 0; return true; }
    return false;
  }

  // Batch executor: plan (rent-or-buy with the batch's own future), then per
  // group of 64 queries a group-prefetched first probe (phase 1) and
  // interleaved lanes for the queries it did not finish (phase 2).
  void run(const uint32_t* keys, int64_t* out, size_t m) {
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
        uint8_t& s = blk_[b];
        if (s < buy_after_) { s = (uint8_t)std::min<int>(s + w, buy_after_); continue; }
        // The block is (or will be) bought: from now on its queries are
        // demand for a certificate, the next tier of the same rule.
        if (cert_queries_ && cert_ready() && !cst_[b] && ++cdem_[b] >= cert_after_) certify(b);
      }
    }
    // Phase 1, per group of 64 queries (group prefetching): (a) compute every
    // query's bracket and first cache line and prefetch it, (b) inspect the
    // lines.  A query whose first line brackets its key is answered there
    // (the model was right: every present key of an exact region such as a
    // dense key set); no state machine, and the 64 misses overlap.  Phase 2:
    // queries whose line missed continue in the interleaved lanes from the
    // tightened bracket; queries whose block is still rented start there.
    Lane seed[kGroup];
    uint32_t nseed = 0;
    // The certified run (adjacent certified blocks merged into one
    // arithmetic stretch A[i] = rkey + (i - rpos)) answers its keys with one
    // subtraction and one comparison: no block lookup, no data access.
    const bool hr = any_run_;
    const uint32_t rkey = run_key_, rspan = run_span_;
    const uint64_t rpos = run_pos_;
    uint64_t nrun = 0;
    for (size_t g0 = 0; g0 < m; g0 += kGroup) {
      const uint32_t g = (uint32_t)std::min<size_t>(kGroup, m - g0);
      const uint32_t* gk = keys + g0;
      int64_t* go = out + g0;
      Lane* pf[kGroup];
      uint32_t npf = 0;
      nseed = 0;
      for (uint32_t i = 0; i < g; ++i) {                 // (a) predict and prefetch
        const uint32_t k = gk[i];
        if (hr && (uint32_t)(k - rkey) <= rspan) { go[i] = (int64_t)(rpos + (k - rkey)); ++nrun; continue; }
        if (trivial(k, go[i])) continue;
        if (any_cert_ && certified(estimate(k), k, go[i])) continue;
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
      if (live) lanes(go, seed, live);
    }
    st_.queries += nrun; st_.found += nrun; st_.certified += nrun;
    planned_ = false;
  }

  // Interleaved (AMAC-style) executor over seeded queries.  Up to 16 are in
  // flight; each step of a query ends with a prefetch and yields to the next
  // lane, so the memory latencies of different queries overlap.  A fresh
  // query's first access is a rent-or-buy decision on its block (start()).
  void lanes(int64_t* out, const Lane* seed, uint32_t ns) {
    Lane L[kLanes];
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
    const int lanes = ns < (uint32_t)kLanes ? (int)ns : kLanes;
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
  // per block, the cost is at most ~2x that of the better choice in
  // hindsight, for any query sequence.  Counters are in quarter reads; the
  // price ratio kBuyReads = (soft fault ~3 us) / (positioned read ~0.4 us).
  bool bought(uint64_t b) {
    uint8_t& s = blk_[b];
    if (s == kOwned) return true;
    if (s < buy_after_ || map_failed_) return false;
    if (!A_ && !(A_ = f_.map(nullptr))) { map_failed_ = true; return false; }
    s = kOwned; ++st_.blocks_mapped;
    return true;
  }
  void touch_mapped(uint64_t i) {
    uint8_t& s = blk_[block_of(i)];
    if (s != kOwned) { s = kOwned; ++st_.blocks_mapped; }
  }
  void read(uint64_t i, uint32_t cnt, uint32_t* out) {
    uint8_t& s = blk_[block_of(i)];
    if (!planned_ && s < buy_after_) s = (uint8_t)std::min<int>(s + kUnit, buy_after_);
    ++st_.reads;
    f_.read(i, cnt, out);
  }

  // First access of a query.  Returns true if the query is finished.
  bool start(Lane& z, int64_t* out) {
    if (z.pR - z.pL == 1) { finish(z, z.pR, z.kR, out); return true; }
    const uint64_t p = predict(z.pL, z.kL, z.pR, z.kR, z.k, 1);
    if (any_cert_ && certified(p, z.k, out[z.idx])) return true;
    if (bought(block_of(p))) return plan(z, out);
    search_read(z, out);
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
  void certify(uint64_t b) {
    uint8_t state = 2;                                   // 2 = not arithmetic
    if (A_ || (!map_failed_ && (A_ = f_.map(nullptr)))) {
      const uint64_t s = block_first(b), len = block_last(b) - s + 1;
      const uint32_t* a = A_ + s;
      const uint32_t base = a[0];
      touch_mapped(s);
      if (s) touch_mapped(s - 1);
      if (s == 0 || A_[s - 1] < base) {
        uint32_t acc = 0;
        uint64_t i = 0;
        for (; i + 16 <= len && !acc; i += 16)         // fail fast, a line at a time
          for (uint32_t j = 0; j < 16; ++j) acc |= a[i + j] ^ (base + (uint32_t)(i + j));
        for (; i < len && !acc; ++i) acc |= a[i] ^ (base + (uint32_t)i);
        if (!acc) { state = 1; ck_[b] = base; any_cert_ = true; ++st_.blocks_certified; }
      }
    } else {
      map_failed_ = true;
    }
    cst_[b] = state;
    if (state == 1) extend_run(b);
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
  // A window that cannot be afforded (> 2 KB) is replaced by a 17-key probe
  // whose two edge keys become the new, much tighter bracket.
  void search_read(Lane& z, int64_t* out) {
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
      const uint64_t c = predict(pL, kL, pR, kR, k, rounds);
      const bool guarded = rounds > kGuard && (rounds & 1);
      const double sigma = std::sqrt((double)(c - pL) * (double)(pR - c) / (double)span);
      uint64_t h = (uint64_t)(kCover * sigma) + 1;
      if (h > kMaxHalf || h < kProbeHalf || guarded) h = kProbeHalf;
      const uint64_t lo = (c - pL > h) ? c - h : pL + 1;
      const uint64_t hi = (pR - c > h) ? c + h : pR - 1;
      const uint32_t cnt = (uint32_t)(hi - lo + 1);
      read(lo, cnt, buf);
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

  KeyFile f_;
  KnotDirectory dir_;
  const uint32_t* A_ = nullptr;   // the mapping, created at the first "buy"
  uint8_t* blk_ = nullptr;        // per 64 KB block: quarter reads paid or planned, or kOwned
  uint64_t nblk_ = 0, n_ = 0;
  uint32_t A0_ = 0, An_ = 0;
  bool map_failed_ = false, planned_ = false;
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
  bool any_run_ = false;
  uint64_t run_b0_ = 0, run_b1_ = 0, run_pos_ = 0;
  uint32_t run_key_ = 0, run_span_ = 0;
  Stats st_;
};

}  // namespace zbi
