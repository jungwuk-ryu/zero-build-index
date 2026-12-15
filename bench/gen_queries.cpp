// Untimed query generator: Q/2 present keys (random positions) + Q/2 absent
// keys (dense: outside [A0,An]; sparse: random uint32 not in the data), with
// ground-truth answers from std::lower_bound (first occurrence, -1 if absent).
// File: uint64 Q | Q x uint32 keys (present block, then absent block) | Q x int64 answers
#include "../include/zbi.hpp"
#include <cstdio>
#include <vector>
#include <random>
#include <algorithm>
int main(int argc, char** argv) {
  if (argc < 5) { fprintf(stderr, "usage: gen_queries <data> <Q> <seed> <out>\n"); return 1; }
  zbi::KeyFile f; std::string err;
  if (!f.open(argv[1], &err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  const uint32_t* A = f.map(&err); const uint64_t n = f.size();
  const uint64_t Q = strtoull(argv[2], 0, 10); std::mt19937_64 rng(strtoull(argv[3], 0, 10));
  const uint64_t P = (Q + 1) / 2, B = Q - P;
  FILE* o = fopen(argv[4], "wb"); fwrite(&Q, 8, 1, o);
  std::vector<uint32_t> keys; keys.reserve(1 << 20);
  std::vector<int64_t> ans; ans.reserve(Q);
  auto flush = [&]() { fwrite(keys.data(), 4, keys.size(), o); keys.clear(); };
  for (uint64_t i = 0; i < P; ++i) {
    const uint64_t p = rng() % n; const uint32_t k = A[p];
    keys.push_back(k); ans.push_back(std::lower_bound(A, A + n, k) - A);
    if (keys.size() == (1u << 20)) flush();
  }
  for (uint64_t i = 0; i < B; ++i) {
    uint32_t k;
    for (;;) { k = (uint32_t)rng(); if (!std::binary_search(A, A + n, k)) break; }
    keys.push_back(k); ans.push_back(-1);
    if (keys.size() == (1u << 20)) flush();
  }
  flush();
  fwrite(ans.data(), 8, ans.size(), o);
  fclose(o);
  fprintf(stderr, "wrote %s: Q=%llu (present %llu, absent %llu)\n", argv[4], (unsigned long long)Q, (unsigned long long)P, (unsigned long long)B);
  return 0;
}
