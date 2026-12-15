# quick_compare: uniform_dense_20M_uint32 (n = 20,000,000)

R8 protocol via compare/run_experiment.py, 10 runs per cell, mean ms. A smoke run, not a measurement (AGENTS.md section 5).

## total = build + all queries (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 0.141 | 0.043 |
| 1,000 | 0.571 | 0.281 |
| 10,000 | 3.104 | 0.621 |

## build (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 0.010 | 0.013 |
| 1,000 | 0.010 | 0.009 |
| 10,000 | 0.012 | 0.008 |

## peak commit (MB)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 2.5 | 2.5 |
| 1,000 | 2.5 | 2.5 |
| 10,000 | 2.5 | 2.5 |
