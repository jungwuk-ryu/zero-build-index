# Model-free impossibility certificate (null method, R8 protocol)

null = open the data file + read one value (build), then write each key as its answer.
Every exact method does at least this inside the same timers, so for any exact method Y and any
measured structure X:  mean T_X / mean T_Y  <=  mean T_X / min T_null  =: S_direct.
S_direct < 1000 means no data structure of any kind is 1000x faster than X in that cell.
'robust' marks S_direct < 1000/2.3, i.e. the verdict survives the largest slow-down of random-access
costs observed on this VM (2.3x) being attributed entirely to the null runs.

## dense

| Q | null min (ms) | null median (ms) | R8 mean (ms) | S_direct | CRR batch mean (ms) | S_direct | CRR single mean (ms) | S_direct | bs0 mean (ms) | S_direct | ZBI batch mean (ms) | S_direct | ZBI single mean (ms) | S_direct |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 0.00523 | 0.00631 | 390 | 74,643.6x | 230 | 44,005.0x | 235 | 44,996.4x | 0.0578 | 11.1x **impossible (robust)** | 0.0245 | 4.7x | 0.0151 | 2.9x |
| 10 | 0.00519 | 0.00615 | 388 | 74,705.5x | 227 | 43,722.2x | 224 | 43,063.8x | 0.197 | 37.8x **impossible (robust)** | 0.0309 | 5.9x | 0.0264 | 5.1x |
| 100 | 0.00569 | 0.00649 | 386 | 67,886.0x | 224 | 39,404.7x | 229 | 40,252.9x | 0.945 | 166.1x **impossible (robust)** | 0.0851 | 15.0x | 0.0733 | 12.9x |
| 1,000 | 0.00568 | 0.00647 | 392 | 68,926.4x | 227 | 40,006.7x | 238 | 41,870.2x | 5.03 | 884.2x **impossible** | 0.515 | 90.5x | 0.446 | 78.4x |
| 10,000 | 0.00814 | 0.00953 | 387 | 47,579.8x | 229 | 28,072.5x | 230 | 28,306.7x | 19.0 | 2,331.8x | 4.24 | 521.3x | 3.54 | 435.1x |
| 100,000 | 0.0344 | 0.0388 | 398 | 11,571.3x | 230 | 6,695.5x | 234 | 6,810.2x | 57.0 | 1,657.6x | 27.5 | 800.1x | 27.8 | 807.1x |
| 1,000,000 | 0.268 | 0.293 | 463 | 1,728.6x | 236 | 878.6x **impossible** | 238 | 886.8x **impossible** | 347 | 1,294.4x | 45.0 | 167.8x | 93.0 | 346.8x |
| 10,000,000 | 2.64 | 3.13 | 1,131 | 428.6x **impossible (robust)** | 245 | 92.9x **impossible (robust)** | 264 | 100.0x **impossible (robust)** | 3,194 | 1,209.9x | 132 | 50.0x | 126 | 47.6x |
| 50,000,000 | 13.4 | 14.3 | 4,041 | 302.1x **impossible (robust)** | 356 | 26.6x **impossible (robust)** | 357 | 26.7x **impossible (robust)** | 15,754 | 1,177.7x | 196 | 14.6x | 193 | 14.4x |

## sparse

| Q | null min (ms) | null median (ms) | R8 mean (ms) | S_direct | CRR batch mean (ms) | S_direct | CRR single mean (ms) | S_direct | bs0 mean (ms) | S_direct | ZBI batch mean (ms) | S_direct | ZBI single mean (ms) | S_direct |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | 0.00496 | 0.00555 | 603 | 121,607.3x | 269 | 54,216.8x | 300 | 60,570.6x | 0.0758 | 15.3x **impossible (robust)** | 0.0256 | 5.2x | 0.0258 | 5.2x |
| 10 | 0.00517 | 0.00608 | 606 | 117,214.2x | 283 | 54,620.9x | 329 | 63,622.3x | 0.281 | 54.4x **impossible (robust)** | 0.0363 | 7.0x | 0.0424 | 8.2x |
| 100 | 0.00508 | 0.00569 | 599 | 117,888.2x | 274 | 53,868.7x | 305 | 59,971.2x | 1.75 | 344.9x **impossible (robust)** | 0.169 | 33.2x | 0.195 | 38.4x |
| 1,000 | 0.00539 | 0.00598 | 599 | 111,115.4x | 296 | 54,908.4x | 322 | 59,714.3x | 8.67 | 1,608.4x | 1.23 | 228.4x | 1.42 | 264.1x |
| 10,000 | 0.00727 | 0.00786 | 606 | 83,292.7x | 550 | 75,566.9x | 549 | 75,479.3x | 29.0 | 3,992.8x | 9.99 | 1,374.0x | 11.7 | 1,612.7x |
| 100,000 | 0.0313 | 0.0337 | 613 | 19,566.5x | 550 | 17,563.2x | 569 | 18,183.0x | 88.5 | 2,826.3x | 35.3 | 1,128.2x | 71.6 | 2,286.9x |
| 1,000,000 | 0.268 | 0.308 | 676 | 2,524.2x | 608 | 2,268.7x | 640 | 2,387.8x | 670 | 2,501.1x | 104 | 389.0x | 312 | 1,163.9x |
| 10,000,000 | 2.64 | 2.87 | 1,345 | 509.2x **impossible** | 1,091 | 413.1x **impossible (robust)** | 1,468 | 555.9x **impossible** | 6,208 | 2,350.0x | 424 | 160.5x | 921 | 348.4x |
| 50,000,000 | 13.2 | 13.8 | 4,351 | 329.1x **impossible (robust)** | 3,161 | 239.0x **impossible (robust)** | 4,914 | 371.6x **impossible (robust)** | 30,129 | 2,278.6x | 1,472 | 111.3x | 3,787 | 286.4x |

Cells against R8 / CRR batch / CRR single / bs0: 72; S_direct < 1000 in 21 (robust in 16).

* bs0: impossible in dense Q=1, dense Q=10, dense Q=100, dense Q=1,000, sparse Q=1, sparse Q=10, sparse Q=100
* CRR batch: impossible in dense Q=1,000,000, dense Q=10,000,000, dense Q=50,000,000, sparse Q=10,000,000, sparse Q=50,000,000
* CRR single: impossible in dense Q=1,000,000, dense Q=10,000,000, dense Q=50,000,000, sparse Q=10,000,000, sparse Q=50,000,000
* R8: impossible in dense Q=10,000,000, dense Q=50,000,000, sparse Q=10,000,000, sparse Q=50,000,000

ZBI columns are shown for reference: S_direct for ZBI is the factor by which even a structure that
did no work beyond the null method could still beat ZBI in that cell.
