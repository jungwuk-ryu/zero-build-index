// Prices of ZBI's tiers on this machine (REPORT section 3.5), measured with
// the real index.  One key per 64 KB block, in random block order, as one
// batch, after expect_queries(Q_decl):
//   dense : every block is mapped at its first access and certified at its
//           first query -> price of tiers 1+3 for the whole file;
//   sparse: every block is mapped (certification fails at the first line)
//           -> price of tier 1 (+ failed certificates); then a second batch
//           of 8192 random keys triggers the table -> its build time.
//   tier_price FILE Q_DECL
#include "../include/zbi.hpp"
#include <fcntl.h>
#include <unistd.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
#include <algorithm>
using clk = std::chrono::steady_clock;
static double ms(clk::time_point a, clk::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }
int main(int argc, char** argv) {
  const char* path = argv[1];
  const uint64_t qdecl = strtoull(argv[2], nullptr, 10);
  int fd = open(path, O_RDONLY);
  uint64_t n = 0; if (pread(fd, &n, 8, 0) != 8) return 1;
  const uint64_t per = 16384, nb = (n + per - 1) / per;
  std::vector<uint32_t> keys(nb);
  for (uint64_t b = 0; b < nb; ++b) {
    uint64_t i = std::min<uint64_t>(n - 1, b * per + 100);
    if (pread(fd, &keys[b], 4, 8 + 4 * i) != 4) return 1;
  }
  std::mt19937_64 rng(20261215);
  std::shuffle(keys.begin(), keys.end(), rng);
  std::vector<uint32_t> rnd(8192);
  uint32_t a0 = 0, an = 0; if (pread(fd, &a0, 4, 8) != 4 || pread(fd, &an, 4, 8 + 4 * (n - 1)) != 4) return 1;
  for (auto& k : rnd) k = a0 + (uint32_t)(rng() % ((uint64_t)an - a0 + 1));
  close(fd);
  std::vector<int64_t> out(std::max<size_t>(nb, rnd.size()));
  zbi::Index ix; std::string err;
  auto t0 = clk::now();
  if (!ix.open(path, &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  ix.expect_queries(qdecl);
  auto t1 = clk::now();
  ix.find_batch(keys.data(), out.data(), keys.size());
  auto t2 = clk::now();
  ix.find_batch(rnd.data(), out.data(), rnd.size());
  auto t3 = clk::now();
  const auto& s = ix.stats();
  printf("open %.3f ms | one key per block (%llu blocks): %.2f ms, mapped %llu, certified %llu | "
         "8192 random keys: %.2f ms, table %d (build %.1f ms) | private %.1f MB\n",
         ms(t0, t1), (unsigned long long)nb, ms(t1, t2), (unsigned long long)s.blocks_mapped,
         (unsigned long long)s.blocks_certified, ms(t2, t3), (int)ix.fine_table(), s.frt_build_ms, ix.private_bytes() / 1e6);
  return 0;
}
