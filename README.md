# ZBI v5 — 자기정제 보간 인덱스 (Zero-Build Index)

[![CI](https://github.com/jungwuk-ryu/zero-build-index/actions/workflows/ci.yml/badge.svg)](https://github.com/jungwuk-ryu/zero-build-index/actions/workflows/ci.yml)

ZBI는 정렬된 uint32 키 2억 개에서 입력한 키가 **처음 등장하는 위치**를 찾습니다. 위치는 0부터 세며, 없는 키에는 `-1`을 반환합니다.
파일을 열 때 키 개수와 양 끝 키만 읽고, 질의가 쌓일 때 필요한 인덱스를 만듭니다.
SOSD의 dense와 sparse 모두 [같은 C++17 헤더](include/zbi.hpp)를 사용합니다.

[성능 비교](#v5와-팀-기준선-비교) · [동작 원리](#어떻게-동작하나) · [빠른 시작](#빠른-시작) · [검증](#검증) · [측정 재현](#성능-측정) · [과거 소스](#과거-소스와-버전별-실행)

## v5와 팀 기준선 비교

**팀 최종 구현은 RadixSpline입니다.** 아래 표와 그래프의 RadixSpline(RS) 수치는
팀 중간보고서를 바탕으로 재구현한 [`ChunkedRS`](bench/baselines.hpp)를 측정한 결과입니다.
팀 최종 소스와 v5를 직접 비교한 측정값은 아직 없습니다.

**질의 수를 미리 알리고 묶음으로 검색했을 때, 400쌍 모두 v5가 기준 구현보다 빨랐습니다.**
비교 기준은 새 프로세스에서 **초기 빌드와 모든 질의 처리에 걸린 총시간**입니다.
dense와 sparse에서 질의 1건부터 5천만 건까지 10가지 규모로 [다섯 기준선](#비교-대상-코드)을 각각 v5와 비교했습니다.
총 100개 조건에서 같은 질의로 4회씩 짝을 지어 실행했고, 회차마다 실행 순서를 바꿨습니다.

그림의 각 칸은 **기준 구현 총시간 ÷ v5 총시간**의 기하평균입니다. 1보다 크면 v5가 빠릅니다.
열은 질의 수를 나타내며 K는 천 건, M은 백만 건입니다.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/figures/v5_vs_team.dark.svg">
  <img src="docs/figures/v5_vs_team.light.svg" width="100%" alt="dense와 sparse에서 질의 수별로 RadixSpline 재구현, R8, CRR, BS, bs0의 총시간을 v5와 비교한 표. 최소 배율은 sparse 3만 건의 bs0 대비 1.27배입니다.">
</picture>

아래 표는 1천 건과 5천만 건에서의 배율을 비교합니다. 괄호는 회차별 로그 비율로 계산한 95% 신뢰구간입니다.
[전체 100개 조건의 배율과 신뢰구간](results/v5/README.md#빌드와-검색-총시간)에서 나머지 질의 수도 확인할 수 있습니다.

| 기준 구현 | dense 1천 건 | sparse 1천 건 | dense 5천만 건 | sparse 5천만 건 |
|---|---:|---:|---:|---:|
| [RadixSpline 재구현](results/v5/rs/summary.md) | 260.9 (192.8–353.2) | 109.0 (100.0–118.8) | 85.36 (74.65–97.60) | 18.18 (16.88–19.59) |
| [R8](results/v5/r8/summary.md) | 605.7 (124.7–2,942) | 456.2 (348.3–597.5) | 55.59 (36.23–85.28) | 5.75 (5.14–6.44) |
| [CRR](results/v5/crr/summary.md) | 191.8 (153.9–239.1) | 207.0 (132.4–323.5) | 4.58 (4.16–5.05) | 4.03 (3.81–4.25) |
| [BS](results/v5/bs/summary.md) | 262.3 (238.1–289.0) | 84.97 (48.15–149.9) | 237.0 (207.5–270.7) | 36.38 (33.66–39.33) |
| [bs0](results/v5/bs0/summary.md) | 7.65 (6.31–9.27) | 4.90 (3.98–6.03) | 239.5 (190.7–300.8) | 35.20 (33.31–37.20) |

### RadixSpline 재구현과 v5의 총시간

`ChunkedRS`는 빌드할 때 전체 파일의 정렬 상태를 검사하고 체크섬을 계산합니다. 키를 65,536개씩 묶어 각 청크의 첫 키도 저장합니다.
v5는 두 번의 읽기로 검색을 시작합니다. 질의가 적을 때는 이 초기 비용 차이가 총시간의 대부분을 차지합니다.
두 구현 모두 질의 처리 중에 모델을 만드는 시간까지 포함했습니다.

질의 5천만 건에서 v5는 RadixSpline 재구현보다 dense에서 **85.36배**, sparse에서 **18.18배** 빨랐습니다.
두 구현의 격차가 가장 작았던 조건은 sparse 3만 건으로, 배율은 [5.40배(95% 신뢰구간 4.78–6.10)](results/v5/rs/summary.md#sparse-batch)였습니다.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/figures/v5_total_time.dark.svg">
  <img src="docs/figures/v5_total_time.light.svg" width="100%" alt="질의 1건부터 5천만 건까지 RadixSpline 재구현과 ZBI v5의 평균 총시간을 밀리초로 비교한 그래프. dense와 sparse의 모든 측정 지점에서 v5의 총시간이 짧습니다.">
</picture>

두 축은 로그 눈금입니다. 표와 그래프는 [RadixSpline 재구현과 v5를 함께 측정한 4회](results/v5/rs/samples.csv)의 산술평균이며 단위는 **밀리초(ms)**입니다.
위 배율은 각 회차에서 먼저 비율을 구해 평균을 내므로 표의 평균 시간끼리 나눈 값과 다를 수 있습니다.

| 질의 수 | dense RS | dense v5 | sparse RS | sparse v5 |
|---:|---:|---:|---:|---:|
| 1 | 154.7 | 0.02287 | 159.1 | 0.02603 |
| 1,000 | 155.8 | 0.607 | 152.4 | 1.400 |
| 10,000 | 174.2 | 3.856 | 157.9 | 9.833 |
| 30,000 | 165.3 | 10.479 | 167.4 | 31.050 |
| 1,000,000 | 323.3 | 25.639 | 501.3 | 68.536 |
| 50,000,000 | 5,707.0 | 66.955 | 15,851.4 | 871.405 |

### 측정 조건과 한계

Linux에서 AMD EPYC 9V74의 한 코어에 고정하고 매번 새 프로세스를 512 MB 한도로 실행했습니다.
매 실행 전에 2억 키 파일을 순차로 읽어 페이지 캐시를 채웠습니다. 질의가 1건일 때는 없는 키를 찾고, 나머지 조건에서는 있는 키와 없는 키를 절반씩 찾습니다.
파일 열기부터 검색 중 인덱스 생성까지 총시간에 포함하며, 질의 파일 읽기와 정답 대조는 제외합니다.
Windows 노트북에서의 성능은 아직 측정하지 않았습니다.

- **다섯 기준선 전체에서 격차가 가장 작았던 조건**은 sparse 3만 건입니다. [bs0와의 비교](results/v5/bs0/summary.md)에서 bs0는 38.84 ms, v5는 30.54 ms로 1.27배(1.16–1.40)였습니다.
  [추가 20회 측정](results/v5/small/summary.md)에서는 1.31배(1.25–1.37)였고, 같은 실험의 sparse 1건에서는 20회 중 한 번 bs0가 앞섰습니다.
- **페이지 캐시 상태**에 따라 매핑 비용이 달라집니다. [큰 페이지로 캐시한 별도 실험](results/v5/coverage/summary.md)에서 sparse 3만 건의 bs0 대비 배율은 5.63배(5.46–5.80)였습니다.
- **총 질의 수를 모르는 경우**에는 호출 방식도 중요합니다. [큰 페이지에서 키를 하나씩 전달한 실험](results/v5/recheck/summary.md)의 sparse 3천 건은 bs0 대비 1.09배(0.93–1.28)로 차이를 확인하지 못했습니다.
  [v5에만 총수를 알리지 않은 묶음 검색](results/v5/stream/summary.md) 5천만 건은 CRR 대비 dense 2.60배(2.42–2.79), sparse 3.21배(3.09–3.33)였습니다.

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

x86-64에서 C++17, CMake 3.16 이상, Python 3과 NumPy를 사용합니다. 인덱스 본체는 별도 라이브러리가 필요 없습니다.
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

```powershell
py -m pip install numpy
powershell -ExecutionPolicy Bypass -File scripts\quickstart.ps1
.\build\zbi.exe data\uniform_sparse_20M_uint32
```

직접 빌드할 때는 `cmake -S . -B build`와 `cmake --build build --config Release`를 차례로 실행합니다.
전수 검증 도구는 POSIX 전용이므로 WSL이나 Docker를 사용합니다.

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

`make quick`을 실행한 뒤 아래 명령으로 **여섯 구현**의 정답과 실행 시간을 확인할 수 있습니다.

```sh
python3 compare/quick_compare.py data/uniform_sparse_20M_uint32 \
  --methods rs r8 crr bs bs0 zbi --counts 1 1000 100000 --repeats 3
```

이 명령은 구현별로 연속 실행하며 `work/compare/`에 결과를 저장합니다.
상단의 성능 비교를 재현하려면 [2억 키 파일과 질의 생성 및 짝 측정 명령](results/v5/README.md#재현)을 사용합니다.
[실행별 원자료](results/v5/README.md#측정-원자료)에는 빌드 시간, 적중·부재 검색 시간, 메모리 사용량과 체크섬이 있습니다.

[그래프 생성기](scripts/make_figures.py)는 저장된 v5 측정값을 읽어 밝은 테마와 어두운 테마의 SVG를 생성합니다.
Matplotlib을 설치한 뒤 `python3 scripts/make_figures.py`를 실행하면 됩니다.

### 비교 대상 코드

| 구현 | 내용 | 출처 |
|---|---|---|
| [ZBI v5](include/zbi.hpp) | 보간으로 시작해 수요에 따라 탐색 범위를 좁히는 인덱스 | 현재 구현 |
| [RadixSpline](bench/baselines.hpp) | 청크별 스플라인 인덱스 | 팀 중간보고서를 바탕으로 재구현한 `ChunkedRS` |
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
