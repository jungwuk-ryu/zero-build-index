# quick_compare: uniform_dense_200M_uint32 (n = 200,000,000)

R8 protocol via compare/run_experiment.py, 5 runs per cell, mean ms. A smoke run, not a measurement (AGENTS.md section 5).

## total = build + all queries (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 1,000 | 0.990 | 0.426 |
| 10,000 | 4.704 | 2.875 |
| 100,000 | 34.615 | 2.540 |
| 1,000,000 | 312.100 | 18.305 |

## build (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 1,000 | 0.015 | 0.026 |
| 10,000 | 0.014 | 0.015 |
| 100,000 | 0.015 | 0.011 |
| 1,000,000 | 0.013 | 0.011 |

## peak commit (MB)

| Q | bs0 | zbi |
|---:|---:|---:|
| 1,000 | 2.5 | 2.5 |
| 10,000 | 2.5 | 2.5 |
| 100,000 | 2.5 | 2.6 |
| 1,000,000 | 2.5 | 2.6 |
