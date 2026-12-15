# quick_compare: uniform_sparse_20M_uint32 (n = 20,000,000)

R8 protocol via compare/run_experiment.py, 2 runs per cell, mean ms. A smoke run, not a measurement (AGENTS.md section 5).

## total = build + all queries (ms)

| Q | r8 | crr | bs0 | zbi |
|---:|---:|---:|---:|---:|
| 1 | 185.343 | 30.128 | 0.018 | 0.013 |
| 1,000 | 190.938 | 43.456 | 1.177 | 1.598 |
| 100,000 | 213.235 | 157.307 | 32.271 | 11.508 |

## build (ms)

| Q | r8 | crr | bs0 | zbi |
|---:|---:|---:|---:|---:|
| 1 | 185.342 | 30.119 | 0.010 | 0.007 |
| 1,000 | 190.842 | 37.983 | 0.012 | 0.008 |
| 100,000 | 208.277 | 152.244 | 0.012 | 0.008 |

## peak commit (MB)

| Q | r8 | crr | bs0 | zbi |
|---:|---:|---:|---:|---:|
| 1 | 89.6 | 2.0 | 1.9 | 2.5 |
| 1,000 | 89.6 | 2.5 | 2.4 | 2.6 |
| 100,000 | 89.6 | 56.5 | 2.5 | 7.8 |
