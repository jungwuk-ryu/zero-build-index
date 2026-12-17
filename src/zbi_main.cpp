// =============================================================================
//  zbi — interactive key-position search over a SOSD uint32 file using ZBI
//
//  usage:  zbi <sosd_uint32_file> [--mem-limit MB] [--cpu N] [--quiet]
//
//  Commands (one per line on stdin):
//    <k1> <k2> ...            search the keys (integers separated by spaces,
//                             commas or tabs); prints one position per key:
//                             0-based index of the first occurrence, or -1
//    find <k1> <k2> ...       same as above
//    file <in.txt> [out.txt]  search every integer in a text file as one batch;
//                             positions are written to out.txt (one per line)
//    stats                    build time, search time, total, memory
//    help | quit | exit
//
//  Timing: build = opening the file and creating the index (ZBI: O(1)),
//  search = time spent inside the index for each command (parsing and
//  printing are excluded and reported separately by `stats`).
//  --mem-limit applies the limit to this process: a Windows Job object
//  (JOB_OBJECT_LIMIT_PROCESS_MEMORY = committed private memory) or, on
//  POSIX, RLIMIT_DATA.  Default 512 MB; 0 disables it.
// =============================================================================
#include "../include/zbi.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <string>
#include <vector>
#include "../include/platform.hpp"

using Clock = std::chrono::steady_clock;
static double us_between(Clock::time_point a, Clock::time_point b) {
  return std::chrono::duration<double, std::micro>(b - a).count();
}
using platform::MemInfo;
using platform::memory_info;

// ---------------------------------------------------------------- parsing
// A UTF-8 byte order mark is not part of the first token.  Windows PowerShell 5.1 prepends one to
// text piped to a program (seen on Windows 11 with `"18 41" | zbi.exe`), and Notepad saves one in files.
static const char* skip_bom(const char* s) {
  return (s[0] == '\xEF' && s[1] == '\xBB' && s[2] == '\xBF') ? s + 3 : s;   // NUL-terminated: reads stop at the first mismatch
}

// Splits a line into integers.  Returns false on a token that is not an integer.
static bool parse_ints(const char* s, std::vector<int64_t>& out, std::string* bad) {
  s = skip_bom(s);
  while (*s) {
    while (*s && (std::isspace((unsigned char)*s) || *s == ',' || *s == ';')) ++s;
    if (!*s) break;
    char* end; errno = 0;
    const long long v = std::strtoll(s, &end, 10);
    if (end == s || (*end && !std::isspace((unsigned char)*end) && *end != ',' && *end != ';')) {
      const char* e = s; while (*e && !std::isspace((unsigned char)*e)) ++e;
      *bad = std::string(s, e); return false;
    }
    out.push_back(errno == ERANGE ? (v < 0 ? INT64_MIN : INT64_MAX) : (int64_t)v);
    s = end;
  }
  return true;
}

// ---------------------------------------------------------------- session
struct Session {
  zbi::Index index;
  double build_us = 0, search_us = 0, io_us = 0;
  uint64_t queries = 0, found = 0, commands = 0;
  std::vector<uint32_t> k32;
  std::vector<int64_t> pos;
  std::vector<size_t> slot;

  // Answers keys[0..m) into res; returns the search time in microseconds.
  double search(const int64_t* keys, size_t m, int64_t* res) {
    k32.clear(); slot.clear();
    for (size_t i = 0; i < m; ++i) {
      if (keys[i] >= 0 && keys[i] <= 0xFFFFFFFFll) { k32.push_back((uint32_t)keys[i]); slot.push_back(i); }
      else res[i] = -1;
    }
    pos.resize(k32.size());
    const Clock::time_point t0 = Clock::now();
    index.find_batch(k32.data(), pos.data(), k32.size());
    const Clock::time_point t1 = Clock::now();
    for (size_t j = 0; j < k32.size(); ++j) res[slot[j]] = pos[j];
    for (size_t i = 0; i < m; ++i) found += res[i] >= 0;
    queries += m; ++commands;
    const double us = us_between(t0, t1);
    search_us += us;
    return us;
  }
  void print_stats() const {
    const MemInfo mi = memory_info();
    const zbi::Stats& st = index.stats();
    std::printf("# build %.3f us | search %.3f us | build+search %.3f us | %llu queries in %llu commands (%llu found, %llu absent)\n",
                build_us, search_us, build_us + search_us, (unsigned long long)queries, (unsigned long long)commands,
                (unsigned long long)found, (unsigned long long)(queries - found));
    std::printf("# index: n=%llu keys [%u .. %u], directory %llu slots (%llu bytes), positioned reads %llu, mapped probes %llu, mapped blocks %llu, certified blocks %llu (%llu answers)\n",
                (unsigned long long)index.size(), index.min_key(), index.max_key(),
                (unsigned long long)index.directory().occupied_slots(), (unsigned long long)index.private_bytes(),
                (unsigned long long)st.reads, (unsigned long long)st.probes, (unsigned long long)st.blocks_mapped,
                (unsigned long long)st.blocks_certified, (unsigned long long)st.certified);
    if (st.price_trials)
      std::printf("# coverage: %llu of %llu neighbours, break-even %llu queries, purchases %llu\n",
                  (unsigned long long)st.fast_neighbors, (unsigned long long)st.price_trials,
                  (unsigned long long)st.group_after, (unsigned long long)st.group_purchases);
    if (st.anchor_samples)
      std::printf("# block anchors: %llu samples, %llu answers (%llu second windows, %llu bisected)\n",
                  (unsigned long long)st.anchor_samples, (unsigned long long)st.anchor,
                  (unsigned long long)st.anchor_second, (unsigned long long)st.anchor_bisect);
    if (st.sam_build_ms > 0)
      std::printf("# sampled model: built in %.1f ms, %llu answers (%llu in the neighbour line, %llu bisected)\n",
                  st.sam_build_ms, (unsigned long long)st.sam, (unsigned long long)(st.sam_fallbacks - st.sam_bisected),
                  (unsigned long long)st.sam_bisected);
    if (index.packed_table())
      std::printf("# packed radix leaves: built in %.1f ms, %llu answers (%llu overflow searches)\n",
                  st.packed_build_ms, (unsigned long long)st.packed, (unsigned long long)st.packed_fallbacks);
    else if (index.fine_table())
      std::printf("# fine radix table: built in %.1f ms, %llu answers (%llu bisected in the slot)\n",
                  st.frt_build_ms, (unsigned long long)st.frt, (unsigned long long)st.frt_fallbacks);
    else
      std::printf("# fine radix table: not built (it is bought only once the probed queries have paid for it)\n");
    std::printf("# memory: private %.1f MB (peak %.1f MB), working set %.1f MB (peak %.1f MB); parse/print %.1f us\n",
                mi.private_mb, mi.peak_private_mb, mi.ws_mb, mi.peak_ws_mb, io_us);
  }
};

static void help() {
  std::printf("commands:\n"
              "  <k1> <k2> ...            positions of the keys (first occurrence, -1 if absent)\n"
              "  find <k1> <k2> ...       same\n"
              "  file <in.txt> [out.txt]  search all integers of a text file as one batch\n"
              "  stats                    timing and memory summary\n"
              "  help | quit | exit\n");
}

static bool run_file(Session& S, const char* in, const char* out_path, bool quiet) {
  FILE* f = std::fopen(in, "rb");
  if (!f) { std::printf("error: cannot open %s\n", in); return false; }
  FILE* o = nullptr;
  if (out_path && !(o = std::fopen(out_path, "wb"))) { std::fclose(f); std::printf("error: cannot create %s\n", out_path); return false; }
  const size_t kChunk = size_t(1) << 20;        // bounded memory: 1 Mi keys per batch
  std::vector<int64_t> keys, res;
  std::string carry, bad;
  std::vector<char> buf(1 << 20);
  uint64_t total = 0, hit = 0, checksum = 0;
  double us = 0;
  auto flush = [&]() {
    if (keys.empty()) return;
    res.resize(keys.size());
    us += S.search(keys.data(), keys.size(), res.data());
    for (int64_t r : res) { hit += r >= 0; checksum += (uint64_t)r; }
    if (o) for (int64_t r : res) std::fprintf(o, "%lld\n", (long long)r);
    total += keys.size(); keys.clear();
  };
  const Clock::time_point t0 = Clock::now();
  size_t got;
  while ((got = std::fread(buf.data(), 1, buf.size(), f)) > 0) {
    size_t cut = got;                            // keep a token split across reads
    while (cut > 0 && !std::isspace((unsigned char)buf[cut - 1]) && buf[cut - 1] != ',') --cut;
    std::string text = carry + std::string(buf.data(), cut);
    carry.assign(buf.data() + cut, got - cut);
    if (!parse_ints(text.c_str(), keys, &bad)) { std::printf("error: not an integer: %s\n", bad.c_str()); break; }
    if (keys.size() >= kChunk) flush();
  }
  if (!carry.empty() && !parse_ints(carry.c_str(), keys, &bad)) std::printf("error: not an integer: %s\n", bad.c_str());
  flush();
  std::fclose(f); if (o) std::fclose(o);
  S.io_us += us_between(t0, Clock::now()) - us;
  (void)quiet;
  std::printf("# file %s: %llu keys, %llu found, %llu absent, checksum %llu, search %.3f us (%.4f us/key)\n", in,
                (unsigned long long)total, (unsigned long long)hit, (unsigned long long)(total - hit),
                (unsigned long long)checksum, us, total ? us / total : 0.0);
  return true;
}

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <sosd_uint32_file> [--mem-limit MB] [--cpu N] [--quiet]\n", argv[0]);
    return 2;
  }
  const char* path = nullptr;
  uint64_t mem_mb = 512; int cpu = -1; bool quiet = false;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--mem-limit") && i + 1 < argc) mem_mb = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--cpu") && i + 1 < argc) cpu = std::atoi(argv[++i]);
    else if (!std::strcmp(argv[i], "--quiet")) quiet = true;
    else path = argv[i];
  }
  std::string msg;
  if (!platform::apply_memory_limit(mem_mb, &msg)) std::fprintf(stderr, "warning: %s\n", msg.c_str());
  if (cpu >= 0 && !platform::pin_cpu(cpu)) std::fprintf(stderr, "warning: cannot pin to CPU %d\n", cpu);

  static Session S;
  std::string err;
  const Clock::time_point t0 = Clock::now();
  const bool ok = path && S.index.open(path, &err);
  S.build_us = us_between(t0, Clock::now());
  if (!ok) { std::fprintf(stderr, "error: %s\n", path ? err.c_str() : "no data file"); return 1; }
  if (!quiet) {
    std::printf("# ZBI ready: %s, n=%llu, keys %u..%u, build %.3f us (%s)\n", path,
                (unsigned long long)S.index.size(), S.index.min_key(), S.index.max_key(), S.build_us, msg.c_str());
    std::printf("# type keys separated by spaces, or 'help'\n");
  }
  std::fflush(stdout);

  std::string line;
  std::vector<int64_t> keys, res;
  char chunk[1 << 16];
  for (;;) {
    line.clear();
    bool eof = true;
    while (std::fgets(chunk, sizeof chunk, stdin)) {    // lines of any length
      eof = false;
      line += chunk;
      if (!line.empty() && line.back() == '\n') break;
    }
    if (eof && line.empty()) break;
    const Clock::time_point p0 = Clock::now();
    const char* s = skip_bom(line.c_str());
    while (*s && std::isspace((unsigned char)*s)) ++s;
    if (!*s) continue;
    if (!std::strncmp(s, "quit", 4) || !std::strncmp(s, "exit", 4)) break;
    if (!std::strncmp(s, "help", 4)) { help(); std::fflush(stdout); continue; }
    if (!std::strncmp(s, "stats", 5)) { S.print_stats(); std::fflush(stdout); continue; }
    if (!std::strncmp(s, "file", 4) && std::isspace((unsigned char)s[4])) {
      char in[4096] = {0}, out[4096] = {0};
      const int nf = std::sscanf(s + 4, " %4095s %4095s", in, out);
      if (nf < 1) std::printf("error: file <in.txt> [out.txt]\n");
      else run_file(S, in, nf >= 2 ? out : nullptr, quiet);
      std::fflush(stdout);
      continue;
    }
    if (!std::strncmp(s, "find", 4) || !std::strncmp(s, "search", 6)) s += (s[0] == 'f' ? 4 : 6);
    keys.clear();
    std::string bad;
    if (!parse_ints(s, keys, &bad)) { std::printf("error: not an integer: %s (try 'help')\n", bad.c_str()); std::fflush(stdout); continue; }
    if (keys.empty()) continue;
    res.resize(keys.size());
    const Clock::time_point p1 = Clock::now();
    const double us = S.search(keys.data(), keys.size(), res.data());
    std::string outl;
    outl.reserve(keys.size() * 11);
    char num[32];
    for (size_t i = 0; i < res.size(); ++i) {
      std::snprintf(num, sizeof num, i ? " %lld" : "%lld", (long long)res[i]);
      outl += num;
    }
    std::puts(outl.c_str());
    if (!quiet) std::printf("# %zu key(s), search %.3f us | total so far: build %.3f + search %.3f = %.3f us\n",
                            keys.size(), us, S.build_us, S.search_us, S.build_us + S.search_us);
    std::fflush(stdout);
    S.io_us += us_between(p0, p1) + us_between(p1, Clock::now()) - us;
  }
  if (!quiet) S.print_stats();
  return 0;
}
