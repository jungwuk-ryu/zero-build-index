// zbi_r8bench: drop-in counterpart of the team's R8 harness (R8_SOSD/r8_bench.cpp)
// that measures ZBI with the same command line, the same query files, the same
// timing boundaries and the same JSON output, so the team's run_experiment.py
// (see run_experiment.py --bench) can run both on the evaluation machine.
//
//   zbi_r8bench gen    DATA PREFIX PER_CLASS SEED          (identical generator)
//   zbi_r8bench verify DATA HIT MISS HIT_COUNT MISS_COUNT hit|miss
//   zbi_r8bench bench  DATA HIT MISS HIT_COUNT MISS_COUNT hit|miss
//   zbi_r8bench probe  BYTES
//
// Environment (optional):
//   ZBI_METHOD = zbi (default) | bs0 | bs | rs | crr
//                bs, rs = full-pass BinarySearch and ChunkedRS from
//                      bench/baselines.hpp. RS planning is timed too.
//                bs0 = zero-build binary search: map the file and
//                      std::lower_bound, no pass over the data at build.
//                crr = the team's CRR, re-implemented from its report
//                      (compare/crr.hpp); it receives the declared query count
//                      HIT_COUNT + MISS_COUNT, as in the report's fence policy.
//                null = a lower-bound probe, NOT an index: build opens the
//                      file and reads one value (open + one pread); the
//                      search writes each key as its answer. Every exact
//                      method must do at least this inside the same timers
//                      (open the file, read a value, read each key, write
//                      each answer), so its time bounds all of them from
//                      below. Its answers are wrong by design: run it with
//                      "bench" only (compare/null_bound.py).
//   ZBI_CALL   = batch (default) | single
//                batch : one find_batch() call per 64K-query chunk the harness
//                        already holds in memory (16-lane interleaving inside)
//                single: one find() call per key, like the R8 harness loop
// Timing as in r8_bench: build = open + index construction; hit/miss = only the
// search loop over each 64K chunk (query reading, answer checking and checksum
// are outside the timers); total = build + hit + miss.
// Build:  cl /std:c++17 /O2 /EHsc /utf-8 compare\zbi_r8bench.cpp /Fe:build\zbi_bench.exe
//         g++ -O2 -std=c++17 compare/zbi_r8bench.cpp -o build/zbi_r8bench
#include "../include/zbi.hpp"
#include "../include/platform.hpp"
#include "crr.hpp"
#ifdef ZBI_COVERAGE_POLICY
#  include "../bench/baselines.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>
#if !defined(_WIN32)
#  include <fstream>
#endif

using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;
static void need(bool ok, const char* s) { if (!ok) throw std::runtime_error(s); }
static double elapsed(Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }
static std::string utf8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }

// ---------------------------------------------------------------- generator
// Same algorithm as r8_bench.cpp generate(): hits are rows drawn uniformly,
// answered by an independent std::lower_bound; misses are uniform values in
// [A0, An] that are absent (sparse), else values outside the key range (dense).
static void record(std::ofstream& f, std::uint32_t q, std::int64_t a) {
  f.write(reinterpret_cast<char*>(&q), 4); f.write(reinterpret_cast<char*>(&a), 8); need(bool(f), "Write failed");
}
static void generate(const fs::path& data, const fs::path& prefix, std::uint64_t count, std::uint64_t seed) {
  zbi::KeyFile kf; std::string err;
  need(kf.open(utf8(data).c_str(), &err), "Cannot open original");
  const std::uint32_t* keys = kf.map(&err); need(keys != nullptr, "Cannot map file");
  const std::uint64_t n = kf.size(); need(std::is_sorted(keys, keys + n), "Unsorted original");
  auto answer = [&](std::uint32_t q) -> std::int64_t {
    auto p = std::lower_bound(keys, keys + n, q); return p != keys + n && *p == q ? p - keys : -1; };
  fs::path hp = prefix; hp += ".hit.bin"; fs::path mp = prefix; mp += ".miss.bin";
  need(!fs::exists(hp) && !fs::exists(mp), "Query files exist");
  std::ofstream h(hp, std::ios::binary), m(mp, std::ios::binary); need(bool(h) && bool(m), "Cannot create queries");
  h.write(reinterpret_cast<char*>(&count), 8); m.write(reinterpret_cast<char*>(&count), 8);
  bool dense = true;
  for (std::uint64_t i = 1; i < n; ++i) if (std::uint64_t(keys[i]) != std::uint64_t(keys[0]) + i) { dense = false; break; }
  std::mt19937_64 rng(seed);
  for (std::uint64_t i = 0; i < count; ++i) {
    auto pos = std::uniform_int_distribution<std::uint64_t>(0, n - 1)(rng); auto q = keys[pos]; record(h, q, answer(q));
    std::uint32_t absent = 0; bool found = false;
    if (!dense) for (unsigned t = 0; t < 100000; ++t) {
      absent = std::uniform_int_distribution<std::uint32_t>(keys[0], keys[n - 1])(rng);
      if (answer(absent) == -1) { found = true; break; }
    }
    if (!found) {
      bool below = keys[0] > 0 && (keys[n - 1] == UINT32_MAX || (rng() & 1));
      if (below) absent = std::uniform_int_distribution<std::uint32_t>(0, keys[0] - 1)(rng);
      else { need(keys[n - 1] < UINT32_MAX, "Cannot generate absent key");
             absent = std::uniform_int_distribution<std::uint32_t>(keys[n - 1] + 1, UINT32_MAX)(rng); }
    }
    need(answer(absent) == -1, "Oracle miss error"); record(m, absent, -1);
  }
  std::cout << "{\"rows\":" << n << ",\"per_class\":" << count << ",\"dense\":" << (dense ? "true" : "false") << "}\n";
}

// ----------------------------------------------------------- searched index
struct Searcher {
  bool bs0 = false, single = false, use_crr = false, null_probe = false;
  std::uint32_t null_value = 0;         // null only: the one value read
#if defined(_WIN32)
  HANDLE null_file = INVALID_HANDLE_VALUE;
#else
  int null_fd = -1;
#endif
  std::uint64_t declared_q = 0;
  zbi::Index zbi;
  crr::Index crr;
#ifdef ZBI_COVERAGE_POLICY
  base::BinarySearch bs;
  base::ChunkedRS rs;
  bool use_bs = false, use_rs = false;
#endif
  zbi::KeyFile kf;                       // bs0 only
  const std::uint32_t* A = nullptr; std::uint64_t n = 0;
  void build(const fs::path& data) {
    std::string err;
    if (null_probe) {                    // the least work before any exact answer
#if defined(_WIN32)
      null_file = CreateFileW(data.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      need(null_file != INVALID_HANDLE_VALUE, "Cannot open data file");
      OVERLAPPED ov{}; ov.Offset = 8; DWORD got = 0;
      need(ReadFile(null_file, &null_value, 4, &got, &ov) && got == 4, "Cannot read data file");
#else
      null_fd = ::open(data.c_str(), O_RDONLY | O_CLOEXEC);
      need(null_fd >= 0, "Cannot open data file");
      need(::pread(null_fd, &null_value, 4, 8) == 4, "Cannot read data file");
#endif
      return;
    }
#ifdef ZBI_COVERAGE_POLICY
    if (use_bs) { need(bs.build(utf8(data).c_str(), &err), "BS build failed"); return; }
    if (use_rs) { need(rs.build(utf8(data).c_str(), &err), "RS build failed"); return; }
#endif
    if (use_crr) { crr.build(utf8(data).c_str(), declared_q); return; }
    if (!bs0) {
      need(zbi.open(utf8(data).c_str(), &err), "Cannot open data file");
      if (!std::getenv("ZBI_NOHINT")) zbi.expect_queries(declared_q);   // the same declared Q that CRR's build receives
      return;
    }
    need(kf.open(utf8(data).c_str(), &err), "Cannot open data file");
    A = kf.map(&err); need(A != nullptr, "Cannot map data file"); n = kf.size();
  }
  void run(const std::uint32_t* keys, std::int64_t* out, std::size_t m) {
    if (null_probe) { for (std::size_t i = 0; i < m; ++i) out[i] = (std::int64_t)keys[i]; return; }
#ifdef ZBI_COVERAGE_POLICY
    if (use_bs) { bs.find_batch(keys, out, m); return; }
    if (use_rs) {
      rs.plan(keys, m);
      if (single) for (std::size_t i = 0; i < m; ++i) out[i] = rs.find(keys[i]);
      else rs.find_batch(keys, out, m);
      return;
    }
#endif
    if (use_crr) {
      if (single) for (std::size_t i = 0; i < m; ++i) out[i] = crr.find(keys[i]);
      else crr.find_batch(keys, out, m);
    } else if (bs0) {
      for (std::size_t i = 0; i < m; ++i) {
        const std::uint32_t* p = std::lower_bound(A, A + n, keys[i]);
        out[i] = (p != A + n && *p == keys[i]) ? (std::int64_t)(p - A) : -1;
      }
    } else if (single) {
      for (std::size_t i = 0; i < m; ++i) out[i] = zbi.find((std::int64_t)keys[i]);
    } else {
      zbi.find_batch(keys, out, m);
    }
  }
  std::uint64_t core_bytes() const {
#ifdef ZBI_COVERAGE_POLICY
    if (use_rs) return rs.core_bytes();
    if (use_bs) return 0;
#endif
    return null_probe ? 0 : use_crr ? crr.core_bytes() : bs0 ? 0 : zbi.private_bytes();
  }
  std::uint64_t rows() const {
#ifdef ZBI_COVERAGE_POLICY
    if (use_rs) return rs.rows();
    if (use_bs) return bs.rows();
#endif
    return null_probe ? null_value : use_crr ? crr.rows() : bs0 ? n : zbi.size();
  }
  const char* name() const {
#ifdef ZBI_COVERAGE_POLICY
    if (use_rs) return single ? "rs-single" : "rs";
    if (use_bs) return "bs";
#endif
    return null_probe ? "null" : use_crr ? (single ? "crr-single" : "crr") : bs0 ? "bs0" : (single ? "zbi-single" : "zbi");
  }
};

struct Result { double ms = 0; std::uint64_t checksum = 0, mismatches = 0; };
static Result search(Searcher& s, const fs::path& path, std::uint64_t count, bool verify) {
  std::ifstream f(path, std::ios::binary); std::uint64_t n = 0;
  need(bool(f.read(reinterpret_cast<char*>(&n), 8)), "Bad query header");
  need(n <= (UINT64_MAX - 8) / 12 && fs::file_size(path) == 8 + 12 * n && count <= n, "Bad query length/count");
  constexpr std::size_t B = 65536; std::vector<unsigned char> bytes(B * 12); std::vector<std::uint32_t> keys(B);
  std::vector<std::int64_t> answers(B), expected(B); Result r;
  for (std::uint64_t done = 0; done < count;) {
    auto take = static_cast<std::size_t>(std::min<std::uint64_t>(B, count - done));
    need(bool(f.read(reinterpret_cast<char*>(bytes.data()), (std::streamsize)(take * 12))), "Query read failed");
    for (std::size_t i = 0; i < take; ++i) { std::memcpy(&keys[i], bytes.data() + i * 12, 4); std::memcpy(&expected[i], bytes.data() + i * 12 + 4, 8); }
    auto begin = Clock::now();
    s.run(keys.data(), answers.data(), take);
    r.ms += elapsed(begin, Clock::now());
    for (std::size_t i = 0; i < take; ++i) { r.checksum += static_cast<std::uint64_t>(answers[i]) + 1; if (verify) r.mismatches += answers[i] != expected[i]; }
    done += take;
  }
  return r;
}

static int real_main(const std::vector<fs::path>& argv) {
  const std::size_t argc = argv.size();
  need(argc >= 2, "Use gen / verify / bench");
  const std::string mode = argv[1].string();
  if (mode == "probe") {                 // checks that the external memory limit is effective
    need(argc == 3, "probe BYTES"); auto bytes = std::stoull(argv[2].string());
    auto p = static_cast<volatile unsigned char*>(zbi::zalloc(static_cast<std::size_t>(bytes)));
    if (!p) { std::cerr << "Allocation rejected\n"; return 7; }
    for (std::uint64_t i = 0; i < bytes; i += 4096) p[i] = 1;
    zbi::zfree(const_cast<unsigned char*>(p)); std::cout << "{\"allocation_ok\":true}\n"; return 0;
  }
  if (mode == "gen") {
    need(argc == 6, "gen DATA PREFIX PER_CLASS SEED");
    generate(argv[2], argv[3], std::stoull(argv[4].string()), std::stoull(argv[5].string())); return 0;
  }
  need((mode == "bench" || mode == "verify") && argc == 8, "bench|verify DATA HIT MISS HIT_COUNT MISS_COUNT hit|miss");
  Searcher s;
  if (const char* e = std::getenv("ZBI_METHOD")) {
#ifdef ZBI_COVERAGE_POLICY
    s.use_bs = std::strcmp(e, "bs") == 0;
    s.use_rs = std::strcmp(e, "rs") == 0;
#endif
    s.bs0 = std::strcmp(e, "bs0") == 0; s.use_crr = std::strcmp(e, "crr") == 0; s.null_probe = std::strcmp(e, "null") == 0;
  }
  if (const char* e = std::getenv("ZBI_CALL")) s.single = std::strcmp(e, "single") == 0;
#ifdef ZBI_SAMPLED_MODEL
  // Ladder ablations, set before the timer (both settings survive open()).
  if (std::getenv("ZBI_NOSAM")) s.zbi.set_sampled_model(false);
  if (std::getenv("ZBI_NOTABLE")) s.zbi.set_fine_table(false);
#ifdef ZBI_PACKED_TABLE
  if (std::getenv("ZBI_NOPACK")) s.zbi.set_packed_table(false);
#endif
#endif
#ifdef ZBI_COVERAGE_POLICY
  if (std::getenv("ZBI_NOANCHOR")) s.zbi.set_anchors(false);
  if (std::getenv("ZBI_NOCOVERAGE")) s.zbi.set_coverage_policy(false);
#endif
  auto nh = std::stoull(argv[5].string()), nm = std::stoull(argv[6].string());
  s.declared_q = nh + nm;
  if (const char* e = std::getenv("ZBI_DECLARE")) s.declared_q = std::strtoull(e, nullptr, 10);   // experiments: override the declaration
  auto start = Clock::now(); s.build(argv[2]); auto built = Clock::now();
  const bool verify = mode == "verify"; Result h, m;
  if (argv[7].string() == "hit") { h = search(s, argv[3], nh, verify); m = search(s, argv[4], nm, verify); }
  else { need(argv[7].string() == "miss", "Invalid order"); m = search(s, argv[4], nm, verify); h = search(s, argv[3], nh, verify); }
  const platform::MemInfo mi = platform::memory_info();
  std::cout << std::setprecision(12) << "{\"method\":\"" << s.name() << "\""
            << ",\"rows\":" << s.rows() << ",\"core_bytes\":" << s.core_bytes()
            << ",\"build_ms\":" << elapsed(start, built) << ",\"hit_ms\":" << h.ms << ",\"miss_ms\":" << m.ms
            << ",\"total_ms\":" << elapsed(start, built) + h.ms + m.ms << ",\"end_to_end_ms\":" << elapsed(start, Clock::now())
            << ",\"peak_working_set_bytes\":" << (std::uint64_t)(mi.peak_ws_mb * 1e6)
            << ",\"peak_pagefile_bytes\":" << (std::uint64_t)(mi.peak_private_mb * 1e6)
            << ",\"hit_checksum\":" << h.checksum << ",\"miss_checksum\":" << m.checksum << ",\"mismatches\":";
  if (verify) std::cout << h.mismatches + m.mismatches; else std::cout << "null";
  std::cout << "}\n";
#ifdef ZBI_SAMPLED_MODEL
  if (std::getenv("ZBI_STATS") && std::strncmp(s.name(), "zbi", 3) == 0) {   // after the timers: which tiers answered
    const zbi::Stats& st = s.zbi.stats();
    std::cerr << "{\"queries\":" << st.queries << ",\"out_of_range\":" << st.out_of_range << ",\"reads\":" << st.reads
              << ",\"probes\":" << st.probes << ",\"blocks_mapped\":" << st.blocks_mapped << ",\"certified\":" << st.certified
              << ",\"model\":" << st.sam << ",\"model_fallbacks\":" << st.sam_fallbacks << ",\"model_bisected\":" << st.sam_bisected << ",\"model_build_ms\":" << st.sam_build_ms
#ifdef ZBI_PACKED_TABLE
#ifdef ZBI_COVERAGE_POLICY
              << ",\"anchors\":" << st.anchor << ",\"anchor_second\":" << st.anchor_second << ",\"anchor_bisect\":" << st.anchor_bisect
              << ",\"anchor_samples\":" << st.anchor_samples
              << ",\"trials\":" << st.price_trials << ",\"fast\":" << st.fast_neighbors
              << ",\"group_after\":" << st.group_after << ",\"group_purchases\":" << st.group_purchases
#endif
              << ",\"packed\":" << st.packed << ",\"packed_build_ms\":" << st.packed_build_ms
              << ",\"packed_fallbacks\":" << st.packed_fallbacks << ",\"direct\":" << st.direct
#endif
              << ",\"table\":" << st.frt << ",\"table_fallbacks\":" << st.frt_fallbacks << ",\"table_build_ms\":" << st.frt_build_ms << "}\n";
  }
#endif
  return verify && (h.mismatches + m.mismatches) ? 3 : 0;
}

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
  try { return real_main(std::vector<fs::path>(argv, argv + argc)); }
  catch (const std::exception& e) { std::cerr << "ERROR: " << e.what() << '\n'; return 1; }
}
#else
int main(int argc, char** argv) {
  try { return real_main(std::vector<fs::path>(argv, argv + argc)); }
  catch (const std::exception& e) { std::cerr << "ERROR: " << e.what() << '\n'; return 1; }
}
#endif
