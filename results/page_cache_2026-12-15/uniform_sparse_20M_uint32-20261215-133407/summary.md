# quick_compare: uniform_sparse_20M_uint32 (n = 20,000,000)

R8 protocol via compare/run_experiment.py, 10 runs per cell, mean ms. A smoke run, not a measurement (AGENTS.md section 5).

## total = build + all queries (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 0.175 | 0.113 |
| 1,000 | 0.617 | 0.884 |
| 10,000 | 4.658 | 2.002 |

## build (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 0.014 | 0.008 |
| 1,000 | 0.010 | 0.008 |
| 10,000 | 0.010 | 0.009 |

## peak commit (MB)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 2.5 | 2.5 |
| 1,000 | 2.5 | 2.6 |
| 10,000 | 2.5 | 3.8 |
