// R8 직접 주소 목차 + 나머지 배열. C++17, 단일 스레드 구현입니다.
// Build: cl /std:c++17 /O2 /EHsc /utf-8 r8_search.cpp
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _MSC_VER
#define R8_SCALAR_LOOP __pragma(loop(no_vector))
#else
#define R8_SCALAR_LOOP
#endif

class R8Index {
public:
    // uint32를 256으로 나누면 가능한 몫은 2^24개입니다.
    static constexpr std::size_t GROUPS = std::size_t{1} << 24;

    // next()가 정렬된 원본 숫자를 하나씩 공급합니다. 원본 전체 복사본은 만들지 않습니다.
    // 기존 배열을 먼저 해제합니다. 구축 실패 시 준비 완료 표시를 켜지 않아 검색을 막습니다.
    template<class Next>
    void build(std::uint64_t count, Next next) {
        ready_ = false;
        directory_.reset();
        low_.reset();
        size_ = 0;
        if (count > std::numeric_limits<std::uint32_t>::max())
            throw std::runtime_error("Too many rows for uint32 offsets");
        auto directory = std::make_unique<std::uint32_t[]>(GROUPS + 1);
        auto low = std::make_unique<std::uint8_t[]>(static_cast<std::size_t>(count));
        std::size_t next_group = 0;
        std::uint32_t previous = 0;
        R8_SCALAR_LOOP
        for (std::uint64_t i = 0; i < count; ++i) {
            const std::uint32_t x = next();
            if (i != 0 && x < previous)
                throw std::runtime_error("Input is not sorted at row " + std::to_string(i));
            const std::size_t group = x >> 8;
            // 중간의 빈 구간도 같은 경계 위치로 채웁니다. 시작=끝인 구간에는 데이터가 없습니다.
            R8_SCALAR_LOOP
            while (next_group <= group)
                directory[next_group++] = static_cast<std::uint32_t>(i);
            low[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(x & 255u);
            previous = x;
        }
        R8_SCALAR_LOOP
        while (next_group <= GROUPS)
            directory[next_group++] = static_cast<std::uint32_t>(count);
        directory_ = std::move(directory);
        low_ = std::move(low);
        size_ = static_cast<std::uint32_t>(count);
        ready_ = true;
    }

    // 원본에서 처음 등장하는 위치(0부터 시작)를 반환합니다. 없으면 -1입니다.
    std::int64_t find(std::uint32_t key) const {
        if (!ready_) throw std::logic_error("Index has not been built successfully");
        const std::size_t group = key >> 8;
        const std::uint8_t remainder = static_cast<std::uint8_t>(key & 255u);
        std::size_t left = directory_[group];
        std::size_t right = directory_[group + 1];
        const std::size_t end = right;
        // 나머지 이상인 첫 위치를 찾습니다. 같은 값이어도 왼쪽을 계속 살펴 중복의 첫 위치를 보존합니다.
        R8_SCALAR_LOOP
        while (left < right) {
            const std::size_t middle = left + (right - left) / 2;
            if (low_[middle] < remainder) left = middle + 1;
            else right = middle;
        }
        if (left < end && low_[left] == remainder)
            return static_cast<std::int64_t>(left);
        return -1;
    }

    std::uint32_t size() const { return size_; }
    std::uint64_t core_bytes() const {
        return ready_ ? (GROUPS + 1ull) * sizeof(std::uint32_t) + size_ : 0;
    }
private:
    // D[g] = g번 구간보다 작은 그룹에 속한 원소 개수. 끝 경계 한 칸을 추가합니다.
    std::unique_ptr<std::uint32_t[]> directory_;
    // Low[i] = 원본 i번째 숫자의 나머지. 원본 순서와 중복이 그대로 남습니다.
    std::unique_ptr<std::uint8_t[]> low_;
    std::uint32_t size_ = 0;
    bool ready_ = false;
};

// SOSD 파일: little-endian uint64 개수 헤더 뒤에 uint32 원소가 이어집니다.
// 1MiB씩 읽으므로 800MB 원본 배열을 RAM에 통째로 올리지 않습니다.
static void load_sosd(const std::filesystem::path& path, R8Index& index) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open data file");
    std::array<unsigned char, 8> header{};
    if (!input.read(reinterpret_cast<char*>(header.data()), 8))
        throw std::runtime_error("Missing count header");
    std::uint64_t count = 0;
    for (unsigned i = 0; i < 8; ++i) count |= std::uint64_t(header[i]) << (8 * i);
    if (count > std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error("Row count exceeds supported range");
    if (std::filesystem::file_size(path) != 8ull + count * 4ull)
        throw std::runtime_error("File length does not match uint32 row count");
    std::vector<unsigned char> buffer(1u << 20);
    std::size_t position = 0, valid = 0;
    std::uint64_t remaining = count;
    index.build(count, [&]() -> std::uint32_t {
        if (position == valid) {
            const auto rows = std::min<std::uint64_t>(remaining, buffer.size() / 4);
            valid = static_cast<std::size_t>(rows * 4);
            if (!input.read(reinterpret_cast<char*>(buffer.data()),
                            static_cast<std::streamsize>(valid)))
                throw std::runtime_error("Truncated data while reading");
            position = 0;
        }
        const auto* b = buffer.data() + position;
        const std::uint32_t x = std::uint32_t(b[0]) | (std::uint32_t(b[1]) << 8)
            | (std::uint32_t(b[2]) << 16) | (std::uint32_t(b[3]) << 24);
        position += 4;
        --remaining;
        return x;
    });
}

// 아주 긴 정수 문자열도 누적 오버플로 없이 처리합니다.
// uint32 밖의 정수는 부재입니다. 숫자가 아닌 문자열은 입력 오류입니다.
static bool parse_query(const std::string& token, std::uint32_t& value) {
    std::size_t pos = 0;
    bool negative = false;
    if (!token.empty() && (token[0] == '+' || token[0] == '-')) {
        negative = token[0] == '-'; pos = 1;
    }
    if (pos == token.size()) throw std::runtime_error("Invalid integer query");
    std::uint64_t n = 0;
    bool overflow = false;
    for (; pos < token.size(); ++pos) {
        const char ch = token[pos];
        if (ch < '0' || ch > '9') throw std::runtime_error("Invalid integer query");
        if (!overflow) {
            n = n * 10 + static_cast<unsigned>(ch - '0');
            overflow = n > std::numeric_limits<std::uint32_t>::max();
        }
    }
    if (overflow || (negative && n != 0)) return false;
    value = static_cast<std::uint32_t>(n);
    return true;
}

static void self_test() {
    std::uint64_t checks = 0;
    auto check_case = [&](const std::vector<std::uint32_t>& data,
                          const std::vector<std::uint32_t>& queries) {
        R8Index index;
        std::size_t cursor = 0;
        index.build(data.size(), [&] { return data.at(cursor++); });
        for (auto q : queries) {
            const auto it = std::lower_bound(data.begin(), data.end(), q);
            const std::int64_t expected = it != data.end() && *it == q
                ? static_cast<std::int64_t>(it - data.begin()) : -1;
            if (index.find(q) != expected)
                throw std::runtime_error("Mismatch for query " + std::to_string(q));
            ++checks;
        }
    };
    check_case({}, {0, 1, 255, 256, UINT32_MAX});
    check_case({UINT32_MAX}, {0, UINT32_MAX - 1, UINT32_MAX});
    check_case({0, 0, 1, 254, 255, 255, 256, 256, 257, 65535, 65536,
                UINT32_MAX - 1, UINT32_MAX},
               {0, 1, 2, 253, 254, 255, 256, 257, 258, 511, 65535, 65536,
                65537, UINT32_MAX - 2, UINT32_MAX - 1, UINT32_MAX});
    check_case({1025, 1027, 1027, 1030, 2049, 2052},
               {1024, 1025, 1027, 1028, 1030, 1536, 2049, 2052, 2053});
    std::mt19937 random(20261105);
    for (unsigned mode = 0; mode < 3; ++mode) {
        std::vector<std::uint32_t> data(100000), queries;
        for (auto& x : data) {
            const auto r = static_cast<std::uint32_t>(random());
            x = mode == 0 ? r : (mode == 1 ? r % 4096 : 0xffffff00u + r % 256);
        }
        std::sort(data.begin(), data.end());
        queries = data; // 중복을 포함한 모든 저장 키도 조회합니다.
        for (unsigned i = 0; i < 100000; ++i) queries.push_back(random());
        for (unsigned i = 0; i < 8192; ++i) queries.push_back(i);
        queries.push_back(UINT32_MAX);
        check_case(data, queries);
    }
    R8Index invalid;
    std::size_t i = 0;
    const std::array<std::uint32_t, 2> unsorted{2, 1};
    bool rejected = false;
    try { invalid.build(2, [&] { return unsorted.at(i++); }); }
    catch (const std::runtime_error&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Unsorted input accepted");
    bool unsearchable = false;
    try { invalid.find(1); } catch (const std::logic_error&) { unsearchable = true; }
    if (!unsearchable) throw std::runtime_error("Failed build remained searchable");
    std::uint32_t v = 0;
    if (!parse_query("4294967295", v) || v != UINT32_MAX ||
        parse_query("4294967296", v) || parse_query("-1", v) ||
        parse_query("999999999999999999999999999", v))
        throw std::runtime_error("Query range parsing failed");
    std::cout << "PASS: " << checks << " lookups matched std::lower_bound\n"
              << "PASS: unsorted input and out-of-range query checks\n";
}

static int run(const std::filesystem::path& argument) {
    if (argument == L"--self-test") { self_test(); return 0; }
    R8Index index;
    const auto start = std::chrono::steady_clock::now();
    load_sosd(argument, index);
    const auto end = std::chrono::steady_clock::now();
    std::cerr << "rows=" << index.size() << " core_bytes=" << index.core_bytes()
              << " build_ms=" << std::chrono::duration<double, std::milli>(end-start).count()
              << "\nEnter integer queries; type q to exit. Positions are zero-based.\n";
    std::string token;
    while (std::cin >> token && token != "q") {
        std::uint32_t key = 0;
        std::cout << (parse_query(token, key) ? index.find(key) : -1) << '\n';
    }
    return 0;
}

#ifndef R8_NO_MAIN
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        if (argc != 2) {
            std::cerr << "Usage: r8_search --self-test OR r8_search <SOSD uint32 file>\n";
            return 2;
        }
        return run(std::filesystem::path(argv[1]));
    } catch (const std::exception& e) {
        std::cerr << "ERROR: " << e.what() << '\n';
        return 1;
    }
}


#endif

