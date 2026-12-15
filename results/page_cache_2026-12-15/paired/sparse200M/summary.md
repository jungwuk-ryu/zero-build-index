# paired: uniform_sparse_200M_uint32

10 pairs per Q, methods zbi, bs0, zbi_map back to back per (rep, Q), order reversed on odd reps.
Page cache before: {'MemTotal': '16473196 kB', 'Cached': '2197960 kB', 'FileHugePages': '1634304 kB'}; after: {'MemTotal': '16473196 kB', 'Cached': '2198820 kB', 'FileHugePages': '1634304 kB'}.

## mean total ms

| Q | zbi | bs0 | zbi_map |
|---:|---:|---:|---:|
| 100 | 0.187 | 0.575 | 1.702 |
| 1,000 | 1.554 | 1.647 | 2.418 |
| 3,000 | 3.383 | 3.570 | 2.089 |
| 10,000 | 11.046 | 8.578 | 3.705 |
| 30,000 | 27.101 | 20.673 | 7.930 |
| 100,000 | 16.234 | 64.944 | 16.942 |

## ratio other / zbi (geometric mean, 95% interval; > 1 means zbi is faster)

| Q | bs0/zbi | zbi_map/zbi |
|---:|---:|---:|
| 100 | 2.757 [1.967, 3.863] | 8.887 [7.666, 10.303] |
| 1,000 | 1.104 [0.913, 1.334] | 1.430 [0.929, 2.200] |
| 3,000 | 1.053 [0.919, 1.208] | 0.619 [0.545, 0.703] |
| 10,000 | 0.777 [0.643, 0.940] | 0.323 [0.245, 0.424] |
| 30,000 | 0.765 [0.700, 0.837] | 0.292 [0.276, 0.310] |
| 100,000 | 3.998 [3.641, 4.389] | 1.040 [0.924, 1.169] |
