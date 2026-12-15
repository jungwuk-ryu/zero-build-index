// Correctness verification of zbi::Index against an independent ground truth.
//   verify <data> exhaustive [buy_reads]
//       every uint32 value 0 .. 2^32-1 (4,294,967,296 queries), in ascending
//       batches of 2^20, ground truth by a merge walk over the keys.
//       ZBI_SINGLE=1: the same values as single find() calls.
//   verify <data> random <count> <seed> [buy_reads] [maxbatch]
//       random mix: present keys at random positions, random uint32 values,
//       neighbours (k-1, k+1) of present keys, and boundary values; issued
//       as single find() calls (maxbatch = 1) or as batches of random size
//       1..maxbatch; ground truth by std::lower_bound on a separate mapping.
//   buy_reads: rent-or-buy price (default policy if omitted; 0 = always map,
//              63 = practically never map).
// Also checks the 64-bit find() edge cases.  Exit code 0 iff no mismatch.
#include "../include/zbi.hpp"
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include <random>
#include <chrono>
#include <algorithm>

static const uint32_t* A; static uint64_t n;
static int64_t truth(uint32_t k) {
  const uint32_t* it = std::lower_bound(A, A + n, k);
  return (it != A + n && *it == k) ? (int64_t)(it - A) : -1;
}
static double secs(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}
int main(int argc, char** argv) {
  if (argc < 3) { fprintf(stderr, "usage: see source\n"); return 2; }
  int fd = open(argv[1], O_RDONLY); if (fd < 0) { perror("open"); return 2; }
  const size_t bytes = (size_t)lseek(fd, 0, SEEK_END);
  const char* base = (const char*)mmap(nullptr, bytes, PROT_READ, MAP_SHARED, fd, 0);
  memcpy(&n, base, 8); A = (const uint32_t*)(base + 8);
  zbi::Index idx; std::string err;
  if (!idx.open(argv[1], &err)) { fprintf(stderr, "open: %s\n", err.c_str()); return 2; }
  if (!strcmp(argv[2], "allkeys")) {
    // every position in a scrambled order, one find() each; optional +-1
    // neighbours; mapping on/off (off = positioned-read path only)
    const bool nb = argc > 3 && atoi(argv[3]);
    if (argc > 4) idx.set_mapping(atoi(argv[4]) != 0);
    const uint64_t P = 2654435761ull;                // odd, not a multiple of 5: coprime with n = 2^9 * 5^8
    // optional split: part j of J covers positions i in [j*n/J, (j+1)*n/J) of the scrambled order
    const uint64_t part = argc > 6 ? strtoull(argv[5], 0, 10) : 0, parts = argc > 6 ? strtoull(argv[6], 0, 10) : 1;
    const uint64_t i0 = n / parts * part, i1 = part + 1 == parts ? n : n / parts * (part + 1);
    uint64_t bad = 0, checked = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (uint64_t i = i0, p = (uint64_t)(((unsigned __int128)i0 * P) % n); i < i1; ++i, p = (p + P) % n) {
      const uint32_t k = A[p];
      uint64_t first = p; while (first > 0 && A[first - 1] == k) --first;
      int64_t got = idx.find(k); ++checked;
      if (got != (int64_t)first && bad++ < 20) fprintf(stderr, "MISMATCH key=%u got=%lld want=%llu\n", k, (long long)got, (unsigned long long)first);
      if (nb) {
        for (int d = -1; d <= 1; d += 2) {
          const uint32_t q = k + (uint32_t)d;
          got = idx.find(q); ++checked;
          const int64_t want = truth(q);
          if (got != want && bad++ < 20) fprintf(stderr, "MISMATCH key=%u got=%lld want=%lld\n", q, (long long)got, (long long)want);
        }
      }
      if (i % 20000000 == 19999999) fprintf(stderr, "  .. %llu M positions, %.0f s, mismatches %llu\n", (unsigned long long)((i + 1) / 1000000), secs(t0), (unsigned long long)bad);
    }
    const zbi::Stats& st = idx.stats();
    if (parts > 1) printf("part %llu/%llu ", (unsigned long long)part, (unsigned long long)parts);
    printf("allkeys %s neighbours=%d: checked=%llu mismatches=%llu time=%.1fs reads=%llu probes=%llu blocks_mapped=%llu dir_slots=%llu\n",
           argv[1], (int)nb, (unsigned long long)checked, (unsigned long long)bad, secs(t0), (unsigned long long)st.reads,
           (unsigned long long)st.probes, (unsigned long long)st.blocks_mapped, (unsigned long long)idx.directory().occupied_slots());
    return bad ? 1 : 0;
  }
  if (getenv("ZBI_NOMAP")) idx.set_mapping(false);
  if (getenv("ZBI_NOTABLE")) idx.set_fine_table(false);    // ladder ablations
  if (getenv("ZBI_NOPACK")) idx.set_packed_table(false);
  if (getenv("ZBI_NOANCHOR")) idx.set_anchors(false);
  if (getenv("ZBI_NOSAM")) idx.set_sampled_model(false);
  const bool exhaustive = !strcmp(argv[2], "exhaustive");
  const int buy_arg = exhaustive ? 3 : 5;
  if (argc > buy_arg) idx.set_buy_reads(atoi(argv[buy_arg]));
  if (const char* e = getenv("ZBI_EXPECT")) idx.expect_queries(strtoull(e, nullptr, 10));   // early certificates
  uint64_t bad = 0, checked = 0, found = 0;
  auto t0 = std::chrono::steady_clock::now();
  // 64-bit API edge cases
  const int64_t edge[] = {INT64_MIN, -4294967296ll, -1, 0, 1, (int64_t)A[0] - 1, A[0], (int64_t)A[0] + 1,
                          (int64_t)A[n - 1] - 1, A[n - 1], (int64_t)A[n - 1] + 1, 4294967295ll, 4294967296ll, INT64_MAX};
  uint64_t edge_found = 0;
  for (int64_t e : edge) {
    const int64_t want = (e < 0 || e > 0xFFFFFFFFll) ? -1 : truth((uint32_t)e);
    const int64_t got = idx.find(e);
    edge_found += want >= 0;
    ++checked; if (got != want) { ++bad; fprintf(stderr, "EDGE MISMATCH key=%lld got=%lld want=%lld\n", (long long)e, (long long)got, (long long)want); }
  }
  if (exhaustive) {
    const size_t B = 1u << 20;
    const char* mode = getenv("ZBI_SINGLE");
    const bool single = mode && atoi(mode) != 0;   // exercise the single-query path (find) instead of batches
    std::vector<uint32_t> keys(B); std::vector<int64_t> out(B);
    uint64_t j = 0;                                    // first index with A[j] >= v
    for (uint64_t v0 = 0; v0 < (1ull << 32); v0 += B) {
      for (size_t i = 0; i < B; ++i) keys[i] = (uint32_t)(v0 + i);
      if (single) for (size_t i = 0; i < B; ++i) out[i] = idx.find(keys[i]);   // one call per value
      else idx.find_batch(keys.data(), out.data(), B);
      for (size_t i = 0; i < B; ++i) {
        const uint32_t v = keys[i];
        while (j < n && A[j] < v) ++j;
        const int64_t want = (j < n && A[j] == v) ? (int64_t)j : -1;
        found += want >= 0;
        if (out[i] != want && bad++ < 20) fprintf(stderr, "MISMATCH key=%u got=%lld want=%lld\n", v, (long long)out[i], (long long)want);
      }
      checked += B;
      if ((v0 >> 20) % 512 == 511) { fprintf(stderr, "  .. %llu/4096 Mi values, %.0f s, mismatches %llu\n", (unsigned long long)((v0 + B) >> 20), secs(t0), (unsigned long long)bad); }
    }
    const zbi::Stats& st = idx.stats();
    printf("exhaustive%s %s: checked=%llu present_values=%llu mismatches=%llu time=%.1fs packed=%llu blocks_mapped=%llu blocks_certified=%llu certified=%llu table=%llu table_fallbacks=%llu model=%llu model_fallbacks=%llu model_bisected=%llu simd=%d\n", single ? " (single)" : "", argv[1],
           (unsigned long long)checked, (unsigned long long)found, (unsigned long long)bad, secs(t0),
           (unsigned long long)st.packed, (unsigned long long)st.blocks_mapped, (unsigned long long)st.blocks_certified, (unsigned long long)st.certified,
           (unsigned long long)st.frt, (unsigned long long)st.frt_fallbacks, (unsigned long long)st.sam,
           (unsigned long long)st.sam_fallbacks, (unsigned long long)st.sam_bisected, idx.simd());
  } else {
    const uint64_t count = strtoull(argv[3], 0, 10);
    std::mt19937_64 rng(strtoull(argv[4], 0, 10));
    const size_t maxbatch = argc > 6 ? (size_t)atoll(argv[6]) : 1;
    std::vector<uint32_t> keys; std::vector<int64_t> out;
    auto gen = [&]() -> uint32_t {
      const uint64_t r = rng() % 10;
      const uint32_t p = A[rng() % n];
      if (r < 4) return p;                                     // present
      if (r < 7) return (uint32_t)rng();                       // random value
      if (r < 8) return p - 1;                                 // left neighbour
      if (r < 9) return p + 1;                                 // right neighbour
      const uint32_t e[] = {0, A[0] - 1, A[0], A[0] + 1, A[n - 1] - 1, A[n - 1], A[n - 1] + 1, 0xFFFFFFFFu};
      return e[rng() % 8];
    };
    const bool fixed_batch = getenv("ZBI_FIXED_BATCH") != nullptr;
    uint64_t done = 0;
    while (done < count) {
      const size_t m = maxbatch <= 1 ? 1 : fixed_batch ? maxbatch : 1 + (size_t)(rng() % maxbatch);
      const size_t len = (size_t)std::min<uint64_t>(m, count - done);
      keys.resize(len); out.resize(len);
      for (size_t i = 0; i < len; ++i) keys[i] = gen();
      if (maxbatch <= 1) out[0] = idx.find(keys[0]);
      else idx.find_batch(keys.data(), out.data(), len);
      for (size_t i = 0; i < len; ++i) {
        const int64_t want = truth(keys[i]);
        found += want >= 0;
        if (out[i] != want && bad++ < 20) fprintf(stderr, "MISMATCH key=%u got=%lld want=%lld\n", keys[i], (long long)out[i], (long long)want);
      }
      done += len; checked += len;
    }
    const zbi::Stats& st = idx.stats();
    printf("random %s: checked=%llu found=%llu mismatches=%llu time=%.1fs reads=%llu probes=%llu blocks_mapped=%llu blocks_certified=%llu certified=%llu table=%llu model=%llu model_fallbacks=%llu model_bisected=%llu packed=%llu overflow=%llu direct=%llu dir_slots=%llu dir_bits=%d\n",
           argv[1], (unsigned long long)checked, (unsigned long long)found, (unsigned long long)bad, secs(t0),
           (unsigned long long)st.reads, (unsigned long long)st.probes, (unsigned long long)st.blocks_mapped,
           (unsigned long long)st.blocks_certified, (unsigned long long)st.certified, (unsigned long long)st.frt,
           (unsigned long long)st.sam, (unsigned long long)st.sam_fallbacks, (unsigned long long)st.sam_bisected,
           (unsigned long long)st.packed, (unsigned long long)st.packed_fallbacks, (unsigned long long)st.direct,
           (unsigned long long)idx.directory().occupied_slots(), idx.directory().bits());
  }
  const auto& st = idx.stats();
  if (st.queries != checked || st.found != found + edge_found) {
    fprintf(stderr, "incorrect query or hit counts\n");
    return 1;
  }
  if (st.price_trials > 8 || st.fast_neighbors > st.price_trials ||
      (st.group_purchases && (!st.group_after || st.fast_neighbors < 6)) ||
      st.anchor_bisect > st.anchor_second || st.anchor_second > st.anchor) {
    fprintf(stderr, "incorrect coverage or anchor counters\n");
    return 1;
  }
  if (const char* path = getenv("ZBI_REQUIRE")) {
    const bool used = (!strcmp(path, "anchors") && st.anchor && st.anchor_samples && st.anchor_second) ||
                      (!strcmp(path, "correction") && st.anchor_bisect) ||
                      (!strcmp(path, "price") && st.price_trials) ||
                      (!strcmp(path, "packed") && st.packed && !idx.sampled_model()) ||
                      (!strcmp(path, "overflow") && st.packed_fallbacks) ||
                      (!strcmp(path, "direct") && st.direct) ||
                      (!strcmp(path, "table") && st.frt && !idx.sampled_model()) ||
                      (!strcmp(path, "deferred") && st.probes && idx.directory().knots_inserted() >= 64 &&
                       !idx.sampled_model() && !idx.fine_table() && !idx.packed_table()) ||
                      (!strcmp(path, "model") && st.sam) ||
                      (!strcmp(path, "cert") && st.certified);
    if (!used) { fprintf(stderr, "required path not reached: %s\n", path); return 1; }
  }
  return bad ? 1 : 0;
}
