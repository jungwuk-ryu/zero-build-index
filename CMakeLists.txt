# ZBI build for Linux, Windows (MSVC or MinGW) and other POSIX systems.
#   cmake -S . -B build && cmake --build build --config Release -j
# Executables land directly in build/ (also with Visual Studio), where the
# scripts in bench/ and compare/ look for them.  x86-64 only: the index uses
# SSE2 and, when the CPU has them, AVX2 / AVX-512 kernels chosen at run time.
cmake_minimum_required(VERSION 3.16)
project(zbi LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# The measured binaries were built with plain -O2 (g++) and /O2 (MSVC).
if(MSVC)
  set(CMAKE_CXX_FLAGS_RELEASE "/O2")
  add_compile_options(/EHsc /W3 /utf-8)
else()
  set(CMAKE_CXX_FLAGS_RELEASE "-O2")
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
foreach(cfg Release Debug RelWithDebInfo MinSizeRel)
  string(TOUPPER ${cfg} CFG)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${CFG} ${CMAKE_BINARY_DIR})
endforeach()

function(zbi_tool name)
  add_executable(${name} ${ARGN})
  if(NOT MSVC AND name MATCHES "^(zbi|bench|gen_queries|zbi_r8bench|verify)$")
    target_compile_options(${name} PRIVATE -Wall -Wextra)   # the core tools build without warnings
  endif()
  if(WIN32)
    target_link_libraries(${name} PRIVATE psapi)
  endif()
endfunction()

# Portable (Windows + POSIX)
zbi_tool(zbi         src/zbi_main.cpp)          # interactive CLI: keys per command -> positions
zbi_tool(bench       bench/bench.cpp)           # ZBI vs binary search vs RadixSpline (mid-term rules)
zbi_tool(gen_queries bench/gen_queries.cpp)     # query files for bench
zbi_tool(zbi_r8bench compare/zbi_r8bench.cpp)   # benchmark for the team R8 harness (ZBI, CRR, bs0, BS, RS)
if(MINGW)
  target_link_options(zbi_r8bench PRIVATE -municode)   # wmain on Windows
endif()

# The midterm index is a separate C++20 target. Preserve all original files.
set(rs_src "${CMAKE_CURRENT_SOURCE_DIR}/compare/rs_team/src")
zbi_tool(rs_pair compare/rs_pair.cpp)
target_compile_features(rs_pair PRIVATE cxx_std_20)
if(WIN32)
  target_include_directories(rs_pair PRIVATE "${rs_src}")
  if(MINGW)
    target_link_options(rs_pair PRIVATE -municode)
  endif()
else()
  set(rs_port "${CMAKE_CURRENT_BINARY_DIR}/rs_posix")
  configure_file("${rs_src}/spline.hpp" "${rs_port}/spline.hpp" COPYONLY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${rs_src}/platform.hpp")
  file(READ "${rs_src}/platform.hpp" rs_platform)
  string(FIND "${rs_platform}" "template<class T> uint32_t lower(" rs_offset)
  if(rs_offset LESS 0)
    message(FATAL_ERROR "Cannot locate original RadixSpline search helpers")
  endif()
  string(SUBSTRING "${rs_platform}" ${rs_offset} -1 RS_SEARCH_HELPERS)
  configure_file(compare/rs_posix/platform.hpp.in "${rs_port}/platform.hpp" @ONLY)
  target_include_directories(rs_pair PRIVATE "${rs_port}")
endif()

# The team's own Windows harness, unmodified (compare/r8_team): the R8
# benchmark and the Job object runner used by compare/run_experiment.py.
if(WIN32)
  zbi_tool(r8_bench   compare/r8_team/r8_bench.cpp)     # team R8 (includes r8_search.cpp)
  zbi_tool(job_runner compare/r8_team/job_runner.cpp)   # 512 MB Job object runner
  zbi_tool(win_prices bench/win_prices.cpp)              # Windows primitive costs (ReadFile, page faults, scans)
  if(MINGW)
    target_link_options(r8_bench PRIVATE -municode)
    target_link_options(job_runner PRIVATE -municode)
  endif()
endif()

# POSIX tools (verification and measurement)
if(NOT WIN32)
  zbi_tool(verify      bench/verify.cpp)        # exhaustive / all-keys / random verification
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  zbi_tool(job_runner_linux compare/job_runner_linux.cpp)          # R8 job runner (512 MB limit)
  zbi_tool(r8_bench_linux   compare/r8_linux/r8_bench_linux.cpp)   # team R8, Linux harness port
  foreach(t scrub residency tier_price io_probe mem_floor hw_floor fault_diag anon_fault populate_probe)
    zbi_tool(${t} bench/${t}.cpp)
  endforeach()
  foreach(t win_probe frt_probe)
    zbi_tool(${t} bench/probes/${t}.cpp)
  endforeach()
endif()

# Build the same harness in isolated trees so the archived headers stay
# byte-identical and each one can still be included as "zbi.hpp".
function(zbi_history version)
  set(tree "${CMAKE_BINARY_DIR}/${version}tree")
  set(out "${CMAKE_BINARY_DIR}/${version}")
  set(target zbi_r8bench_${version})
  configure_file(include/zbi_${version}.hpp "${tree}/include/zbi.hpp" COPYONLY)
  configure_file(include/platform.hpp "${tree}/include/platform.hpp" COPYONLY)
  configure_file(compare/zbi_r8bench.cpp "${tree}/compare/zbi_r8bench.cpp" COPYONLY)
  configure_file(compare/crr.hpp "${tree}/compare/crr.hpp" COPYONLY)
  zbi_tool(${target} "${tree}/compare/zbi_r8bench.cpp")
  set_target_properties(${target} PROPERTIES OUTPUT_NAME zbi_r8bench
    RUNTIME_OUTPUT_DIRECTORY "${out}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${out}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${out}")
  if(MINGW)
    target_link_options(${target} PRIVATE -municode)
  endif()
endfunction()

option(ZBI_BUILD_V2 "Also build build/v2/zbi_r8bench from include/zbi_v2.hpp" ON)
option(ZBI_BUILD_HISTORY "Also build the archived v3 and v4 R8 benchmarks" OFF)
if(ZBI_BUILD_V2)
  zbi_history(v2)
endif()
if(ZBI_BUILD_HISTORY)
  zbi_history(v3)
  zbi_history(v4)
endif()
