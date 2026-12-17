// Windows primitive costs behind ZBI's rent / buy / certify decisions.  The Windows counterpart of
// bench/io_probe.cpp and bench/tier_price.cpp (Linux only).  Measure on a quiet machine, with the data
// file already in the page cache (AGENTS.md section 5).
//
//   win_prices DATA [CPU] [REPS]       cl /O2 /EHsc /std:c++17 bench\win_prices.cpp
//
// Every line is   name,unit,min,median,max   over REPS repetitions (default 5).
//   pread64_us / pread4k_us   one positioned ReadFile of 64 B / 4 KiB at a random offset (what "rent" costs;
//                             the handle has FILE_FLAG_RANDOM_ACCESS like zbi::KeyFile)
//   seq_read_GBps             ReadFile of the whole file in 1 MiB chunks (what R8 and CRR do at build)
//   map_fault4k_seq_us        first touch of each 4 KiB page of a fresh whole-file view, in order
//   map_fault64k_rand_us      first touch of random 64 KiB blocks of a fresh view (what "buy" costs per block)
//   map_scan_cold_GBps        sum of all keys through a fresh view (faults included; what "certify" pays)
//   map_scan_warm_GBps        the same sum again through the same view (page tables filled)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

static double now() { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
static volatile uint64_t sink;
static void report(const char* name, const char* unit, std::vector<double> v) {
  std::sort(v.begin(), v.end());
  std::printf("%s,%s,%.4g,%.4g,%.4g\n", name, unit, v.front(), v[v.size() / 2], v.back());
  std::fflush(stdout);
}

int main(int argc, char** argv) {
  if (argc < 2) { std::fprintf(stderr, "usage: win_prices DATA [CPU] [REPS]\n"); return 1; }
  if (argc > 2 && std::atoi(argv[2]) >= 0) SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << std::atoi(argv[2]));
  const int reps = argc > 3 ? std::atoi(argv[3]) : 5;
  HANDLE f = CreateFileA(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
  if (f == INVALID_HANDLE_VALUE) { std::fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
  LARGE_INTEGER sz; GetFileSizeEx(f, &sz);
  const uint64_t bytes = (uint64_t)sz.QuadPart, pages = bytes / 4096;
  std::mt19937_64 rng(20261105);
  { std::vector<char> b(1 << 20); DWORD got; OVERLAPPED ov{};            // make sure the file is cached
    for (uint64_t off = 0; off < bytes; off += b.size()) { ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32); ReadFile(f, b.data(), (DWORD)b.size(), &got, &ov); } }

  for (const DWORD win : {64u, 4096u}) {
    std::vector<double> v; std::vector<char> buf(win); const int n = 100000;
    for (int r = 0; r < reps; ++r) {
      std::vector<uint64_t> offs(n); for (auto& o : offs) o = (rng() % (bytes / 4096)) * 4096;
      const double t0 = now(); DWORD got; OVERLAPPED ov{};
      for (int i = 0; i < n; ++i) { ov.Offset = (DWORD)offs[i]; ov.OffsetHigh = (DWORD)(offs[i] >> 32); ReadFile(f, buf.data(), win, &got, &ov); sink += buf[0]; }
      v.push_back((now() - t0) / n * 1e6);
    }
    report(win == 64 ? "pread64_us" : "pread4k_us", "us", v);
  }
  { std::vector<double> v; std::vector<char> b(1 << 20);
    for (int r = 0; r < reps; ++r) {
      HANDLE s = CreateFileA(argv[1], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
      const double t0 = now(); DWORD got; uint64_t total = 0;
      while (ReadFile(s, b.data(), (DWORD)b.size(), &got, nullptr) && got) { total += got; sink += b[0]; }
      v.push_back((double)total / (now() - t0) / 1e9); CloseHandle(s);
    }
    report("seq_read_GBps", "GB/s", v); }

  HANDLE m = CreateFileMappingA(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
  if (!m) { std::fprintf(stderr, "CreateFileMapping failed\n"); return 1; }
  std::vector<double> seq, rnd, cold, warm;
  for (int r = 0; r < reps; ++r) {
    {                                                                          // sequential first touch, 4 KiB pages
      const volatile uint8_t* a = (const volatile uint8_t*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
      const double t0 = now(); uint64_t s = 0;
      for (uint64_t p = 0; p < pages; ++p) s += a[p * 4096];
      seq.push_back((now() - t0) / (double)pages * 1e6); sink += s; UnmapViewOfFile((const void*)a);
    }
    {                                                                          // random 64 KiB blocks, first touch
      const volatile uint8_t* a = (const volatile uint8_t*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
      const uint64_t blocks = bytes / 65536; const int n = (int)std::min<uint64_t>(blocks / 2, 20000);
      std::vector<uint64_t> idx(blocks); for (uint64_t i = 0; i < blocks; ++i) idx[i] = i;
      std::shuffle(idx.begin(), idx.end(), rng);
      const double t0 = now(); uint64_t s = 0;
      for (int i = 0; i < n; ++i) s += a[idx[i] * 65536 + (rng() & 0xFFFF)];
      rnd.push_back((now() - t0) / n * 1e6); sink += s; UnmapViewOfFile((const void*)a);
    }
    {                                                                          // full scan, cold then warm view
      const uint32_t* a = (const uint32_t*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
      const uint64_t words = bytes / 4;
      for (int pass = 0; pass < 2; ++pass) {
        const double t0 = now(); uint64_t s = 0;
        for (uint64_t i = 0; i < words; ++i) s += a[i];
        (pass ? warm : cold).push_back((double)bytes / (now() - t0) / 1e9); sink += s;
      }
      UnmapViewOfFile(a);
    }
  }
  report("map_fault4k_seq_us", "us", seq);
  report("map_fault64k_rand_us", "us", rnd);
  report("map_scan_cold_GBps", "GB/s", cold);
  report("map_scan_warm_GBps", "GB/s", warm);
  return 0;
}
