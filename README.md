# ZBI v5 — 자기정제 보간 인덱스 (Zero-Build Index)

[![CI](https://github.com/jungwuk-ryu/zero-build-index/actions/workflows/ci.yml/badge.svg)](https://github.com/jungwuk-ryu/zero-build-index/actions/workflows/ci.yml)

ZBI는 정렬된 uint32 키 2억 개에서 입력한 키가 **처음 등장하는 위치**를 찾습니다. 위치는 0부터 세며, 없는 키에는 `-1`을 반환합니다.
파일을 열 때 키 개수와 양 끝 키만 읽고, 질의가 쌓일 때 필요한 인덱스를 만듭니다.
SOSD의 dense와 sparse 모두 [같은 C++17 헤더](include/zbi.hpp)를 사용합니다.

이 저장소는 팀 **최종 보고서**의 자료구조(ZBI)와 그 설계·증명·측정을 담고 있습니다. 설계 근거는 [REPORT.md](REPORT.md)에 있습니다.
중간보고서에서 선택했던 RadixSpline과 팀이 만든 R8·CRR은 이 보고서의 비교 기준선입니다.

[성능 비교](#v5와-팀-기준선-비교) · [동작 원리](#어떻게-동작하나) · [빠른 시작](#빠른-시작) · [검증](#검증) · [측정 재현](#성능-측정) · [과거 소스](#과거-소스와-버전별-실행)

## v5와 팀 기준선 비교

ZBI v5는 최종 보고서에서 제안하는 자료구조이고, 비교 기준선은 팀이 지금까지 만든 구현입니다.
**중간보고서에서 팀이 선택한 자료구조는 RadixSpline(RS)**입니다. 최종 보고서는 먼저 이 중간보고서의 구현과 v5를 직접 비교하고,
이어서 R8, CRR, BS, bs0까지 같은 조건에서 비교합니다. 직접 비교에는 [중간보고서용 소스](compare/rs_team/README.md)의
[`SplineIndex`](compare/rs_team/src/spline.hpp)를 사용했습니다. 팀에서 받은 핵심 헤더는 그대로 두고 파일 매핑과 메모리 할당을 Linux에 맞게 이식했습니다.

[제공 문서 5종과 소스 분석](docs/provided/README.md) · [최종 보고서 §7.12](REPORT.md#712-중간보고서-radixspline과-v5의-직접-비교) · [설계 근거와 참고문헌](REPORT.md#참고문헌) · [원자료와 재현 방법](results/v5_midterm/README.md)

### 중간보고서 RadixSpline과 v5의 총시간

2억 키 파일에서 **질의 5천만 건을 묶음으로 처리할 때 v5는 기본 설정의 RS보다 dense에서 68.33배, sparse에서 13.16배 빨랐습니다.**
총시간에는 파일 열기, 초기 인덱스 구축, 질의 계획, 적중·부재 검색, 검색 도중 만든 인덱스와 결과 체크섬까지 포함합니다.
컴파일, 질의 파일 읽기와 정답 대조는 제외합니다.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/figures/v5_midterm.dark.svg">
  <img src="docs/figures/v5_midterm.light.svg" width="100%" alt="질의 1건부터 5천만 건까지 dense와 sparse에서 중간보고서 RadixSpline 기본 설정과 ZBI v5의 평균 총시간. 두 데이터 모두 모든 측정 지점에서 v5의 시간이 짧았습니다.">
</picture>

표는 총 질의 수를 미리 알리고 [기본 묶음 검색을 4회씩 실행한 결과](results/v5_midterm/rs_team/samples.csv)의 산술평균입니다. 단위는 밀리초(ms)입니다.

| 질의 수 | dense RS | dense v5 | sparse RS | sparse v5 |
|---:|---:|---:|---:|---:|
| 1 | 107.82 | 0.048 | 102.52 | 0.022 |
| 1,000 | 95.87 | 0.534 | 102.95 | 1.351 |
| 30,000 | 126.23 | 1.846 | 135.96 | 5.474 |
| 1,000,000 | 323.31 | 10.927 | 577.37 | 50.429 |
| 50,000,000 | 6,674.74 | 97.759 | 13,688.03 | 1,041.220 |

**질의가 적을 때는 정렬 검사 비용이 큽니다.** RS는 기본적으로 2억 키의 정렬 상태를 검사합니다. v5는 입력이 정렬돼 있다고 가정합니다.
RS에서도 이 검사를 생략하면 1천 건에서의 격차가 dense 6.39배, sparse 5.09배로 줄어듭니다.
5천만 건에서는 RS가 3,052개 청크의 모델을 모두 만들고, v5는 검증한 등차 구간에서 위치를 계산하거나 압축 리프에서 후보를 찾습니다.

| RS 묶음 설정 | dense 1천 건 | sparse 1천 건 | dense 5천만 건 | sparse 5천만 건 |
|---|---:|---:|---:|---:|
| [기본](results/v5_midterm/rs_team/summary.md) | 179.51 (155.86–206.75) | 88.27 (42.86–181.79) | 68.33 (61.95–75.37) | 13.16 (11.95–14.50) |
| [정렬 검사 생략](results/v5_midterm/rs_trusted/summary.md) | 6.39 (5.61–7.28) | 5.09 (4.02–6.45) | 70.45 (66.61–74.51) | 14.60 (13.76–15.49) |

각 칸은 같은 회차의 **RS 총시간 ÷ v5 총시간**을 기하평균한 배율입니다. 괄호는 로그 비율로 계산한 95% 신뢰구간입니다. 설정별로 v5도 다시 측정했습니다.

- **질의 수를 모르는 단건 검색**은 1건부터 10만 건까지 5회씩 측정했습니다. 1천 건에서 [기본 RS](results/v5_midterm/rs_team_single/summary.md) 대비 dense 192.84배, sparse 54.16배였고, [정렬 검사를 생략한 RS](results/v5_midterm/rs_trusted_single/summary.md) 대비 각각 14.93배, 5.59배였습니다.
- **네 실험의 72개 조건에서 측정한 320쌍** 모두 v5의 총시간이 짧았습니다. 격차가 가장 작았던 조건은 정렬 검사를 생략한 dense 묶음 1건으로 1.62배(1.17–2.25)였습니다. [별도 정답 검증](results/v5_midterm/verify.txt)에서 두 구현의 답 980,563,552개를 대조해 불일치가 없었습니다.
- **환경과 한계**도 함께 봐야 합니다. Linux에서 GCC 14.2로 컴파일하고 AMD EPYC 9V74 한 코어와 512,000,000바이트의 데이터 영역 한도를 적용했습니다. 파일을 미리 읽고 매번 새 프로세스에서 실행했습니다. 1건은 부재 질의이며 나머지는 적중·부재가 절반씩입니다. 묶음 실험에서 관측한 최대 `VmData`는 RS 76.24 MB, v5 429.76 MB입니다. Windows나 캐시가 비어 있는 환경에서는 결과가 달라질 수 있습니다(Windows 11 데스크톱 한 대에서 잰 결과는 아래 "Windows 11에서 잰 결과"에 있습니다).

### 기존 다섯 기준선과의 비교

기존 [다섯 기준선 실험](results/v5/README.md)은 R8의 측정 방식으로 100개 조건에서 400쌍을 비교했고, 이 실험에서도 v5가 모두 앞섰습니다.
아래 그림의 **RS (reimpl.)**은 중간보고서를 읽고 재구현한 [`ChunkedRS`](bench/baselines.hpp)입니다.
이 구현은 청크별 조회 수를 여러 호출에 걸쳐 누적합니다. 위에서 측정한 원본은 계획을 세울 때마다 조회 수를 다시 셉니다.
두 실험의 묶음 크기와 시간 측정 범위가 달라 각각의 실험 안에서 배율을 비교해야 합니다.

그림의 각 칸은 **기준 구현 총시간 ÷ v5 총시간**의 기하평균입니다. 1보다 크면 v5가 빠릅니다.
열은 질의 수를 나타내며 K는 천 건, M은 백만 건입니다.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/figures/v5_vs_team.dark.svg">
  <img src="docs/figures/v5_vs_team.light.svg" width="100%" alt="dense와 sparse에서 질의 수별로 RadixSpline 재구현, R8, CRR, BS, bs0의 총시간을 v5와 비교한 표. 최소 배율은 sparse 3만 건의 bs0 대비 1.27배입니다.">
</picture>

[전체 배율과 95% 신뢰구간](results/v5/README.md#빌드와-검색-총시간) · [RS 재구현과의 총시간 그래프](docs/figures/v5_total_time.light.svg)

- **다섯 기준선 전체에서 격차가 가장 작았던 조건**은 sparse 3만 건입니다. [bs0와의 비교](results/v5/bs0/summary.md)에서 bs0는 38.84 ms, v5는 30.54 ms로 1.27배(1.16–1.40)였습니다.
  [추가 20회 측정](results/v5/small/summary.md)에서는 1.31배(1.25–1.37)였고, 같은 실험의 sparse 1건에서는 20회 중 한 번 bs0가 앞섰습니다.
- **페이지 캐시 상태**에 따라 매핑 비용이 달라집니다. [큰 페이지로 캐시한 별도 실험](results/v5/coverage/summary.md)에서 sparse 3만 건의 bs0 대비 배율은 5.63배(5.46–5.80)였습니다.
- **총 질의 수를 모르는 경우**에는 호출 방식도 중요합니다. [큰 페이지에서 키를 하나씩 전달한 실험](results/v5/recheck/summary.md)의 sparse 3천 건은 bs0 대비 1.09배(0.93–1.28)로 차이를 확인하지 못했습니다.
  [v5에만 총수를 알리지 않은 묶음 검색](results/v5/stream/summary.md) 5천만 건은 CRR 대비 dense 2.60배(2.42–2.79), sparse 3.21배(3.09–3.33)였습니다.

### Windows 11에서 잰 결과

Windows 11 데스크톱 한 대(Ryzen 5 1600X, SATA SSD, MSVC)에서 팀의 `job_runner.exe`(Job object 512,000,000B)와 R8 프로토콜로 쟀습니다. 측정하는 동안 **다른 프로그램들이 CPU를 쓰고 있어서**
모든 실행의 전체 CPU 사용률(`sys_busy`)을 함께 기록했고, 조건마다 6회(일부 12–20회) 반복해 같은 회차의 짝으로 비교했습니다. 입력 파일의 SHA-256은 Linux 측정과 같습니다.

- **R8, BS, RS 재구현, 중간보고서 RS 원본**에는 모든 칸(각 120쌍)에서 v5가 빨랐습니다. 가장 작은 배율은 R8 2.29(1.94–2.71, sparse 1천만 건), 중간보고서 RS 원본 1.60(1.24–2.08, dense 100만 건)입니다.
- **차이를 확인하지 못한 칸이 있습니다.** dense 1천만·5천만 건의 CRR(1.11(0.89–1.40), 1.18(0.93–1.49). 12회 재측정에서도 구간이 1을 포함), 질의 1천–3만 건 근처의 bs0(20회 재측정에서 dense 3만 건 1.04(0.84–1.31), sparse 1만 건 1.02(0.90–1.14)), 정렬 검사를 생략한 RS(sparse 1만 건 0.82(0.56–1.20))입니다.
- 이 기계에서 위치 지정 읽기(`ReadFile`) 한 번은 7.5–9.3 µs, 블록 하나의 매핑 첫 접근은 2.4 µs입니다. Linux VM에서는 반대로 읽기(0.54 µs)가 매핑 첫 접근(1.5 µs)보다 쌌고, v5의 구매 임계는 그 가격에서 정했습니다.
  위 칸들은 이 **가격 상수**와 모순되지 않지만, 임계를 바꿔 다시 재지 않았으므로 원인은 확정하지 못했습니다. 구조적 성과가 아니라 측정 기여입니다.

[Windows 측정 전체(조건, 표, 해시, 재현)](results/v5_windows/README.md) · [보고서 §7.13](REPORT.md#713-windows-실측)

## 어떻게 동작하나

과제의 실행 조건은 Windows 10, Visual Studio 2022 이상, 단일 스레드, 메모리 512 MB입니다. 질의는 여러 줄로 나누어 입력할 수 있습니다.
평가 기준은 총시간, 자료구조의 적합성, 선택 근거입니다. ZBI는 파일 이름이나 사전 스캔으로 분포를 구분하지 않습니다.
두 데이터셋에 같은 규칙을 적용하고, 실제로 처리한 질의와 이미 알려진 질의 수를 바탕으로 다음 단계를 정합니다.

1. **두 번 읽고 시작합니다.** 키 개수와 양 끝 키로 위치를 보간합니다. 초기 빌드에서 읽는 양은 O(1)입니다.
   예측이 빗나가면 확인한 위치와 키를 저장해 다음 보간 범위를 좁힙니다.
2. **읽기 비용을 측정합니다.** 64 KiB 블록별로 필요한 위치를 직접 읽다가 반복 접근 비용이 커지면 파일을 매핑합니다.
   v5는 초기 탐침에서 최대 8쌍의 위치를 확인합니다. 한 번의 페이지 폴트로 1 MiB 떨어진 이웃까지 매핑되면 전환 시점을 앞당길 수 있습니다.
3. **남은 검색 비용과 인덱스 생성 비용을 비교합니다.** 보간이 자주 빗나가면 64 KiB 블록의 첫 키 12,208개로 검색 범위를 좁힐 수 있습니다.
   총 질의 수를 모르면 지금까지 처리한 질의와 현재 명령에 남은 키 수를 사용합니다.
4. **첫 일치 위치를 확인합니다.** 원본 키나 키를 보존한 압축 데이터로 답을 확인합니다. 등차 구간은 모든 값을 확인한 뒤에만 산술식으로 답합니다.
   보간이 계속 빗나가면 이진 탐색으로 전환해 개별 검색의 최악 비용을 O(log n)으로 제한합니다.

| 선택지 | 확인 방법 | 추가 공간 |
|---|---|---:|
| 탐침 유지 | 보간한 위치의 앞뒤 키를 확인하고 필요하면 탐색 범위를 줄입니다. | 디렉터리 최대 약 4.3 MB |
| 블록 경계 키 | 64 KiB마다 첫 키를 저장합니다. 첫 예측의 오차로 다음 검사 위치를 보정합니다. | 48,836바이트 |
| 표본 모델 | 256키마다 표본 하나로 정확한 탐색 구간을 정합니다. | 약 7.3 MB |
| 미세 테이블 | 슬롯별 시작 위치로 원본 탐색 범위를 정합니다. | 약 16.8 MB |
| 압축 리프 | 상위 24비트가 같은 키의 하위 바이트를 64바이트 리프에 모아 비교합니다. 그룹이 넘치면 원본을 검색합니다. | 약 357.9 MB |

v5의 [설계와 비용 분석](REPORT.md#711-v5의-매핑-비용과-블록-경계-키)은 각 구조를 언제 만들고 어떤 원본 접근을 줄이는지 설명합니다.
SIMD와 미리 읽기 같은 구현 최적화는 자료구조 선택과 구분합니다. 본 측정에서 관측한 v5의 최대 커밋 메모리는 362.65 MB였습니다.

## 빠른 시작

x86-64에서 CMake 3.16 이상, Python 3과 NumPy를 사용합니다. v5 본체는 C++17 헤더 하나로 동작합니다. 전체 빌드에는 중간보고서 비교 프로그램(`rs_pair`)을 위해 C++20 컴파일러가 필요합니다.
[데이터 생성기](tools/gen_sosd_uniform.py)는 [SOSD](https://github.com/learnedsystems/SOSD)의 공식 uniform 파일과 같은 데이터를 만듭니다.
기본 경로는 `data/`이며 기존 파일이 있으면 `SOSD_DATA`로 폴더를 지정할 수 있습니다.

### Linux / WSL

저장소 루트에서 실행합니다. `make quick`은 키 2천만 개로 빌드와 정답을 확인하고 작은 벤치마크를 실행합니다.

```sh
make quick
build/zbi data/uniform_sparse_20M_uint32
```

한 줄에 키를 공백으로 구분해 입력합니다. `help`로 명령을 보고 `quit`으로 종료합니다.
`file keys.txt out.txt`는 입력 파일의 정수를 묶음으로 검색해 결과를 `out.txt`에 씁니다.

### 대화형 실행

아래는 공식 sparse 파일에서 확인한 v5의 입력과 출력입니다. `make data-sosd`는 2억 키 파일 두 개를 준비하며 약 1.6 GB를 사용합니다.
`--quiet`을 붙이면 위치만 출력합니다.

```sh
make data-sosd
printf '%s\n' '18 41 2651188809 4294967294' 'find 19 2651188810 4294967295' quit \
  | build/zbi data/uniform_sparse_200M_uint32 --quiet
```

```text
0 1 123456789 199999999
-1 -1 -1
```

`--quiet`을 빼면 빌드와 검색 시간이 표시됩니다. 사용한 경로에 따라 매핑 비용 측정(`# coverage`),
블록 경계 키(`# block anchors`), 압축 리프(`# packed radix leaves`) 통계도 확인할 수 있습니다.

### Windows (x64)

Visual Studio 2022의 C++ 데스크톱 개발 도구 또는 MinGW-w64를 설치합니다.
기본 스크립트는 2천만 키 파일로 실행하며, `-Full` 옵션을 주면 공식 2억 키 파일을 사용합니다.
CMake가 없으면 스크립트가 [`scripts\build_windows.ps1`](scripts/build_windows.ps1)로 `cl.exe`를 직접 호출합니다(CMake와 같은 플래그).
Windows 10 기본인 PowerShell 5.1과 PowerShell 7에서 모두 확인했습니다.

```powershell
py -m pip install numpy
powershell -ExecutionPolicy Bypass -File scripts\quickstart.ps1
.\build\zbi.exe data\uniform_sparse_20M_uint32
```

직접 빌드할 때는 `cmake -S . -B build`와 `cmake --build build --config Release`를 차례로 실행합니다.
전수 검증 도구는 POSIX 전용이므로 WSL이나 Docker를 사용합니다.
Windows에서 잰 측정은 [results/v5_windows](results/v5_windows/README.md)에 있습니다.

### Docker

```sh
docker build -t zbi .
docker run --rm -v "$PWD/data:/zbi/data" zbi
```

Apple Silicon Mac에서는 빌드와 실행에 `--platform linux/amd64`를 추가합니다. 에뮬레이션에서 나온 시간은 성능 비교에서 제외합니다.

## 검증

[v5 검증 기록](results/v5/verify/)에서 **162회에 걸쳐 60,208,510,412건을 확인했고 불일치는 0건**이었습니다.
정답은 `std::lower_bound` 또는 정렬된 데이터를 순서대로 읽는 독립 검사로 구했습니다.

| 대상 | 확인 범위 | 기록 |
|---|---|---|
| 2천만 키 dense·sparse | uint32 값 2³²개 전부를 묶음과 단건으로 검사한 4회 | [일반 전수 검사](results/v5/verify/exhaustive.txt) |
| 2천만 키 sparse | 블록 경계 키, 표본 모델, 압축 리프, 미세 테이블과 SIMD 경로를 강제한 전수 검사 10회 | [경로별 검사](results/v5/verify/paths.txt) |
| 공식 2억 키와 예외 사례 | 적중·부재를 섞은 무작위 검사 | [SOSD](results/v5/verify/sosd.txt) · [치우친 분포](results/v5/verify/adv.txt) · [인증 경계](results/v5/verify/cert.txt) |

```sh
sha256sum -c results/v5/zbi_hpp.sha256
make exhaustive
make verify-paths
```

[검증과 측정 재현 절차](results/v5/README.md#재현)에 무작위 검사 명령도 있습니다. 더 넓은 범위의 전수 검사는 `make verify-full`로 실행하며 로그는 `work/verify/`에 남습니다.

## 성능 측정

`make quick`은 [중간보고서 원본과 v5의 경계값 검사](compare/test_rs_pair.py)를 포함합니다. 원본과의 직접 비교는 [2억 키 데이터 생성부터 4개 실험을 재현하는 명령](results/v5_midterm/README.md#재현)을 따릅니다.

기존 다섯 기준선과 v5는 아래 명령으로 빠르게 비교할 수 있습니다. 여기서 `rs`는 재구현입니다.

```sh
python3 compare/quick_compare.py data/uniform_sparse_20M_uint32 \
  --methods rs r8 crr bs bs0 zbi --counts 1 1000 100000 --repeats 3
```

이 명령은 구현별로 연속 실행하며 `work/compare/`에 결과를 저장합니다.
기존 다섯 기준선의 수치를 재현하려면 [2억 키 파일과 질의 생성 및 짝 측정 명령](results/v5/README.md#재현)을 사용합니다.
[실행별 원자료](results/v5/README.md#측정-원자료)에는 빌드 시간, 적중·부재 검색 시간, 메모리 사용량과 체크섬이 있습니다.

[그래프 생성기](scripts/make_figures.py)는 저장된 v5 측정값을 읽어 밝은 테마와 어두운 테마의 SVG를 생성합니다.
Matplotlib을 설치한 뒤 `python3 scripts/make_figures.py`를 실행하면 됩니다.

### 비교 대상 코드

| 구현 | 내용 | 출처 |
|---|---|---|
| [ZBI v5](include/zbi.hpp) | 보간으로 시작해 수요에 따라 탐색 범위를 좁히는 인덱스 | 현재 구현 |
| [중간보고서 RadixSpline](compare/rs_team/src/spline.hpp) | 계획 단위별 청크 스플라인과 지연 구축 | 팀 원본 `SplineIndex`를 [공통 측정기](compare/rs_pair.cpp)로 실행(`rs_team`, `rs_trusted`) |
| [기존 RS 재구현](bench/baselines.hpp) | 청크별 스플라인 인덱스 | 팀 중간보고서를 바탕으로 재구현한 `ChunkedRS` |
| [R8](compare/r8_team/r8_search.cpp) | 직접 주소 목차와 하위 바이트 배열로 구성한 압축 인덱스 | 팀 원본 검색 코드를 [Linux 하니스](compare/r8_linux/r8_bench_linux.cpp)에서 실행 |
| [CRR](compare/crr.hpp) | Header·Rank·Low 분할과 등차 접두부 | 팀 개선 보고서에 따라 재구현 |
| [BS](bench/baselines.hpp) | 전체 검사 후 이진 탐색 | 팀 중간보고서에 따라 재구현 |
| [bs0](compare/zbi_r8bench.cpp) | 파일을 매핑하고 바로 이진 탐색 | 초기 빌드 비용의 영향을 확인하는 대조군 |

Windows에서는 CMake가 [팀 원본](compare/r8_team/)에서 `r8_bench.exe`와 `job_runner.exe`를 빌드합니다.
[측정 스크립트](compare/run_experiment.py)로 같은 질의 파일과 512 MB 제한을 적용할 수 있습니다.

## 과거 소스와 버전별 실행

현재 헤더와 이전 세 버전의 헤더를 함께 보관합니다. v3와 v4의 원본 커밋에는 당시의 CLI, 측정 코드와 문서도 있습니다.
v2는 저장소 최초 커밋에 들어 있던 헤더입니다. 이전 버전은 별도 폴더에 빌드합니다. 아래 비교 명령은 `make quick`이 만든 2천만 키 파일을 사용합니다.

| 버전 | 자료구조 소스 | 당시의 코드와 측정 기록 |
|---|---|---|
| v2 | [zbi_v2.hpp](include/zbi_v2.hpp) | [최초 커밋의 v2 헤더](https://github.com/jungwuk-ryu/zero-build-index/blob/31d9c7cfc598c2d50f3b97d3bcd42507d108882b/include/zbi_v2.hpp) · 보고서 §0–6 |
| v3 | [zbi_v3.hpp](include/zbi_v3.hpp) | [원본 커밋](https://github.com/jungwuk-ryu/zero-build-index/tree/31d9c7cfc598c2d50f3b97d3bcd42507d108882b) · [검증](results/v3/) |
| v4 | [zbi_v4.hpp](include/zbi_v4.hpp) | [원본 커밋](https://github.com/jungwuk-ryu/zero-build-index/tree/bd3d9a56e008f6135b3e961baa67ee4d9219cff9) · [검증과 측정](results/v4/) |
| v5 | [zbi.hpp](include/zbi.hpp) | [현재 검증과 측정](results/v5/) |

```sh
sha256sum -c include/history.sha256
cmake -S . -B build -DZBI_BUILD_HISTORY=ON -DZBI_BUILD_V2=ON
cmake --build build --config Release -j
python3 compare/quick_compare.py data/uniform_sparse_20M_uint32 --methods zbi_v2 zbi_v3 zbi_v4 zbi --counts 1 1000 100000 --repeats 2
```

위 명령은 같은 하니스에서 네 헤더를 비교합니다. 원래 소스 트리 전체가 필요하면 Linux에서 아래처럼 새 폴더에 꺼낼 수 있습니다.

```sh
mkdir -p work
for rev in 31d9c7c bd3d9a5; do
  folder=$(mktemp -d "work/$rev.XXXXXX")
  git archive "$rev" | tar -x -C "$folder"
  echo "$folder"
done
```

[직전 버전과의 짝 측정](results/v5/previous/summary.md)에서는 큰 페이지로 캐시한 dense 1천 건에서 v5가 v4보다 묶음과 단건 모두 느렸습니다.
[v2·v3 그래프](docs/figures/)와
[버전별 측정 기록](results/README.md)도 보존했습니다. 이전 그래프는 `python3 scripts/make_figures.py --legacy`로 생성합니다.

## 기여하기

[기여 지침](AGENTS.md)과 [설계 보고서](REPORT.md)를 먼저 확인해 주세요. 본체를 변경하면 `make exhaustive`를,
검색 경로를 변경하면 `make verify-paths`도 실행합니다. 성능 변화는 같은 세션에서 두 구현을 번갈아 측정한 배율과 95% 구간으로 보고합니다.
기존 측정 기록과 과거 헤더, 팀 원본은 그대로 두고 새 결과는 별도 폴더에 보관합니다.
