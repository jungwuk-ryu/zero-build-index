# 중간보고서 RadixSpline과 ZBI v5의 직접 비교

[중간보고서 코드](../../compare/rs_team/) · [공통 측정 코드](../../compare/rs_pair.cpp) · [제공 문서 분석](../../docs/provided/) · [최종 보고서 §7.12](../../REPORT.md#712-중간보고서-radixspline과-v5의-직접-비교)

정렬된 uint32 키 2억 개가 든 dense·sparse 파일에서 **첫 위치를 반환하거나 부재를 확인하는 총시간**을 쟀다.
총 질의 수를 알려 주는 묶음 호출과 알려 주지 않는 단건 호출을 구분했다.
각각 RadixSpline의 기본 설정과 정렬 검사를 생략하는 `--trusted-input` 설정을 v5와 비교했다.

## 실험별 기록

| RadixSpline 설정 | 호출 방식 | 질의 수 | 조건당 반복 | 요약·95% 신뢰구간 | 원자료 | 환경·해시 |
|---|---|---:|---:|---|---|---|
| 기본 | 총수 선언, 묶음 | 1–5천만 | 4 | [결과](rs_team/summary.md) | [CSV](rs_team/samples.csv) | [JSON](rs_team/meta.json) |
| 정렬 검사 생략 | 총수 선언, 묶음 | 1–5천만 | 4 | [결과](rs_trusted/summary.md) | [CSV](rs_trusted/samples.csv) | [JSON](rs_trusted/meta.json) |
| 기본 | 총수 미선언, 단건 | 1–10만 | 5 | [결과](rs_team_single/summary.md) | [CSV](rs_team_single/samples.csv) | [JSON](rs_team_single/meta.json) |
| 정렬 검사 생략 | 총수 미선언, 단건 | 1–10만 | 5 | [결과](rs_trusted_single/summary.md) | [CSV](rs_trusted_single/samples.csv) | [JSON](rs_trusted_single/meta.json) |

72개 조건에서 320쌍을 측정했다. 관측한 320쌍 모두 v5가 빨랐다.
아래 배율은 같은 회차의 **RadixSpline 총시간 ÷ v5 총시간**을 기하평균한 값이고, 괄호는 로그 비율에 대한 95% t 구간이다.
각 구간은 한 조건에만 적용하며 다중 비교 보정은 하지 않았다. 개별 총시간은 산술평균이다.
실험마다 v5도 다시 측정했다. 서로 다른 행의 밀리초를 나눠 배율을 만들지 않았다.

| 호출 및 설정 | dense 1천 건 | sparse 1천 건 | 해당 실험에서 가장 작은 배율 |
|---|---:|---:|---|
| 묶음, 기본 | 179.51 (155.86–206.75) | 88.27 (42.86–181.79) | sparse 1천만 건 7.61 (6.05–9.58) |
| 묶음, 정렬 검사 생략 | 6.39 (5.61–7.28) | 5.09 (4.02–6.45) | dense 1건 1.62 (1.17–2.25) |
| 단건, 기본 | 192.84 (132.19–281.33) | 54.16 (20.87–140.56) | sparse 10만 건 5.13 (2.88–9.14) |
| 단건, 정렬 검사 생략 | 14.93 (11.67–19.09) | 5.59 (4.88–6.42) | sparse 10만 건 3.42 (3.04–3.84) |

## 코드 분석과 해석

- **실제 코드와 이전 비교의 차이.** 이전 [rs](../v5/rs/summary.md)는 [ChunkedRS](../../bench/baselines.hpp)다. 이 구현은 열 때 정렬 검사와 체크섬 계산을 수행하고 청크별 조회 수를 호출 간에 누적한다. 첨부본 [SplineIndex](../../compare/rs_team/src/spline.hpp)는 기본적으로 정렬 상태를 검사한다. 결과 체크섬은 조회 시간에 포함한다. 묶음에서는 `plan()`을 호출할 때마다 빈도를 초기화하며 이미 만든 모델은 유지한다.
- **초기 빌드.** 65,536행씩 3,052개 청크로 나뉜다. 총수가 알려진 기본 모드에서는 1,526건 미만이면 상위 배열 없이 전체 범위 이진 탐색을 쓴다. 단건 지연 구축 모드는 상위 배열을 처음부터 만든다. 정렬을 신뢰하는 실험은 파일 길이와 헤더 확인을 유지하고 전체 정렬 검사만 생략한다. v5도 정렬을 입력 조건으로 둔다.
- **모델의 생성과 검증.** 같은 계획 묶음에서 한 청크의 조회가 512건 이상이면 8행마다 표본을 읽고 기울기 오차 범위 16을 사용해 스플라인을 만든다. 키 상위 비트로 두 점을 찾아 보간하고 예측 위치 앞뒤 24칸을 검사한다. 필요하면 지수적으로 범위를 넓혀 이진 탐색한다. 청크 경계에 걸친 중복 키는 다음 청크의 첫 키를 포함하는 구간에서 확인한다. 단건은 누적 512번째 조회에 구축한다.
- **왜 측정기를 따로 두었나.** 원본은 계획 한 번에 최대 4,194,304건, 검색 한 번에 최대 262,144건을 처리한다. 종전 측정기의 65,536건마다 빈도를 초기화하면 균일 분포에서 청크당 평균 약 21건으로 임계값에 훨씬 못 미친다. 새 측정기는 원본 단위를 유지했다. 기본 묶음에서 100만 건까지는 양쪽 데이터 모두 모델이 0개였다. 1천만·5천만 건은 3,052개 전부가 구축됐고, 스플라인 점은 dense 6,104개, sparse 549,808개였다.
- **시간이 갈리는 구간.** 기본 묶음 1천 건에서 초기 빌드만 dense 95.65 ms, sparse 102.53 ms다. 검사를 끈 조건에서는 1천 건의 배율이 크게 줄어든다. 반면 5천만 건에서는 기본 설정의 `plan_ms`만 dense 1,831.91 ms, sparse 3,275.24 ms다. 조회 빈도 집계와 모델 생성을 모두 포함한 값이다. v5는 큰 묶음에서 연속 구간의 전수 인증 또는 압축 리프 구축에 든 시간까지 검색 시간에 더한다.

## 측정 조건과 한계

- Linux 6.18.64 x86-64, AMD EPYC 9V74, GCC 14.2, 두 구현 모두 `-O2 -std=c++20`. 한 번에 한 프로세스에서 한 스레드로 검색한다. 매번 파일을 순차로 미리 읽고 새 프로세스를 CPU 1에 고정한다. [실행기](../../compare/job_runner_linux.cpp)가 `RLIMIT_DATA`를 512,000,000바이트로 설정한다.
- 원본 [spline.hpp](../../compare/rs_team/src/spline.hpp)는 그대로 컴파일했다. Linux용 [platform.hpp.in](../../compare/rs_posix/platform.hpp.in)은 파일 매핑과 가상 메모리 예약을 POSIX로 옮겼다. CMake가 원본 `lower` 및 `gallop_lower`를 그대로 가져온다. Windows 빌드는 원본 `platform.hpp`를 사용한다. 측정은 Linux에서 수행했다.
- 과거 Windows 실행 파일과 구분하기 위해 새 실행 파일, 입력 및 질의의 SHA-256을 보관했다. 원본의 `--interactive`는 단건 검색을 사용한다. 이 실험은 해당 정책을 재현하고 콘솔 입출력은 제외한다. 원본 일괄 실행기는 짝수만 허용한다. 공통 측정기는 1건일 때만 부재 질의 하나를 사용하며, 나머지는 적중과 부재가 절반씩이다.
- 입력은 기존 R8 형식의 정수 키와 64비트 정답 쌍이다. 파일 읽기·분리·정답 대조는 제외한다. `build_ms = initial_build_ms + plan_ms`, `total_ms = build_ms + hit_ms + miss_ms`다. 검색 시간에 두 구현 모두 원본과 같은 결과 체크섬을 포함한다. 회차별로 질의 수 순서를 섞고 구현 순서와 적중·부재 순서를 뒤집는다.
- 묶음 측정의 최대 관측 `VmData`는 RS 76.24 MB, v5 429.76 MB다. 단건은 RS 1.68 MB, v5 11.36 MB다. 묶음에서는 양쪽 모두 질의 레코드와 키·결과 버퍼가 포함된다. 1 ms 간격의 표본이며 읽기 전용 파일 매핑의 상주량이나 Windows Job의 측정값과는 차이가 있다.
- 결과는 페이지 캐시가 따뜻한 균일 분포에 해당한다. 특히 1건은 타이머 오차와 파일 열기 비용에 민감하다. 학교 Windows 장비, 다른 접근 순서, 콜드 캐시에서 같은 배율을 보장하지 않는다.

## 재현

저장소 루트에서 실행한다. 기존 질의 파일은 재사용하며 측정기가 해시를 확인한다.
빌드·검증과 측정을 동시에 실행하지 않는다. 측정 출력은 매번 새 디렉터리에 둔다.

```bash
make build && make data-sosd
sha256sum -c results/v5/zbi_hpp.sha256
python3 compare/test_rs_pair.py
for ds in dense sparse; do
  mkdir -p "work/r8q/$ds"
  if [ ! -f "work/r8q/$ds/queries.hit.bin" ]; then
    build/zbi_r8bench gen "data/uniform_${ds}_200M_uint32" "work/r8q/$ds/queries" 25000000 20261105
  fi
done
out=$(mktemp -d work/rs-study.XXXXXXXX)
unset ZBI_NOHINT ZBI_BOTH_CALLS ZBI_DECLARE
for mode in rs_team rs_trusted; do
  ZBI_REFERENCE=$mode ZBI_COUNTS=1,10,100,1000,10000,30000,100000,1000000,10000000,50000000 \
    python3 compare/run_r8pair_v3.py "$out/$mode" 4
done
for mode in rs_team rs_trusted; do
  ZBI_REFERENCE=$mode ZBI_NOHINT=1 ZBI_COUNTS=1,10,100,1000,3000,10000,30000,100000 \
    python3 compare/run_r8pair_v3.py "$out/${mode}_single" 5
done
python3 compare/test_rs_pair.py --replay "$out"
```

검증 모드는 최대 질의 수에서 먼저 모든 위치를 확인한다. 시간 측정에서는 호출별 체크섬을 비교한다.
[추가 검증](verify.txt)은 72개 조건 각각에서 두 구현과 두 질의 순서를 모두 재실행하고 개별 위치 및 보관된 체크섬을 확인한다.

저장된 요약을 확인할 때는 임시 폴더에 원자료를 복사한다.

```bash
tmp=$(mktemp -d)
cp results/v5_midterm/rs_team/{meta.json,samples.csv} "$tmp/"
python3 compare/run_r8pair_v3.py --summarize "$tmp"
diff -u results/v5_midterm/rs_team/summary.md "$tmp/summary.md"
```
