# quick_compare: uniform_sparse_200M_uint32 (n = 200,000,000)

R8 protocol via compare/run_experiment.py, 10 runs per cell, mean ms. A smoke run, not a measurement (AGENTS.md section 5).

## total = build + all queries (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 0.516 | 0.192 |
| 1,000 | 1.397 | 1.321 |
| 10,000 | 7.931 | 10.176 |

## build (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 0.014 | 0.015 |
| 1,000 | 0.017 | 0.011 |
| 10,000 | 0.013 | 0.011 |

## peak commit (MB)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 2.5 | 2.5 |
| 1,000 | 2.5 | 2.6 |
| 10,000 | 2.5 | 3.9 |
