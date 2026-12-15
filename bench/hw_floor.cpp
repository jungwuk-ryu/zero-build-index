// Primitive costs for the ceiling analysis (REPORT section 3.6).
//   hw_floor open  FILE        : open + fstat in this (fresh) process, us
//   hw_floor scan  FILE MODE   : one full pass over the file from a fresh mapping, ms
//        MODE 0: mmap, vectorized xor-reduce with software prefetch (faults on the way)
//        MODE 1: mmap + MADV_SEQUENTIAL, same loop
//        MODE 2: MAP_POPULATE (timed) + same loop (timed), total printed
//        MODE 3: touch one word per 64 KB region first (timed), then the loop
//   hw_floor fresh FILE N SEED : N random 64-byte preads in this fresh process, us/op
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <immintrin.h>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b) { return std::chrono::duration<double, std::micro>(b - a).count(); }

__attribute__((target("avx2")))
static uint64_t xr_avx2(const uint32_t* a, size_t n) {
  __m256i x0 = _mm256_setzero_si256(), x1 = x0, x2 = x0, x3 = x0;
  size_t i = 0;
  for (; i + 32 <= n; i += 32) {
    _mm_prefetch((const char*)(a + i + 1024), _MM_HINT_T0);   // 4 KB ahead
    _mm_prefetch((const char*)(a + i + 1024 + 16), _MM_HINT_T0);
    x0 = _mm256_xor_si256(x0, _mm256_loadu_si256((const __m256i*)(a + i)));
    x1 = _mm256_xor_si256(x1, _mm256_loadu_si256((const __m256i*)(a + i + 8)));
    x2 = _mm256_xor_si256(x2, _mm256_loadu_si256((const __m256i*)(a + i + 16)));
    x3 = _mm256_xor_si256(x3, _mm256_loadu_si256((const __m256i*)(a + i + 24)));
  }
  x0 = _mm256_xor_si256(_mm256_xor_si256(x0, x1), _mm256_xor_si256(x2, x3));
  alignas(32) uint64_t t[4]; _mm256_store_si256((__m256i*)t, x0);
  uint64_t s = t[0] ^ t[1] ^ t[2] ^ t[3];
  for (; i < n; ++i) s ^= a[i];
  return s;
}

int main(int argc, char** argv) {
  if (argc < 3) { fprintf(stderr, "usage\n"); return 2; }
  const char* mode = argv[1];
  const char* path = argv[2];
  if (!strcmp(mode, "open")) {
    auto t0 = clk::now();
    int fd = open(path, O_RDONLY);
    struct stat st; fstat(fd, &st);
    auto t1 = clk::now();
    printf("open_fstat_us %.3f size %lld\n", us(t0, t1), (long long)st.st_size);
    return 0;
  }
  int fd = open(path, O_RDONLY);
  struct stat st; fstat(fd, &st);
  const size_t sz = (size_t)st.st_size;
  if (!strcmp(mode, "scan")) {
    const int m = atoi(argv[3]);
    auto t0 = clk::now();
    void* p = mmap(nullptr, sz, PROT_READ, MAP_SHARED | (m == 2 ? MAP_POPULATE : 0), fd, 0);
    if (p == MAP_FAILED) { perror("mmap"); return 1; }
    if (m == 1) madvise(p, sz, MADV_SEQUENTIAL);
    auto t1 = clk::now();
    const uint32_t* a = (const uint32_t*)p;
    uint64_t s = 0;
    if (m == 3) { for (size_t off = 0; off < sz; off += 65536) s += ((const volatile uint8_t*)p)[off]; }
    auto t2 = clk::now();
    s ^= xr_avx2(a + 2, (sz - 8) / 4);
    auto t3 = clk::now();
    printf("scan_mode %d total_ms %.2f map_ms %.2f pre_ms %.2f loop_ms %.2f sink %llu\n", m,
           us(t0, t3) / 1000, us(t0, t1) / 1000, us(t1, t2) / 1000, us(t2, t3) / 1000, (unsigned long long)s);
    return 0;
  }
  if (!strcmp(mode, "fresh")) {
    const int N = atoi(argv[3]);
    uint64_t x = strtoull(argv[4], nullptr, 10) | 1;
    alignas(64) static uint8_t buf[64];
    const uint64_t lines = (sz - 64) / 64;
    uint64_t s = 0;
    auto t0 = clk::now();
    double first = 0;
    for (int i = 0; i < N; ++i) {
      x ^= x << 13; x ^= x >> 7; x ^= x << 17;
      if (pread(fd, buf, 64, (off_t)((x % lines) * 64)) != 64) return 1;
      s += buf[0];
      if (i == 0) first = us(t0, clk::now());
    }
    auto t1 = clk::now();
    printf("fresh_pread64 n %d avg_us %.3f first_us %.3f sink %llu\n", N, us(t0, t1) / N, first, (unsigned long long)s);
    return 0;
  }
  return 2;
}
