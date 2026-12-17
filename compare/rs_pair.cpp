// Paired measurement with the supplied RadixSpline plan/search boundaries.
// Read the repository's interleaved R8 keys and independent answers outside
// the timers. Include the original checksum on both sides, inside lookup.
#include "spline.hpp"
#include "../include/zbi.hpp"
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <type_traits>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using sosd::require;
static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct Result {
    double plan = 0, lookup = 0;
    uint64_t checksum = 0, mismatches = 0;
};

template<class Index>
Result search(Index& index, const fs::path& path, uint64_t count, bool verify, bool hit, bool single) {
    Result r;
    if (!count) return r;
    std::ifstream input(path, std::ios::binary);
    uint64_t n;
    require(bool(input.read(reinterpret_cast<char*>(&n), 8)) && count <= n &&
            n <= (UINT64_MAX - 8) / 12 && fs::file_size(path) == 8 + n * 12, "bad query file");
    std::vector<uint32_t> keys(std::min<uint64_t>(count, 4ull << 20));
    std::vector<int64_t> result(std::min<uint64_t>(count, 1ull << 18));
    std::vector<unsigned char> records(keys.size() * 12);
    while (count) {
        const size_t take = std::min<uint64_t>(keys.size(), count);
        require(bool(input.read(reinterpret_cast<char*>(records.data()), take * 12)), "short query file");
        for (size_t i = 0; i < take; ++i)
            std::memcpy(&keys[i], records.data() + i * 12, 4);
        if constexpr (std::is_same_v<Index, sosd::SplineIndex>) {
            if (!single) {
                auto begin = Clock::now();
                index.plan(keys.data(), take);
                r.plan += elapsed(begin);
            }
        }
        for (size_t off = 0; off < take; off += result.size()) {
            const size_t len = std::min(result.size(), take - off);
            auto begin = Clock::now();
            if (single) {
                for (size_t j = 0; j < len; ++j) result[j] = index.find(keys[off + j]);
            } else if constexpr (std::is_same_v<Index, sosd::SplineIndex>) {
                index.find_batch(keys.data() + off, len, result.data());
            } else {
                index.find_batch(keys.data() + off, result.data(), len);
            }
            for (size_t j = 0; j < len; ++j)
                r.checksum += uint64_t(result[j] + 2) * (uint64_t(keys[off + j]) + 1);
            r.lookup += elapsed(begin);
            if (verify) {
                for (size_t j = 0; j < len; ++j) {
                    int64_t answer;
                    std::memcpy(&answer, records.data() + (off + j) * 12 + 4, 8);
                    r.mismatches += result[j] != answer || (result[j] >= 0) != hit;
                }
            }
        }
        count -= take;
    }
    return r;
}

template<class Index>
int run(Index& index, const std::vector<fs::path>& args, uint64_t nh, uint64_t nm,
        const std::string& method, bool single, bool nohint) {
    constexpr bool rs = std::is_same_v<Index, sosd::SplineIndex>;
    const bool verify = args[1] == "verify";
    auto begin = Clock::now();
    if constexpr (rs) {
        index.build(args[2]);
    } else {
        const auto path = args[2].u8string();
        std::string err;
        if (!index.open(reinterpret_cast<const char*>(path.c_str()), &err)) throw std::runtime_error(err);
        if (!nohint) index.expect_queries(nh + nm);
    }
    const double initial = elapsed(begin);
    Result h, m;
    auto hits = [&]{ h = search(index, args[3], nh, verify, true, single); };
    auto misses = [&]{ m = search(index, args[4], nm, verify, false, single); };
    if (args[7] == "hit") { hits(); misses(); } else { misses(); hits(); }
    const double plan = h.plan + m.plan, build = initial + plan;
    std::cout << std::setprecision(15) << "{\"method\":\"" << method << "\""
              << ",\"initial_build_ms\":" << initial << ",\"plan_ms\":" << plan
              << ",\"build_ms\":" << build << ",\"hit_ms\":" << h.lookup << ",\"miss_ms\":" << m.lookup
              << ",\"total_ms\":" << build + h.lookup + m.lookup
              << ",\"hit_checksum\":" << h.checksum << ",\"miss_checksum\":" << m.checksum
              << ",\"mismatches\":" << (verify ? std::to_string(h.mismatches + m.mismatches) : "null");
    if constexpr (rs) {
        std::cout << ",\"built_chunks\":" << index.built_chunks << ",\"spline_points\":" << index.point_count
                  << ",\"fallbacks\":" << index.fallbacks << ",\"core_bytes\":" << index.bytes();
    } else {
        std::cout << ",\"built_chunks\":null,\"spline_points\":null,\"fallbacks\":null,\"core_bytes\":" << index.private_bytes();
    }
    std::cout << "}\n";
    return h.mismatches + m.mismatches ? 3 : 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        std::vector<fs::path> a(argv, argv + argc);
        require(argc == 8 && (a[1] == "bench" || a[1] == "verify") && (a[7] == "hit" || a[7] == "miss"),
                "bench|verify DATA HIT MISS HIT_COUNT MISS_COUNT hit|miss");
        const auto nh = std::stoull(a[5].string()), nm = std::stoull(a[6].string());
        require(nh <= UINT64_MAX - nm && nh + nm > 0, "invalid total count");
        const char* mode = std::getenv("ZBI_CALL");
        const bool single = mode && std::strcmp(mode, "single") == 0;
        const bool nohint = std::getenv("ZBI_NOHINT") != nullptr;
        const char* method = std::getenv("ZBI_METHOD");
        require(method != nullptr, "set ZBI_METHOD=rs_team|rs_trusted|zbi");
        if (std::strcmp(method, "zbi") == 0) {
            zbi::Index index;
            return run(index, a, nh, nm, method, single, nohint);
        }
        const bool validate = std::strcmp(method, "rs_team") == 0;
        require(validate || std::strcmp(method, "rs_trusted") == 0, "unknown method");
        // --interactive uses lazy construction and find(). With a declaration,
        // single selects spline_scalar. The default batch backend is spline.
        sosd::SplineIndex index(!single, nohint ? 0 : nh + nm, nohint, validate);
        return run(index, a, nh, nm, method, single, nohint);
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
