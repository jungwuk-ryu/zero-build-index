// Benchmark harness (one measured run per process, as in the mid-term report).
//   bench <zbi|bs|rs> <data> <queries.bin> <mode> <order> [--mem-limit MB] [--cpu N]
//   mode : batch    = each phase's keys go to the method in bundles of 2^20
//          single   = one call per key
//          cmdN     = commands of N keys (e.g. cmd100), one call per command
//   order: 0 = present keys first, 1 = absent keys first
// Prints one CSV line:
//   method,mode,Q,build_us,present_us,absent_us,total_us,errors,checksum,peak_ws_mb,private_mb
// Timed: build (+ query planning for rs, as in the report), the present
// phase, the absent phase.  Not timed: loading query bundles from the query
// file and checking answers against the ground truth stored in it.
#include "../include/zbi.hpp"
#include "../include/platform.hpp"
#include "baselines.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
#include <chrono>
using clk = std::chrono::steady_clock;
static double us_since(clk::time_point a) { return std::chrono::duration<double, std::micro>(clk::now() - a).count(); }
static int seek64(FILE* f, uint64_t off) {
#if defined(_WIN32)
  return _fseeki64(f, (long long)off, SEEK_SET);
#else
  return fseeko(f, (off_t)off, SEEK_SET);
#endif
}
struct QFile {
  FILE* f = nullptr; uint64_t Q = 0;
  bool open(const char* p) { f = fopen(p, "rb"); return f && fread(&Q, 8, 1, f) == 1; }
  void keys(uint64_t from, uint64_t cnt, uint32_t* out) { seek64(f, 8 + 4 * from); if (fread(out, 4, cnt, f) != cnt) abort(); }
  void answers(uint64_t from, uint64_t cnt, int64_t* out) { seek64(f, 8 + 4 * Q + 8 * from); if (fread(out, 8, cnt, f) != cnt) abort(); }
};
template <class M>
static void run(M& m, const char* name, const char* data, QFile& qf, size_t cmd, const char* mode, int order, bool has_plan) {
  const uint64_t Q = qf.Q, P = (Q + 1) / 2;
  const size_t kBundle = size_t(1) << 20;
  std::vector<uint32_t> kb(kBundle); std::vector<int64_t> rb(kBundle), eb(kBundle);
  std::string err;
  auto t0 = clk::now();
  if (!m.build(data, &err)) { fprintf(stderr, "build failed: %s\n", err.c_str()); exit(1); }
  double build = us_since(t0), phase[2] = {0, 0};
  uint64_t errors = 0, checksum = 0;
  for (int ph = 0; ph < 2; ++ph) {
    const int which = order ? 1 - ph : ph;               // 0 = present block, 1 = absent block
    const uint64_t from = which ? P : 0, cnt = which ? Q - P : P;
    for (uint64_t off = 0; off < cnt; off += kBundle) {
      const uint64_t len = std::min<uint64_t>(kBundle, cnt - off);
      qf.keys(from + off, len, kb.data());
      const size_t step = cmd ? cmd : (size_t)len;
      for (uint64_t c = 0; c < len; c += step) {
        const size_t l = (size_t)std::min<uint64_t>(step, len - c);
        if (has_plan) { auto t = clk::now(); m.plan(kb.data() + c, l); build += us_since(t); }
        auto t = clk::now();
        m.find_batch(kb.data() + c, rb.data() + c, l);
        phase[which] += us_since(t);
      }
      qf.answers(from + off, len, eb.data());
      for (uint64_t i = 0; i < len; ++i) { errors += rb[i] != eb[i]; checksum += (uint64_t)rb[i]; }
    }
  }
  const platform::MemInfo mi = platform::memory_info();
  printf("%s,%s,%llu,%.3f,%.3f,%.3f,%.3f,%llu,%llu,%.1f,%.1f\n", name, mode,
         (unsigned long long)Q, build, phase[0], phase[1], build + phase[0] + phase[1],
         (unsigned long long)errors, (unsigned long long)checksum, mi.peak_ws_mb, mi.private_mb);
}
struct ZbiM {
  zbi::Index idx;
  uint64_t expect = 0;   // batch mode: the query file's size, given as a prediction (ZBI_NOHINT=1: none)
  bool build(const char* p, std::string* e) {
    const bool ok = idx.open(p, e);
    if (const char* b = getenv("ZBI_BUY")) idx.set_buy_reads(atoi(b));
    if (const char* b = getenv("ZBI_NOMAP")) idx.set_mapping(atoi(b) == 0);
    if (getenv("ZBI_NOTABLE")) idx.set_fine_table(false);   // ablation: no tier 4
    if (getenv("ZBI_NOSAM")) idx.set_sampled_model(false);   // ablation: no tier 3b
    if (getenv("ZBI_NOPACK")) idx.set_packed_table(false);
    if (getenv("ZBI_NOANCHOR")) idx.set_anchors(false);
    if (getenv("ZBI_NOCOVERAGE")) idx.set_coverage_policy(false);
    if (ok && expect && !getenv("ZBI_NOHINT")) idx.expect_queries(expect);
    return ok;
  }
  void find_batch(const uint32_t* k, int64_t* o, size_t m) { idx.find_batch(k, o, m); }
  void plan(const uint32_t*, size_t) {}
};
int main(int argc, char** argv) {
  if (argc < 6) { fprintf(stderr, "usage: bench <zbi|bs|rs> <data> <queries.bin> <batch|single|cmdN> <order> [--mem-limit MB] [--cpu N]\n"); return 1; }
  const std::string method = argv[1]; const char* mode = argv[4]; const int order = atoi(argv[5]);
  size_t cmd = 0;
  if (!strcmp(mode, "single")) cmd = 1;
  else if (!strncmp(mode, "cmd", 3)) cmd = (size_t)atoll(mode + 3);
  uint64_t mem_mb = 512; int cpu = -1;
  for (int i = 6; i + 1 < argc; i += 2) {
    if (!strcmp(argv[i], "--mem-limit")) mem_mb = strtoull(argv[i + 1], nullptr, 10);
    else if (!strcmp(argv[i], "--cpu")) cpu = atoi(argv[i + 1]);
  }
  std::string msg;
  if (!platform::apply_memory_limit(mem_mb, &msg)) fprintf(stderr, "warning: %s\n", msg.c_str());
  if (cpu >= 0 && !platform::pin_cpu(cpu)) fprintf(stderr, "warning: cannot pin to CPU %d\n", cpu);
  QFile qf; if (!qf.open(argv[3])) { fprintf(stderr, "bad query file\n"); return 1; }
  if (method == "zbi") { ZbiM m; if (cmd == 0) m.expect = qf.Q; run(m, "zbi", argv[2], qf, cmd, mode, order, false); }
  else if (method == "bs") { base::BinarySearch m; run(m, "bs", argv[2], qf, cmd, mode, order, false); }
  else if (method == "rs") { base::ChunkedRS m; run(m, "rs", argv[2], qf, cmd, mode, order, true); }
  else { fprintf(stderr, "unknown method\n"); return 1; }
  return 0;
}
