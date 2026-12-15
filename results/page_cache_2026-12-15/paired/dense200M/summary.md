# paired: uniform_dense_200M_uint32

10 pairs per Q, methods zbi, bs0 back to back per (rep, Q), order reversed on odd reps.
Page cache before: {'MemTotal': '16473196 kB', 'Cached': '2198840 kB', 'FileHugePages': '1634304 kB'}; after: {'MemTotal': '16473196 kB', 'Cached': '2198884 kB', 'FileHugePages': '1634304 kB'}.

## mean total ms

| Q | zbi | bs0 |
|---:|---:|---:|
| 100 | 0.068 | 0.750 |
| 1,000 | 0.398 | 1.193 |
| 10,000 | 3.253 | 4.797 |
| 100,000 | 2.424 | 36.211 |

## ratio other / zbi (geometric mean, 95% interval; > 1 means zbi is faster)

| Q | bs0/zbi |
|---:|---:|
| 100 | 7.330 [4.001, 13.427] |
| 1,000 | 2.949 [2.334, 3.727] |
| 10,000 | 1.494 [1.239, 1.802] |
| 100,000 | 14.893 [13.885, 15.974] |
