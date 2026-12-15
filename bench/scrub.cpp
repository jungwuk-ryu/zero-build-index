// Evicts CPU caches (not the page cache) by streaming through 1 GiB of memory.
#include <cstdlib>
#include <cstdio>
int main() { const size_t N = 1ull << 30; char* p = (char*)malloc(N); unsigned long s = 0;
  for (size_t i = 0; i < N; i += 64) p[i] = (char)i; for (size_t i = 0; i < N; i += 64) s += p[i];
  return (int)(s & 1); }
