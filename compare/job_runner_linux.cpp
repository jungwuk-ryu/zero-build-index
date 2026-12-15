// Linux counterpart of the team's job_runner.exe (Windows Job object runner).
//   job_runner_linux LIMIT_BYTES EXE ARGS...
// The child gets RLIMIT_DATA = LIMIT_BYTES before exec (private/heap memory, the
// analogue of the Job's process commit limit; read-only file mappings are not
// counted, as on Windows) and is pinned to CPU $RUNNER_CPU (default 1).  The
// runner samples the child's VmData every millisecond as an approximation of
// the peak commit and prints, like job_runner.exe, one JSON line on stderr:
//   {"limit_bytes":..,"peak_job_commit_bytes":..,"peak_process_commit_bytes":..,"child_exit_code":..}
// stdout is the child's.
#include <sched.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

static long long vmdata_bytes(pid_t pid) {
  char path[64]; std::snprintf(path, sizeof path, "/proc/%d/status", (int)pid);
  FILE* f = std::fopen(path, "r"); if (!f) return -1;
  char line[256]; long long kb = -1;
  while (std::fgets(line, sizeof line, f)) if (std::sscanf(line, "VmData: %lld", &kb) == 1) break;
  std::fclose(f);
  return kb < 0 ? -1 : kb * 1024;
}

int main(int argc, char** argv) {
  if (argc < 3) { std::fprintf(stderr, "Usage: job_runner_linux LIMIT_BYTES EXE ARGS...\n"); return 1; }
  const unsigned long long limit = std::strtoull(argv[1], nullptr, 10);
  if (!limit) { std::fprintf(stderr, "RUNNER ERROR: limit must be positive\n"); return 1; }
  const int cpu = std::getenv("RUNNER_CPU") ? std::atoi(std::getenv("RUNNER_CPU")) : 1;
  const pid_t pid = fork();
  if (pid < 0) { std::perror("fork"); return 1; }
  if (pid == 0) {
    struct rlimit rl; rl.rlim_cur = rl.rlim_max = (rlim_t)limit;
    if (setrlimit(RLIMIT_DATA, &rl) != 0) { std::perror("setrlimit"); _exit(126); }
    cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s); sched_setaffinity(0, sizeof s, &s);
    execv(argv[2], argv + 2);
    std::perror("execv"); _exit(127);
  }
  { cpu_set_t s; CPU_ZERO(&s); CPU_SET(3, &s); sched_setaffinity(0, sizeof s, &s); }  // sampler off the child's CPU
  long long peak = 0; int status = 0;
  const struct timespec tick = {0, 1000000};
  for (;;) {
    const long long v = vmdata_bytes(pid);
    if (v > peak) peak = v;
    const pid_t r = waitpid(pid, &status, WNOHANG);
    if (r == pid) break;
    if (r < 0) { std::perror("waitpid"); return 1; }
    nanosleep(&tick, nullptr);
  }
  const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  std::fprintf(stderr, "{\"limit_bytes\":%llu,\"peak_job_commit_bytes\":%lld,\"peak_process_commit_bytes\":%lld,\"child_exit_code\":%d}\n",
               limit, peak, peak, code);
  return code;
}
