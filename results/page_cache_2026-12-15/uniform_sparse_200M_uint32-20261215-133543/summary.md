# quick_compare: uniform_sparse_200M_uint32 (n = 200,000,000)

R8 protocol via compare/run_experiment.py, 10 runs per cell, mean ms. A smoke run, not a measurement (AGENTS.md section 5).

## total = build + all queries (ms)

| Q | zbi |
|---:|---:|
| 1,000 | 1.727 |
| 10,000 | 2.891 |

## build (ms)

| Q | zbi |
|---:|---:|
| 1,000 | 0.011 |
| 10,000 | 0.011 |

## peak commit (MB)

| Q | zbi |
|---:|---:|
| 1,000 | 2.6 |
| 10,000 | 3.9 |
