// Process-level helpers shared by the CLI and the benchmark (Windows / POSIX):
// memory limit (Windows Job object or RLIMIT_DATA), CPU pinning, memory info.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <psapi.h>
#  if defined(_MSC_VER)
#    pragma comment(lib, "psapi.lib")
#  endif
#else
#  include <sched.h>
#  include <sys/resource.h>
#endif

namespace platform {

// Limits this process's committed private memory to mb * 10^6 bytes.
// Windows: Job object with JOB_OBJECT_LIMIT_PROCESS_MEMORY (the project's
// rule).  POSIX: RLIMIT_DATA, which likewise counts private (anonymous,
// heap) memory but not read-only file mappings.
inline bool apply_memory_limit(uint64_t mb, std::string* msg) {
  if (mb == 0) { *msg = "memory limit: off"; return true; }
  const uint64_t bytes = mb * 1000ull * 1000ull;
#if defined(_WIN32)
  HANDLE job = CreateJobObjectA(nullptr, nullptr);
  if (!job) { *msg = "CreateJobObject failed"; return false; }
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
  std::memset(&li, 0, sizeof li);
  li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
  li.ProcessMemoryLimit = (SIZE_T)bytes;
  if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li) ||
      !AssignProcessToJobObject(job, GetCurrentProcess())) {
    *msg = "Job object limit could not be applied"; return false;
  }
  *msg = "memory limit: Job object, process commit <= " + std::to_string(bytes) + " bytes";
#else
  struct rlimit rl; rl.rlim_cur = rl.rlim_max = (rlim_t)bytes;
  if (setrlimit(RLIMIT_DATA, &rl) != 0) { *msg = "setrlimit(RLIMIT_DATA) failed"; return false; }
  *msg = "memory limit: RLIMIT_DATA <= " + std::to_string(bytes) + " bytes";
#endif
  return true;
}

inline bool pin_cpu(int cpu) {
#if defined(_WIN32)
  return SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu) != 0;
#elif defined(__linux__)
  cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s);
  return sched_setaffinity(0, sizeof s, &s) == 0;
#else
  (void)cpu; return false;     // no per-thread CPU affinity here (e.g. macOS): run unpinned
#endif
}

// private = committed private bytes (Windows PrivateUsage / Linux VmData),
// ws = resident set (Windows working set / Linux VmRSS), peaks where known.
struct MemInfo { double private_mb = -1, peak_private_mb = -1, ws_mb = -1, peak_ws_mb = -1; };
inline MemInfo memory_info() {
  MemInfo m;
#if defined(_WIN32)
  PROCESS_MEMORY_COUNTERS_EX pc;
  if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pc, sizeof pc)) {
    m.private_mb = pc.PrivateUsage / 1e6; m.peak_private_mb = pc.PeakPagefileUsage / 1e6;
    m.ws_mb = pc.WorkingSetSize / 1e6; m.peak_ws_mb = pc.PeakWorkingSetSize / 1e6;
  }
#else
  if (FILE* f = std::fopen("/proc/self/status", "r")) {
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
      long v;
      if (std::sscanf(line, "VmData: %ld", &v) == 1) m.private_mb = v * 1024 / 1e6;
      else if (std::sscanf(line, "VmRSS: %ld", &v) == 1) m.ws_mb = v * 1024 / 1e6;
      else if (std::sscanf(line, "VmHWM: %ld", &v) == 1) m.peak_ws_mb = v * 1024 / 1e6;
    }
    std::fclose(f);
  }
  struct rusage ru;   // no peak VmData on Linux: report the current value as a lower bound
#  if defined(__APPLE__)
  if (getrusage(RUSAGE_SELF, &ru) == 0 && m.peak_ws_mb < 0) m.peak_ws_mb = ru.ru_maxrss / 1e6;   // bytes on macOS
#  else
  if (getrusage(RUSAGE_SELF, &ru) == 0 && m.peak_ws_mb < 0) m.peak_ws_mb = ru.ru_maxrss * 1024 / 1e6;
#  endif
  m.peak_private_mb = m.private_mb;
#endif
  return m;
}

}  // namespace platform
