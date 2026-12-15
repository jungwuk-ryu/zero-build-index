// CRR (Compact Radix Rank) — re-implemented from the team's report
// "CRR 자료구조 설계 및 구축 포함 성능 개선" (2026-11-05), sections 2–3, for a
// same-machine comparison with ZBI.  The original source was not available;
// this follows the report's description and pseudocode:
//   * input: 8-byte row-count header and exact file length; the file is read
//     through 16 MiB windows mapped sequentially and released at once;
//   * arithmetic prefix: every value compared with first + i (XOR, OR-reduced
//     per window of 4,194,304 rows); P = rows before the first mismatch;
//   * compressed suffix (S = N - P rows), one sequential pass: sortedness
//     check, group boundaries, low bytes.  Key = p (16) | g (8) | r (8);
//     Header[p] = (base row, suffix rows of the page), Rank[p][g] = uint16
//     local start rank of group g, Low[i] = r of suffix row i, Wide = uint32
//     ranks for pages with >= 65,536 rows (the narrow slot holds the offset);
//   * search: prefix -> q - first; else [L, H) from Header/Rank and a
//     lower_bound over Low, with the end and value checks;
//   * declared Q <= 4,096 and N > 4,096: fence keys every 4,096 suffix rows
//     after a full sortedness check; the query's rows are searched in the
//     original file through 64 KB read-only views (16,384-row units, a
//     64-slot cache by unit mod 64);
//   * batches: up to 16 queries interleaved (prefetch Header/Rank, then the
//     middle of Low, then one binary-search step per query in turn).
// Single-threaded.  Windows (CreateFileMapping/MapViewOfFile) and POSIX (mmap).
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <stdexcept>
#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <unistd.h>
#  include <sys/mman.h>
#  include <sys/stat.h>
#endif
#if defined(__x86_64__) || defined(_M_X64)
#  include <xmmintrin.h>
#  define CRR_PREFETCH(p) _mm_prefetch((const char*)(p), _MM_HINT_T0)
#else
#  define CRR_PREFETCH(p) ((void)0)
#endif

namespace crr {

// Read-only file with windowed mappings.
class File {
 public:
  ~File() { close(); }
  bool open(const char* path) {
#if defined(_WIN32)
    h_ = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h_ == INVALID_HANDLE_VALUE) {
      wchar_t w[4096];
      if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 4096) > 0)
        h_ = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (h_ == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz; if (!GetFileSizeEx(h_, &sz)) return false;
    bytes_ = (uint64_t)sz.QuadPart;
    m_ = CreateFileMappingA(h_, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!m_) return false;
#else
    fd_ = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd_ < 0) return false;
    struct stat st; if (fstat(fd_, &st) != 0) return false;
    bytes_ = (uint64_t)st.st_size;
#endif
    return true;
  }
  void close() {
#if defined(_WIN32)
    if (m_) CloseHandle(m_);
    if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    m_ = nullptr; h_ = INVALID_HANDLE_VALUE;
#else
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
#endif
  }
  uint64_t bytes() const { return bytes_; }
  // Map [off, off+len) (off: multiple of 64 KB); returns the base or nullptr.
  const char* map(uint64_t off, uint64_t len) const {
#if defined(_WIN32)
    return (const char*)MapViewOfFile(m_, FILE_MAP_READ, (DWORD)(off >> 32), (DWORD)off, (SIZE_T)len);
#else
    void* p = mmap(nullptr, len, PROT_READ, MAP_SHARED, fd_, (off_t)off);
    return p == MAP_FAILED ? nullptr : (const char*)p;
#endif
  }
  static void unmap(const char* p, uint64_t len) {
    if (!p) return;
#if defined(_WIN32)
    (void)len; UnmapViewOfFile(p);
#else
    munmap((void*)p, len);
#endif
  }
 private:
  uint64_t bytes_ = 0;
#if defined(_WIN32)
  HANDLE h_ = INVALID_HANDLE_VALUE, m_ = nullptr;
#else
  int fd_ = -1;
#endif
};

class Index {
 public:
  static constexpr uint64_t kWindowRows = 4194304;   // 16 MiB windows
  static constexpr uint64_t kFenceStep = 4096;       // fence policy
  static constexpr uint64_t kSmall = 4096;
  static constexpr uint64_t kUnitRows = 16384;       // fence-mode views: 64 KB
  static constexpr int kViewSlots = 64;

  ~Index() { for (auto& v : views_) File::unmap(v.base, v.len); std::free(rank_); std::free(low_); }

  // declared_q: total queries announced by the caller, or 0 if unknown (interactive).
  void build(const char* path, uint64_t declared_q) {
    if (!f_.open(path)) throw std::runtime_error("Cannot open data file");
    const uint64_t bytes = f_.bytes();
    if (bytes < 8) throw std::runtime_error("Bad file");
    {
      const char* h = f_.map(0, 8 + 4); uint64_t n = 0;
      if (!h) throw std::runtime_error("map failed");
      std::memcpy(&n, h, 8); File::unmap(h, 12); n_ = n;
    }
    if (bytes != 8 + 4 * n_) throw std::runtime_error("Bad file length");
    if (n_ == 0) return;
    fence_ = n_ > kSmall && declared_q > 0 && declared_q <= kSmall;
    // ---- pass over the file in 16 MiB windows -----------------------------
    bool in_prefix = true; uint32_t prev = 0; bool have_prev = false;
    const uint64_t wbytes = 4 * kWindowRows;
    for (uint64_t off = 0; off < bytes; off += wbytes) {
      // Window [off, off+len); row i lives at byte 8 + 4i (rows never straddle a window).
      const uint64_t len = std::min<uint64_t>(wbytes, bytes - off);
      const char* w = f_.map(off, len);
      if (!w) throw std::runtime_error("map failed");
      const uint64_t row0 = off == 0 ? 0 : (off - 8) / 4;
      const uint64_t rowE = std::min<uint64_t>(n_, (off + len - 8) / 4);
      const uint32_t* base = reinterpret_cast<const uint32_t*>(w + (8 + 4 * row0 - off));
      if (off == 0) first_ = base[0];
      uint64_t i = row0;
      if (in_prefix) {
        uint32_t acc = 0;
        const uint32_t f0 = first_;
        // XOR with the expected value, OR-reduced (a wrapped expectation can never match a sorted key)
        for (uint64_t r = row0; r < rowE; ++r) acc |= base[r - row0] ^ (uint32_t)(f0 + (uint32_t)r);
        if (acc == 0) { i = rowE; prev = base[rowE - 1 - row0]; have_prev = true; P_ = rowE; }
        else {
          uint64_t r = row0;
          while (r < rowE && (uint64_t)base[r - row0] == (uint64_t)f0 + r) ++r;
          P_ = r; i = r;
          if (r > row0) { prev = base[r - 1 - row0]; have_prev = true; }
          in_prefix = false;
          begin_suffix();
        }
      }
      if (!in_prefix) {
        for (; i < rowE; ++i) {
          const uint32_t x = base[i - row0];
          if (have_prev && x < prev) throw std::runtime_error("Input not sorted");
          append(i, x);
          prev = x; have_prev = true;
        }
      }
      File::unmap(w, len);
    }
    S_ = n_ - P_;
    lastkey_ = prev;
    if (S_ > 0) finish_suffix();
  }

  int64_t find(uint32_t q) {
    if (q >= first_ && (uint64_t)q - first_ < P_) return (int64_t)(q - first_);
    if (S_ == 0) return -1;
    if (fence_) return find_fence(q);
    const uint32_t p = q >> 16, g = (q >> 8) & 255, r = q & 255;
    const uint64_t B = hdr_[p].base, C = hdr_[p].count;
    if (C == 0) return -1;
    uint64_t L, H;
    range(p, g, B, C, L, H);
    uint64_t lo = L, len = H - L;
    while (len > 0) { const uint64_t half = len >> 1; if (low_[lo + half] < r) { lo += half + 1; len -= half + 1; } else len = half; }
    if (lo < H && low_[lo] == r) return (int64_t)(P_ + lo);
    return -1;
  }

  void find_batch(const uint32_t* keys, int64_t* out, size_t m) {
    if (fence_ || S_ == 0) { for (size_t i = 0; i < m; ++i) out[i] = find(keys[i]); return; }
    for (size_t g0 = 0; g0 < m; g0 += 16) {
      const int cnt = (int)std::min<size_t>(16, m - g0);
      uint64_t L[16], H[16], len[16]; uint8_t r8[16]; bool act[16];
      for (int j = 0; j < cnt; ++j) {                 // prefix, then prefetch Header and Rank
        const uint32_t q = keys[g0 + j];
        act[j] = false;
        if (q >= first_ && (uint64_t)q - first_ < P_) { out[g0 + j] = (int64_t)(q - first_); continue; }
        const uint32_t p = q >> 16;
        CRR_PREFETCH(&hdr_[p]);
        CRR_PREFETCH(&rank_[(uint64_t)p * 256 + ((q >> 8) & 255)]);
        act[j] = true;
      }
      for (int j = 0; j < cnt; ++j) {                 // [L, H), prefetch the middle of Low
        if (!act[j]) continue;
        const uint32_t q = keys[g0 + j];
        const uint32_t p = q >> 16, g = (q >> 8) & 255;
        const uint64_t B = hdr_[p].base, C = hdr_[p].count;
        if (C == 0) { out[g0 + j] = -1; act[j] = false; continue; }
        range(p, g, B, C, L[j], H[j]);
        len[j] = H[j] - L[j]; r8[j] = (uint8_t)(q & 255);
        CRR_PREFETCH(&low_[L[j] + len[j] / 2]);
      }
      bool any = true;                                // one binary-search step per query in turn
      while (any) {
        any = false;
        for (int j = 0; j < cnt; ++j) {
          if (!act[j] || len[j] == 0) continue;
          const uint64_t half = len[j] >> 1;
          if (low_[L[j] + half] < r8[j]) { L[j] += half + 1; len[j] -= half + 1; } else len[j] = half;
          if (len[j]) { CRR_PREFETCH(&low_[L[j] + len[j] / 2]); any = true; }
        }
      }
      for (int j = 0; j < cnt; ++j)
        if (act[j]) out[g0 + j] = (L[j] < H[j] && low_[L[j]] == r8[j]) ? (int64_t)(P_ + L[j]) : -1;
    }
  }

  uint64_t rows() const { return n_; }
  uint64_t core_bytes() const {
    if (fence_) return 8 * fences_.size();
    return S_ ? 8ull * 65536 + 2ull * 65536 * 256 + S_ + 4ull * wide_.size() : 0;
  }
  bool fence_mode() const { return fence_; }
  uint64_t prefix_rows() const { return P_; }

 private:
  void range(uint32_t p, uint32_t g, uint64_t B, uint64_t C, uint64_t& L, uint64_t& H) const {
    const uint64_t b = B - P_;
    if (C >= 65536) {
      uint32_t off; std::memcpy(&off, &rank_[(uint64_t)p * 256], 4);
      const uint32_t* R = wide_.data() + off;
      L = b + R[g]; H = b + (g == 255 ? C : R[g + 1]);
    } else {
      const uint16_t* R = rank_ + (uint64_t)p * 256;
      L = b + R[g]; H = b + (g == 255 ? C : R[g + 1]);
    }
  }
  void begin_suffix() {
    if (fence_) return;
    hdr_.assign(65536, Page{0, 0});                             // Header: zero-initialised
    rank_ = static_cast<uint16_t*>(std::malloc(2ull * 65536 * 256));
    low_ = static_cast<uint8_t*>(std::malloc(std::max<uint64_t>(1, n_ - P_)));
    if (!rank_ || !low_) throw std::runtime_error("Out of memory");
    cur_page_ = -1;
  }
  void append(uint64_t i, uint32_t x) {
    if (fence_) { if ((i - P_) % kFenceStep == 0) fences_.push_back(x); return; }
    const uint64_t s = i - P_;
    low_[s] = (uint8_t)(x & 255);
    if (have_last_ && (x >> 8) == (last_ >> 8)) { last_ = x; return; }   // same group: nothing to record
    const int64_t p = x >> 16; const uint32_t g = (x >> 8) & 255;
    if (p != cur_page_) { if (cur_page_ >= 0) close_page(i); cur_page_ = p; base_ = i; next_group_ = 0; }
    while (next_group_ <= g) start_[next_group_++] = i - base_;
    last_ = x; have_last_ = true;
  }
  void close_page(uint64_t end) {
    const uint64_t count = end - base_;
    while (next_group_ < 256) start_[next_group_++] = count;
    hdr_[cur_page_].base = (uint32_t)base_; hdr_[cur_page_].count = (uint32_t)count;
    uint16_t* R = rank_ + (uint64_t)cur_page_ * 256;
    if (count >= 65536) {
      const uint32_t off = (uint32_t)wide_.size();
      for (int g = 0; g < 256; ++g) wide_.push_back((uint32_t)start_[g]);
      std::memcpy(R, &off, 4);
    } else {
      for (int g = 0; g < 256; ++g) R[g] = (uint16_t)start_[g];
    }
  }
  void finish_suffix() { if (!fence_ && cur_page_ >= 0) close_page(n_); }

  int64_t find_fence(uint32_t q) {
    // fences_[k] = A[P + 4096k]
    if (fences_.empty() || q < fences_[0] || q > lastkey_) return -1;
    const uint64_t j = std::lower_bound(fences_.begin(), fences_.end(), q) - fences_.begin();
    const uint64_t k = j ? j - 1 : 0;
    const uint64_t lo = P_ + kFenceStep * k, hi = std::min<uint64_t>(n_, lo + kFenceStep + 1);
    // lower_bound over rows [lo, hi) through 64 KB views
    uint64_t a = lo, len = hi - lo;
    while (len > 0) { const uint64_t half = len >> 1; if (row(a + half) < q) { a += half + 1; len -= half + 1; } else len = half; }
    if (a < hi && row(a) == q) return (int64_t)a;
    return -1;
  }
  uint32_t row(uint64_t i) {
    const uint64_t u = i / kUnitRows;
    View& v = views_[u % kViewSlots];
    if (!v.base || v.unit != u) {
      File::unmap(v.base, v.len);
      const uint64_t off = u * 4 * kUnitRows;                    // 64 KB aligned
      v.len = std::min<uint64_t>(4 * kUnitRows + 8, f_.bytes() - off);
      v.base = f_.map(off, v.len);
      if (!v.base) throw std::runtime_error("map failed");
      v.unit = u;
    }
    uint32_t x; std::memcpy(&x, v.base + (8 + 4 * i - u * 4 * kUnitRows), 4);
    return x;
  }
  struct View { const char* base = nullptr; uint64_t len = 0, unit = 0; };

  File f_;
  uint64_t n_ = 0, P_ = 0, S_ = 0;
  uint32_t first_ = 0, lastkey_ = 0;
  bool fence_ = false;
  struct Page { uint32_t base, count; };
  std::vector<Page> hdr_;                // Header[p] = (first row of the page, suffix rows): 8 bytes
  uint16_t* rank_ = nullptr;             // 65536 x 256 local ranks
  uint8_t* low_ = nullptr;               // S low bytes
  std::vector<uint32_t> wide_;
  std::vector<uint32_t> fences_;
  View views_[kViewSlots];
  // build state
  int64_t cur_page_ = -1; uint64_t base_ = 0; uint32_t next_group_ = 0; uint64_t start_[256];
  uint32_t last_ = 0; bool have_last_ = false;
};

}  // namespace crr
