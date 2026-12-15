# ZBI — 빌드하지 않는 자기정제 보간 인덱스 (Zero-Build Index)

[![CI](https://github.com/jungwuk-ryu/zero-build-index/actions/workflows/ci.yml/badge.svg)](https://github.com/jungwuk-ryu/zero-build-index/actions/workflows/ci.yml)

SOSD `uniform_dense_200M_uint32`·`uniform_sparse_200M_uint32`(정렬된 uint32 키 2억 개)에서 키의 위치를 찾는 정적 인덱스입니다.
자료구조실습 팀 프로젝트의 평가 방식, 곧 **새 프로세스에서 "빌드 + 모든 질의"에 걸린 총 시간**을 줄이도록 설계했습니다.
Dense와 Sparse에 같은 자료구조, 같은 코드를 씁니다. 헤더 하나(`include/zbi.hpp`), C++17 표준 라이브러리만 씁니다.

- **빌드 = 파일 열기 + 읽기 2회.** 메모리 할당도, 크기 확인 시스템 콜도 없습니다(O(1)). 인덱스는 질의가 지나간 곳에서만 스스로 자랍니다.
- **답은 데이터로 확인합니다.** 모델이 틀려도 답은 틀리지 않습니다. 2^32 전수 검증 91회를 포함한 222회의 검증 실행에서 불일치 0입니다.
- **같은 기계, 같은 하니스에서 비교한 모든 구조보다 빠릅니다.** 팀 R8 프로토콜의 모든 Q(1–5천만)에서 R8·CRR·bs0보다 빠르고,
  Q = 1에서는 R8보다 약 2만–3만 배 빠릅니다. 단, 데이터 파일이 큰 페이지로 캐시되어 매핑 폴트가 싼 상태에서는 sparse Q = 1만–3만에서
  빌드 없는 이진 탐색(bs0)이 1.3배 빨랐습니다([한계](#한계), 보고서 §7.9-9).
- **1000배에는 물리적 상한이 있습니다.** 이 기계에서 잰 기본 연산 비용으로 계산하면, R8·CRR보다 1000배 빠른 구조는 Q가
  1,641–3,679를 넘으면 존재할 수 없습니다. ZBI는 Q = 155–860까지 1000배를 냅니다.

| 문서 | 내용 |
|---|---|
| [REPORT.md](REPORT.md) | 최종 보고서: 설계, 증명(정리 1–15), 검증, 실험, 한계 |
| [AGENTS.md](AGENTS.md) | 팀원과 AI 에이전트가 기여할 때의 규칙: 검증·측정 방법, PR 체크리스트 |
| [results/README.md](results/README.md) | 측정·검증 원자료의 색인 |

## 과제와 성과의 기준

**과제.** SOSD 데이터에서 입력받은 정수 키의 위치를 최대한 빨리 찾는다. 시간은 빌드 + 검색(있는 키를 찾는 시간 + 없는 키가 없음을
확인하는 시간)이다. Windows 10과 Visual Studio 2022, 멀티스레딩 금지, 메모리 512MB(Job object). 질의는 여러 명령어로 나눠 들어오고
수가 많지 않다(교수님 답변). Dense와 Sparse에 같은 자료구조를 쓴다.

**채점**은 세 기준이다(각 10점): 검색 속도를 얼마나 높였나, 적합한 자료구조를 알맞게 썼나, 왜 그 자료구조가 목표를 이끌었는지의
분석이 합당한가. 셋 중 둘이 자료구조의 선택과 분석이므로 이 저장소는 **비용 구조가 다른 자료구조**를 성과로 칩니다.
LinkedList와 Array처럼 같은 연산의 비용 차수나 데이터 접근 수가 달라지는 변화가 성과이고, 같은 구조를 SIMD·비트 연산으로 더 빨리
돌리는 것은 구현 최적화로 따로 적습니다.

| ZBI의 구조적 선택 | 바뀐 비용 | 비교 대상 |
|---|---|---|
| 빌드하지 않는다(파일의 두 끝점이 곧 첫 모델) | 빌드가 읽는 양 Θ(n) → O(1): 읽기 2회 | BS·RS·R8·CRR은 빌드에서 800MB 전체를 읽는다 |
| 틀린 곳에만 매듭을 쌓는 자기정제 보간 | 질의당 데이터 접근 ≈28회 → ≈1회 | 인덱스 없는 이진 탐색(bs0) |
| 블록과 전역 모델의 스키 대여(빌리기 → 사기 → 인증, 탐침 → 표본 모델 → 테이블) | 수요가 값을 치른 만큼만 짓는다. 질의 수를 몰라도 사후 최적의 상수배 이내(정리 5, 8, 15) | 질의가 몇 개든 전체를 짓는 R8·CRR |
| 답을 데이터로 인증 | 모델이 틀려도 답은 틀리지 않는다. 최악 O(log n) | — |
| 메모리: 데이터는 읽기 전용 매핑으로만 본다 | commit 최대 ≈28.5MB(계산값) | R8 269.6MB, CRR sparse 236.5MB |

Q = 1의 큰 배율 대부분은 "빌드하지 않는다"는 선택에서 나옵니다(인덱스 없는 bs0도 R8보다 6,745–7,957배). 구조의 기여는 빌드 0을
유지하면서 질의당 접근을 하한(1회)에 붙이고, 질의가 늘면 스스로 인덱스를 키워 큰 Q에서도 지지 않는 데 있습니다. 구성 요소마다
구조인지 구현 최적화인지 나눈 표는 [AGENTS.md](AGENTS.md) 0절과 보고서 §6-13에 있습니다.

## 한눈에 보기

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/figures/total_time.dark.svg">
  <img alt="총 시간 대 질의 수 Q (로그-로그). dense와 sparse 모두 ZBI가 모든 Q에서 R8, CRR, bs0보다 아래에 있고, 어떤 구조도 내려갈 수 없는 바닥(점선)에 가깝다." src="docs/figures/total_time.light.svg" width="100%">
</picture>

**그림 1.** 총 시간(빌드 + 모든 질의, 로그 축). 팀 R8 프로토콜(새 프로세스, 512MB 제한, 실행 전 데이터 미리 읽기, 10회 중앙값)로
같은 세션에서 잰 값이고, 묶음(batch) 호출입니다. 점선은 이 기계의 기본 연산 비용으로 계산한 **어떤 구조도 내려갈 수 없는 바닥**입니다
(보고서 §3.6). 그림의 ZBI는 v2이고, 최종 구현 v3는 그림 3처럼 v2보다 빠르거나 같습니다. 수치 표는 [`results/ceiling.md`](results/ceiling.md).

- R8과 CRR은 키 2억 개를 읽어 구조를 만드는 데만 230–600ms를 씁니다. 그동안 ZBI는 질의 20만–90만 개를 이미 답합니다(보고서 §3.5).
- bs0(인덱스 없이 파일 매핑 위에서 이진 탐색)도 빌드는 0이지만, 질의마다 의존 접근이 약 28회라 Q가 커지면 R8보다 느려집니다.
  ZBI는 빌드 0을 유지하면서 질의당 데이터 접근을 약 1회로 줄입니다.

## 어떻게 동작하나

### 질의 하나의 경로

싼 확인부터 차례로 하고, 이미 "산" 구조가 있으면 그것으로 답합니다. 어느 경로든 마지막에는 데이터의 키를 읽어 답을 확인합니다.

```mermaid
flowchart LR
    Q(["find(k)"]) --> R{"키 범위 밖?"}
    R -- 예 --> N["-1"]
    R -- 아니오 --> C{"인증된 등차 구간 안?"}
    C -- 예 --> A1["산술식으로 위치 계산<br/>(데이터 접근 0회)"]
    C -- 아니오 --> T{"테이블을 샀나?"}
    T -- 예 --> A2["미세 radix 테이블 → 캐시라인 1개<br/>(필요할 때만 이웃 라인)"]
    T -- 아니오 --> S{"표본 모델을 샀나?"}
    S -- 예 --> A3["256키 브래킷 → 보간 → 캐시라인 1개"]
    S -- 아니오 --> P["매듭 디렉터리로 보간 → 64KB 블록의 상태대로 확인"]
    P --> B1["빌리기: 위치 지정 읽기(pread)"]
    P --> B2["사기: 파일 매핑(mmap)"]
    P --> B3["인증: 블록 전체가 등차이면 산술식"]
```

틀린 예측은 매듭으로 디렉터리에 남아 다음 예측을 고칩니다(정보 기반 정제, 보고서 §2.5). 보간이 계속 빗나가면 이진 탐색으로
바꾸므로 최악도 O(log n)입니다(§2.6).

### 64KB 블록마다 스키 대여: 빌리기 → 사기 → 인증

파일을 처음부터 매핑하면 페이지 폴트 비용을 질의가 적을 때도 냅니다. ZBI는 블록마다 질의가 낸 비용을 세어 접근 방식을 바꿉니다.

```mermaid
stateDiagram-v2
    direction LR
    [*] --> 빌리기 : 블록의 첫 질의
    빌리기 --> 사기 : 읽기 비용이 매핑 비용(읽기 8회 = 폴트 1회)에 닿으면
    사기 --> 인증 : 블록 질의가 256개를 넘으면, 질의 수가 선언되면 바로
    인증 --> [*] : 등차이면 산술식으로 답함
```

### 전역 모델도 스키 대여: 탐침 → 표본 모델 → 테이블

질의 수가 선언되면(평가 하니스는 질의 수를 압니다) 남은 질의에 대해 "빌드 + 질의 비용"이 가장 작은 쪽을 삽니다(보고서 §7.5, 정리 15).
경계는 가격표로 정해지며 호출 방식마다 다릅니다(테이블은 하나씩 약 600만, 묶음 약 1,400만 질의부터).

| 남은 질의 수 (sparse 기준) | 사는 것 | 빌드 비용 | 질의당 데이터 캐시라인 |
|---|---|---|---|
| 수십만 이하 | 아무것도 사지 않음(디렉터리 탐침) | 0 | 1–2 |
| 수십만 – 약 1천만 | 표본 정확 모델: 256키마다 키 하나, 정확한 256키 브래킷 | ≈25ms (n/256 라인, 이론 하한의 1.06배) | 1.34 |
| 약 1천만 이상 | 미세 radix 테이블: 2^22 슬롯 | ≈126ms (파일 1회 통과) | 1.17(묶음) |

Dense는 블록이 모두 등차이므로, 선언된 질의가 많으면 파일을 한 번 통과하며 인증한 뒤 계산식(SIMD)으로 답합니다(§7.6).

## 1000배는 어디까지 가능한가

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/figures/speedup.dark.svg">
  <img alt="R8 대비 속도 향상 대 Q. ZBI의 측정값과 어떤 구조도 넘을 수 없는 상한(점선). 1000배 선과 만나는 Q는 dense에서 687과 3,679, sparse에서 430과 2,893." src="docs/figures/speedup.light.svg" width="100%">
</picture>

**그림 2.** R8 대비 속도 향상(로그 축). 점선은 R8의 측정 시간을 그림 1의 바닥으로 나눈 값으로, **어떤 정확한 구조도 이보다 빠를 수 없습니다.**
원은 1000배 선과 만나는 Q입니다. 질의가 많아지면 어떤 구조든 데이터를 읽는 시간이 R8의 시간과 같은 크기가 되므로 1000배는 불가능합니다.
그래서 이 프로젝트의 목표는 "모든 Q에서 1000배"가 아니라 **모든 Q에서 가장 빠르고, 바닥에 가까운 것**입니다(보고서 §3.3–3.6, §6-1).

## v3: v2보다 이론적으로 더 빠른 구조

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/figures/v3_vs_v2.dark.svg">
  <img alt="v2 대비 v3의 시간 비와 95% 구간, 데이터와 호출 방식별 네 칸. 36칸 중 16칸에서 구간 전체가 1 위(1.08–1.98배)이고, 1 아래인 칸은 없다." src="docs/figures/v3_vs_v2.light.svg" width="100%">
</picture>

**그림 3.** v2 시간 / v3 시간. 팀 R8 프로토콜의 실행을 (반복, Q)마다 v2와 v3를 붙여 재서(짝 측정, 720회) 비의 기하평균과 95% 구간을 냈습니다.
채운 점은 구간 전체가 1 위인 칸으로, **36칸 중 16칸에서 v3가 유의하게 빠르고(1.08–1.98배) 유의하게 느린 칸은 없습니다**(보고서 §7.8).

v2와 하한 사이의 간격은 Q 구간마다 다른 곳에서 생기므로, 구간마다 따로 줄였습니다(보고서 §7). 빨라진 16칸 중 8칸(질의 1개,
dense의 Q 10–1천)은 빌드의 상수 항에서, 4칸은 구조 변화에서 왔고, dense 큰 Q 4칸은 둘이 섞여 있습니다(보고서 §6-13).

| Q 구간 | v2 → v3 | 종류 | 왜 더 빠를 수밖에 없나 |
|---|---|---|---|
| 1–1천 (빌드가 시간을 정함) | 열기 + 크기 확인 + 읽기 2회 + 할당 2개 → 열기 + 읽기 2회, 할당 0 | 구현(상수 항) | 어떤 정확한 구조도 열기 + 읽기 1회는 해야 합니다. v3는 그보다 읽기가 1회 많을 뿐입니다. 빌드 중앙값 16.3 → 9.7µs |
| 10만–1천만 | 탐침 아니면 테이블 → 그 사이에 표본 정확 모델 | 구조 | 정리 12: 256키 브래킷을 보장하려면 빌드에서 (n−1)/271 라인 이상 읽어야 하고, 표본 모델은 그 1.06배. 정리 13: 브래킷 안의 선형 보간이 평균제곱오차 최소 |
| 모델 선택 | 2갈래 → 3갈래 스키 대여 | 구조(알고리즘) | 정리 15: 사후 최적 비용이 모든 Q에서 v2 이하이고, 교차점에서 1.73배(묶음)·1.85배(하나씩) 작음 |
| 1천만 이상, 묶음 | 질의당 데이터 캐시라인 1.94 → 1.17 | 구조 | 정리 14: 묶음은 옮기는 라인 수가 시간을 정하고, 하한은 1 |
| dense 큰 Q | 질의 순서로 블록 인증 → 파일 1회 통과로 인증 후 계산식 | 구조 + 구현(SIMD) | 하한(파일 1회 통과 + 질의당 계산)과 같은 꼴 |

## 빠른 시작

데이터는 [SOSD](https://github.com/learnedsystems/SOSD)의 공식 생성기와 비트 단위로 같은 `tools/gen_sosd_uniform.py`가 만듭니다(seed 42).
공식 파일이 이미 있으면 `SOSD_DATA=<그 폴더>`로 가리키면 됩니다. 모든 스크립트는 저장소 루트 기준 경로를 쓰고,
경로는 환경 변수로 바꿀 수 있습니다([`bench/env.sh`](bench/env.sh)).

### Linux / WSL (x86-64)

필요한 것: C++17 컴파일러(g++ 또는 clang++), CMake ≥ 3.16, Python 3 + numpy.

```sh
make quick          # = bash scripts/quickstart.sh: 빌드 → 키 2천만 개 데이터 → 정답 확인 → 대화형 예 → 작은 벤치마크 (약 2분)
make exhaustive     # 위 + 두 파일에서 uint32 값 2^32개 전부를 묶음·하나씩으로 확인 (약 5분)
make full           # 공식 2억 키 파일로 (디스크 1.6GB)
make help           # 그 밖의 대상: build, data, verify-paths, verify-full, clean
```

### Windows (x64)

필요한 것: Visual Studio 2022(C++ 데스크톱 개발) 또는 MinGW-w64, CMake, Python 3 + numpy(`py -m pip install numpy`).

```powershell
powershell -ExecutionPolicy Bypass -File scripts\quickstart.ps1          # 빌드 → 데이터 → 대화형 예 → 정답을 확인하는 벤치마크
powershell -ExecutionPolicy Bypass -File scripts\quickstart.ps1 -Full    # 공식 2억 키 파일로
```

직접 빌드하려면 `cmake -S . -B build` 다음 `cmake --build build --config Release`입니다. 실행 파일은 `build\`에 생깁니다
(`zbi.exe`, `bench.exe`, `gen_queries.exe`, 팀 R8 하니스용 `zbi_r8bench.exe`). 2^32 전수 검증 도구(`verify`)는 POSIX 전용이라
WSL이나 Docker에서 돌립니다.

### Docker (macOS 포함, 어디서나)

```sh
docker build -t zbi .
docker run --rm -v "$PWD/data:/zbi/data" zbi                                     # quickstart
docker run --rm -v "$PWD/data:/zbi/data" zbi bash scripts/quickstart.sh --full   # 공식 파일로
```

Apple Silicon Mac은 `--platform linux/amd64`를 붙입니다(에뮬레이션이라 느립니다). 이 코드는 x86-64 전용입니다(SSE2, 있으면 AVX2·AVX-512).
Docker 안의 시간은 프로젝트의 측정 조건이 아니므로 성능 비교에는 쓰지 않습니다.

### 대화형 실행

한 줄이 명령어 하나이고, 키를 공백으로 구분해 넣으면 위치(첫 등장, 0부터, 없으면 -1)를 돌려줍니다. 아래는 공식 sparse 파일에서
실제로 실행한 출력입니다(데이터를 미리 읽어 둔 상태, 5회 중 총 시간이 중앙값인 실행, 경로만 줄임).

```text
$ printf '%s\n' "18 41 2651188809 4294967294" "find 19 2651188810 4294967295" quit \
    | build/zbi data/uniform_sparse_200M_uint32        (기본 --mem-limit 512)
# ZBI ready: .../uniform_sparse_200M_uint32, n=200000000, keys 18..4294967294, build 7.131 us (memory limit: RLIMIT_DATA <= 512000000 bytes)
# type keys separated by spaces, or 'help'
0 1 123456789 199999999
# 4 key(s), search 3.869 us | total so far: build 7.131 + search 3.869 = 11.000 us
-1 -1 -1
# 3 key(s), search 1.209 us | total so far: build 7.131 + search 5.078 = 12.209 us
# build 7.131 us | search 5.078 us | build+search 12.209 us | 7 queries in 2 commands (4 found, 3 absent)
# index: n=200000000 keys [18 .. 4294967294], directory 0 slots (0 bytes), positioned reads 10, mapped probes 0, mapped blocks 0, certified blocks 0 (0 answers)
# fine radix table: not built (it is bought only once the probed queries have paid for it)
# memory: private 0.3 MB (peak 0.3 MB), working set 3.9 MB (peak 3.9 MB); parse/print 7.0 us
```

`file keys.txt out.txt`는 텍스트 파일의 정수 전부를 한 번에(묶음으로) 검색해 out.txt에 씁니다. 2^32 범위 밖의 정수(음수 포함)는 -1입니다.

## 검증

정답은 독립적인 기준(`std::lower_bound`, 또는 키를 차례로 훑는 병합)과 비교합니다. 보고서 §4와 §7.7의 검증은 다음과 같습니다.

| 검증 | 범위 | 명령 |
|---|---|---|
| 2^32 전수 | uint32 값 4,294,967,296개 전부 × 묶음·하나씩 × SOSD 두 파일과 치우친·경계 파일 | `bench/verify_final.sh` |
| 존재 키 전부 | 2억 키(+ sparse는 ±1 이웃) | 같은 스크립트 |
| 무작위 혼합 | 호출 방식 × 접근 정책(기본, 빌리기만, 매핑만, 질의 수 선언) | `bench/verify_all.sh` |
| 계층별 강제 | 테이블(`verify_table.sh`), 표본 모델(`verify_model.sh`), AVX2·SSE2 커널(`verify_simd.sh`) | 각 스크립트 |
| 계층별 강제(작은 판) | 파일 하나에서 위 경로 6가지를 강제해 각각 2^32 전수. CI가 키 2천만 개 파일로 돌립니다 | `make verify-paths` |

전부 돌리려면 `make data && make verify-full`(4코어에서 약 20분, 로그는 `work/verify/`)입니다. v3의 기록은 `results/v3/`에 있고
222회 실행 모두 `exit=0`, `mismatches=0`입니다. 검증한 `include/zbi.hpp`의 sha256은 `results/v3/zbi_hpp.sha256`에 있습니다.

## 성능 측정

| 측정 | 명령 | 보고서 |
|---|---|---|
| 중간보고서 규칙(ZBI·BS·RS, 단일 코어, 512MB) | `python3 bench/run_bench.py` → `python3 bench/summarize.py` | §5.2 |
| 팀 R8 프로토콜(R8·CRR·ZBI·bs0) | `bash compare/run_r8proto.sh` → `python3 compare/r8agg.py results/r8proto` | §5.3 |
| v2 대 v3 짝 측정 | `python3 compare/run_r8pair_v3.py <출력 폴더> 10` | §7.8 |
| 네 구조를 한 번에(R8·CRR·bs0·ZBI, 확인용) | `python3 compare/quick_compare.py <data> --counts 1 1000 100000 --repeats 3` | 아래 [비교 대상 코드](#비교-대상-코드) |
| 방법끼리 짝 측정(예: bs0 대 ZBI) | `python3 compare/pair_methods.py <data> <질의 파일 접두사> <출력 폴더> --method zbi= --method bs0=ZBI_METHOD=bs0` | §7.9-9 |
| 기계 상수와 천장 | `bash bench/hw_constants.sh` → `python3 compare/ceiling.py` | §3.5–3.6 |
| README 그림 | `python3 scripts/make_figures.py` | — |

측정 스크립트는 Linux용입니다(CPU 고정에 `taskset`, 메모리 제한에 `RLIMIT_DATA`). 팀의 Windows 하니스로 재려면
`python compare\run_experiment.py --data <data> --out <dir> --source "..." --bench build\zbi_r8bench.exe --runner <팀 job_runner.exe>`를
씁니다(`run_experiment.py`는 팀 스크립트에 실행 파일 선택 옵션만 더한 것, 원본은 `compare/r8_team/run_experiment.py`).
같은 VM에서도 시간대에 따라 같은 측정이 1.5배까지 달라졌으므로, **두 구현의 비교는 반드시 같은 세션에서 번갈아 잽니다**(AGENTS.md).

### 비교 대상 코드

보고서가 비교한 구조는 모두 이 저장소의 코드로 다시 돌릴 수 있습니다. 출처는 셋입니다: 팀 원본(R8), 보고서를 보고 재구현(CRR, BS·RS),
대조군(bs0).

| 구조 | 코드 | 출처 | 빌드 |
|---|---|---|---|
| **R8**(팀 최종 코드) | `compare/r8_team/r8_search.cpp` | 팀 원본, 받은 그대로(수정 금지) | Windows: CMake 타깃 `r8_bench` / Linux: `build/r8_bench_linux` |
| R8 하니스·Job 러너(Windows) | `compare/r8_team/r8_bench.cpp`, `job_runner.cpp`, `build.ps1`, `run_experiment.py`, `smoke_test.py`, `README.md` | 팀 원본, 받은 그대로 | CMake 타깃 `r8_bench`, `job_runner`(Windows에서만) |
| R8 하니스·러너(Linux 이식) | `compare/r8_linux/r8_bench_linux.cpp`(팀 `r8_search.cpp`를 그대로 포함), `compare/job_runner_linux.cpp` | 이식(Windows API → POSIX, 측정 방식은 같음) | `build/r8_bench_linux`, `build/job_runner_linux` |
| **CRR**(개선 보고서의 구조) | `compare/crr.hpp` | 보고서대로 재구현(원 코드를 받지 못함, 보고서 §6-11) | `build/zbi_r8bench`에 `ZBI_METHOD=crr` |
| **bs0**(빌드 0 + 이진 탐색) | `compare/zbi_r8bench.cpp` 안 | 대조군 | `build/zbi_r8bench`에 `ZBI_METHOD=bs0` |
| **BS·RS**(중간보고서) | `bench/baselines.hpp` | 중간보고서 설계대로 재구현(원 코드는 저장소에 없음) | `build/bench` (보고서 §5.2) |
| ZBI v3 / v2 | `include/zbi.hpp` / `include/zbi_v2.hpp` | 이 저장소 | `build/zbi_r8bench` / `build/v2/zbi_r8bench` |

팀의 10/30 초안 RS(두 단계 RadixSpline)는 코드를 받지 못해 넣지 않았고, 보고서 §1.2에 팀이 보고한 수치만 인용합니다.
측정 스크립트(`compare/run_experiment.py`)는 팀 원본(`compare/r8_team/run_experiment.py`)에 실행 파일과 러너를 고르는 옵션만
더한 것이라, 네 구조가 같은 질의 파일·같은 512MB 러너·같은 미리 읽기로 돌아갑니다.

```sh
# 빌드(make quick 또는 quickstart) 뒤 2천만 키 파일로 네 구조를 확인(모든 답을 정답과 대조). Windows에서는 python3 대신 python
python3 compare/quick_compare.py data/uniform_sparse_20M_uint32 --counts 1 1000 100000 --repeats 3
# 과제 데이터(2억 키, 800MB)로: data/uniform_sparse_200M_uint32 (make data)
```

결과는 `work/compare/<데이터>-<시각>/summary.md`(총 시간, 빌드, 최대 commit)에 씁니다. 방법마다 반복을 이어서 재므로
확인용이고, 두 방법의 차이를 주장할 때는 `compare/pair_methods.py`나 `compare/run_r8pair_v3.py`의 짝 측정을 씁니다.
Windows에서는 CMake가 팀의 `r8_bench.exe`와 `job_runner.exe`를 소스에서 빌드하고 `quick_compare.py`가 그것을 씁니다.

## 저장소 구성

| 경로 | 내용 |
|---|---|
| `include/zbi.hpp` | 자료구조 본체 v3(헤더 하나, Windows/POSIX 공용, 단일 스레드) |
| `include/zbi_v2.hpp` | v2: 보고서 §0–§6의 측정에 쓴 판(비교용으로 고정) |
| `include/platform.hpp` | 512MB 메모리 제한(Windows Job object / POSIX `RLIMIT_DATA`), CPU 고정, 메모리 측정 |
| `src/zbi_main.cpp` | 대화형 프로그램 |
| `bench/` | 벤치마크(`bench.cpp`), 기준선 재구현(`baselines.hpp`: 이진 탐색, 중간보고서 RadixSpline), 질의 생성, 검증 도구와 스크립트, 기계 상수 측정, 진단 도구, v3 창 측정(`probes/`) |
| `compare/` | 팀 R8 프로토콜 비교: 팀 R8 패키지 원본(`r8_team/`, 수정하지 않음), 그 Linux 이식(`job_runner_linux.cpp`, `r8_linux/`), 같은 하니스용 벤치(`zbi_r8bench.cpp`: ZBI·CRR·bs0), CRR 재구현(`crr.hpp`), 한 번에 비교(`quick_compare.py`), 짝 측정(`pair_methods.py`), 실행·집계·그림, 천장 분석, v2 대 v3 |
| `tools/` | SOSD 데이터 생성기(공식과 비트 단위 동일), 치우친·인증서 경계 테스트 파일 생성기 |
| `scripts/` | 빠른 시작(`quickstart.sh`, `quickstart.ps1`), README 그림(`make_figures.py`) |
| `results/` | 측정·검증 원자료([색인](results/README.md)) |
| `docs/figures/` | README 그림(밝은·어두운 테마) |
| `CMakeLists.txt`, `Makefile`, `Dockerfile` | 빌드(측정한 VM의 g++에서는 CMake로 만든 v3 실행 파일이 측정에 쓴 것과 바이트 단위로 같았습니다), 편의 명령, 컨테이너 |

## 기여하기

개선안은 PR로 올립니다. 먼저 [AGENTS.md](AGENTS.md)를 읽어 주세요(Claude Code는 `CLAUDE.md`를 통해 자동으로 읽습니다). 요점은 다음과 같습니다.

1. `include/zbi.hpp`를 바꿨으면 최소 `make exhaustive`가 통과해야 하고(새 경로를 건드렸으면 `make verify-paths`도), PR에 그 출력을 붙입니다.
   CI가 Linux(gcc, clang)와 Windows(MSVC)에서 빌드와 정답 확인을 다시 합니다.
2. 성능을 주장하려면 같은 세션에서 기존 구현과 번갈아 잰 비와 95% 구간을 붙입니다. 다른 날 잰 수치끼리 비교하지 않습니다.
3. Dense와 Sparse는 같은 코드여야 합니다(데이터별 분기 금지). Windows 경로도 계속 컴파일되어야 합니다.

아이디어는 [AGENTS.md](AGENTS.md) 7.1의 구조적 아이디어부터 보세요. 예: sparse의 작은 Q에서 질의당 읽기 ≈1.8회를 하한 1회로
(§6-7), 질의 수를 모를 때의 온라인 규칙의 경쟁비(정리 15), 묶음의 첫 호출에서 모델 결정을 앞당기기(§7.9-5).
PR에는 그 변경이 구조적 기여인지 구현 최적화인지 적고, 구조라면 바뀐 비용 항을 전/후 식으로 적습니다(PR 템플릿).

## 한계

- 측정은 Linux VM에서 Windows 조건(단일 코어, 512MB, 따뜻한 페이지 캐시)을 흉내 내 했습니다. Windows 실측은 아닙니다(보고서 §5.1, §6-3).
  CI가 Windows(MSVC)에서 빌드와 정답 확인을 하지만, CI 서버의 시간은 측정으로 쓰지 않습니다.
- 측정에 쓴 R8 하니스는 팀 원본(`compare/r8_team/`)의 Linux 이식입니다. 팀의 Windows 하니스 원본은 CI의 Windows 작업이 빌드해 돌리지만
  정답 확인용입니다. CRR은 원 코드를 받지 못해 보고서대로 재구현했습니다(§6-11).
- 탐침만 쓰는 구간(sparse 질의 1만–10만)에서는 v3의 이득이 없습니다(§7.9-6). 1000배의 천장은 v3에서도 그대로입니다(§7.9-1).
- **bs0에 대한 우위는 페이지 캐시 상태에 달려 있습니다.** 두 데이터 파일이 거의 전부 2MB 폴리오로 캐시된 날 같은 실행 파일로
  짝 측정(10쌍)을 했더니, sparse Q = 1만·3만에서 bs0가 1.29·1.31배 빨랐습니다(95% 구간 [0.643, 0.940], [0.700, 0.837]). dense와
  다른 Q에서는 ZBI가 빨랐습니다. 원인은 블록을 매핑으로 살지 정하는 가격("읽기 8회 = 폴트 1회")이 상수라서로 봅니다. 관측한 폴트
  비용으로 가격을 정하는 구조는 아직 구현하지 않았습니다(보고서 §7.9-9, `results/page_cache_2026-12-15/`).
