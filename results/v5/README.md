# ZBI v5 검증과 짝 측정

[설계와 증명](../../REPORT.md#711-v5의-매핑-비용과-블록-경계-키) · [현재 구현](../../include/zbi.hpp) · [검증 로그](verify/)

## 빌드와 검색 총시간

Linux 6.18.64, AMD EPYC 9V74, GCC 14.2의 `-O2 -std=c++17` 빌드를 썼다. 단일 스레드, CPU 1,
새 프로세스, `RLIMIT_DATA` 512,000,000바이트에서 측정했다. 실행 전에 매번 2억 키 파일을 순차로 읽었다.
파일 열기부터 질의 처리 중 모델을 만드는 시간까지 더했다. 질의 파일 읽기와 정답 대조는 R8 규약에 따라 제외했다.
같은 회차에 기준 구현과 v5를 연달아 측정하고 회차마다 순서를 뒤집었다. 회차별로 질의 수 순서를 섞고 적중과 부재의 순서도 바꿨다.

표의 배율은 **기준 구현 시간 / v5 시간**의 기하평균이다. 괄호는 회차별 로그 비율의 95% t 구간이다.
1보다 크면 v5가 빠르다. 구간에 1이 들어 있으면 두 구현의 차이를 확인하지 못했다.
구간은 각 조건에 대한 것이며 여러 비교에 대한 보정은 하지 않았다. 한 건은 부재 질의이고 나머지는 적중과 부재가 반씩이다.

본 측정은 2개 데이터셋 × 10가지 질의 수 × 5개 기준선의 100개 조건을 각 4회씩 짝지었다.
질의 수를 선언한 묶음 호출에서 400쌍 모두 v5가 빨랐다. 비교 대상별로 가장 작은 배율은
R8 4.03, CRR 2.65, RS 5.40, BS 5.67, bs0 1.27이었다. 이 표에서는 프로세스당 관측한 v5의 커밋이 최대 362.65 MB였다.

### dense

| 질의 수 | R8 | CRR | RadixSpline | BS | bs0 |
|---:|---:|---:|---:|---:|---:|
| 1 | 27,940 (19,247–40,559) | 6,019 (5,259–6,889) | 7,139 (4,112–12,394) | 8,146 (7,233–9,175) | 3.25 (2.14–4.93) |
| 10 | 17,368 (12,436–24,255) | 3,715 (3,288–4,198) | 4,636 (2,882–7,456) | 5,353 (5,067–5,656) | 5.45 (4.44–6.70) |
| 100 | 5,436 (4,974–5,941) | 1,122 (742.6–1,696) | 2,037 (1,740–2,385) | 1,731 (1,609–1,862) | 8.53 (4.42–16.46) |
| 1,000 | 605.7 (124.7–2,942) | 191.8 (153.9–239.1) | 260.9 (192.8–353.2) | 262.3 (238.1–289.0) | 7.65 (6.31–9.27) |
| 10,000 | 135.6 (128.8–142.7) | 22.71 (14.61–35.30) | 44.80 (34.60–57.99) | 39.03 (37.99–40.09) | 3.64 (2.80–4.75) |
| 30,000 | 43.81 (27.48–69.84) | 9.37 (7.70–11.40) | 15.80 (13.00–19.21) | 14.99 (12.68–17.71) | 2.81 (2.56–3.08) |
| 100,000 | 31.40 (26.34–37.44) | 6.32 (5.65–7.07) | 9.92 (8.21–11.98) | 10.40 (9.49–11.39) | 2.91 (2.73–3.10) |
| 1,000,000 | 23.40 (21.05–26.01) | 4.48 (4.11–4.89) | 12.60 (11.57–13.73) | 16.97 (14.44–19.96) | 13.98 (13.05–14.97) |
| 10,000,000 | 23.48 (20.75–26.56) | 2.65 (2.48–2.83) | 29.63 (27.87–31.50) | 61.16 (58.65–63.77) | 56.92 (46.32–69.95) |
| 50,000,000 | 55.59 (36.23–85.28) | 4.58 (4.16–5.05) | 85.36 (74.65–97.60) | 237.0 (207.5–270.7) | 239.5 (190.7–300.8) |

### sparse

| 질의 수 | R8 | CRR | RadixSpline | BS | bs0 |
|---:|---:|---:|---:|---:|---:|
| 1 | 24,391 (19,075–31,189) | 10,012 (8,346–12,010) | 6,108 (5,578–6,689) | 5,042 (3,856–6,592) | 2.14 (1.28–3.57) |
| 10 | 13,541 (11,935–15,363) | 5,949 (5,239–6,754) | 3,409 (2,955–3,934) | 3,111 (2,770–3,495) | 5.15 (3.42–7.77) |
| 100 | 2,763 (2,191–3,483) | 1,254 (1,015–1,549) | 698.0 (507.4–960.1) | 705.1 (603.5–823.8) | 7.03 (5.47–9.03) |
| 1,000 | 456.2 (348.3–597.5) | 207.0 (132.4–323.5) | 109.0 (100.0–118.8) | 84.97 (48.15–149.9) | 4.90 (3.98–6.03) |
| 10,000 | 65.47 (57.05–75.13) | 56.82 (38.41–84.04) | 16.08 (14.52–17.80) | 14.73 (14.01–15.50) | 2.20 (1.90–2.54) |
| 30,000 | 22.82 (21.05–24.72) | 18.13 (17.33–18.96) | 5.40 (4.78–6.10) | 5.67 (5.45–5.90) | 1.27 (1.16–1.40) |
| 100,000 | 27.64 (23.70–32.24) | 22.72 (21.07–24.49) | 7.74 (6.49–9.23) | 9.12 (8.60–9.67) | 3.59 (3.15–4.10) |
| 1,000,000 | 13.36 (9.62–18.54) | 10.14 (9.85–10.45) | 7.37 (5.65–9.61) | 12.03 (10.50–13.79) | 10.54 (9.95–11.17) |
| 10,000,000 | 4.03 (3.40–4.79) | 3.44 (3.06–3.87) | 11.12 (10.17–12.16) | 18.29 (17.50–19.11) | 17.41 (16.16–18.76) |
| 50,000,000 | 5.75 (5.14–6.44) | 4.03 (3.81–4.25) | 18.18 (16.88–19.59) | 36.38 (33.66–39.33) | 35.20 (33.31–37.20) |

### 측정 원자료

각 폴더의 `samples.csv`는 실행별 밀리초, 커밋, 체크섬, v5의 접근 횟수를 담는다.
`meta.json`은 검증 결과, 실행 파일과 입력의 SHA-256, 반복 수, CPU, 시작과 끝의 `Cached`·`FileHugePages`를 담는다.
`FileHugePages`는 시스템 전체 수치다. 실제 실행에서 관측한 이웃의 매핑 여부는 `fast`와 `trials`로 구분한다.

| 기준 | 출처와 측정 범위 | 반복 | 요약 | 원자료 | 실행 정보 |
|---|---|---:|---|---|---|
| R8 | 팀 원본 검색 코드, Linux 하니스 | 4 | [표](r8/summary.md) | [CSV](r8/samples.csv) | [JSON](r8/meta.json) |
| CRR | 개선 보고서에서 재구현 | 4 | [표](crr/summary.md) | [CSV](crr/samples.csv) | [JSON](crr/meta.json) |
| BS | 중간보고서의 전체 검사 후 이진 탐색 | 4 | [표](bs/summary.md) | [CSV](bs/samples.csv) | [JSON](bs/meta.json) |
| RS | 중간보고서의 청크별 RadixSpline 재구현 | 4 | [표](rs/summary.md) | [CSV](rs/samples.csv) | [JSON](rs/meta.json) |
| bs0 | 파일 매핑 후 바로 이진 탐색 | 4 | [표](bs0/summary.md) | [CSV](bs0/samples.csv) | [JSON](bs0/meta.json) |

R8은 별도 실행 파일이다. 나머지는 같은 실행 파일에서 `ZBI_METHOD`로 선택한다.
RS의 청크별 계획과 모델 구축은 각 묶음의 타이머 안에 포함한다. 사전 검증에서는 최대 질의 수의 모든 답을
정답 파일과 대조한다. 개별 시간 측정에서는 적중과 부재의 체크섬을 각각 비교한다.
원본 파일과 아래 큰 페이지 실험용 복사본의 해시는 같다. 서로 다른 측정 묶음의 절대 시간은 직접 비교하지 않는다.

## 매핑 시점과 질의 수 선언

| 비교 | 총 질의 수 | 호출 | 반복 | 요약 | 원자료 | 실행 정보 |
|---|---|---|---:|---|---|---|
| bs0, 공식 파일에서 1건·1천·1만·3만 건 추가 확인 | 선언 | 묶음 | 20 | [표](small/summary.md) | [CSV](small/samples.csv) | [JSON](small/meta.json) |
| bs0, 큰 페이지 | 선언 | 묶음 | 10 | [표](coverage/summary.md) | [CSV](coverage/samples.csv) | [JSON](coverage/meta.json) |
| bs0, 큰 페이지 | 미선언 | 묶음·단건 | 6 | [표](online/summary.md) | [CSV](online/samples.csv) | [JSON](online/meta.json) |
| bs0, 큰 페이지, 1천·3천 건 추가 확인 | 미선언 | 묶음·단건 | 20 | [표](recheck/summary.md) | [CSV](recheck/samples.csv) | [JSON](recheck/meta.json) |
| v4, 큰 페이지 | 선언 | 묶음·단건 | 6 | [표](previous/summary.md) | [CSV](previous/samples.csv) | [JSON](previous/meta.json) |
| 가격 측정·경계 키를 끈 v5, 큰 페이지 | 선언 | 묶음 | 6 | [표](ablation/summary.md) | [CSV](ablation/samples.csv) | [JSON](ablation/meta.json) |
| CRR, 공식 파일 | ZBI에만 미선언 | 묶음 | 4 | [표](stream/summary.md) | [CSV](stream/samples.csv) | [JSON](stream/meta.json) |

`probe`는 v5에서 `ZBI_NOCOVERAGE=1 ZBI_NOANCHOR=1`만 적용한다. 파일 매핑 주소 정렬은 그대로다.
`ZBI_NOHINT=1`에서는 ZBI에 전체 질의 수를 전달하지 않는다. 묶음 호출에는 이미 받은 키 개수가 알려져 있다.
단건 호출은 키마다 `find()` 한 번이다. CRR의 선언 기반 정책은 원래대로 유지한다.
최초 6회 측정에서 미선언 sparse 단건 1천 건의 95% 구간이 1을 포함해 별도로 20회씩 확인했다.
두 측정을 합산하지 않았다. 20회 확인에서 sparse 단건 1천 건은 1.15배(1.06–1.25),
3천 건은 1.09배(0.93–1.28)였다. 후자는 차이를 확인하지 못했다.
공식 파일에서 bs0와 별도로 20쌍씩 측정한 sparse 3만 건은 1.31배(1.25–1.37)였다.
같은 추가 측정의 sparse 1건에서는 20회 중 한 번 bs0가 앞섰다.

## 재현

루트에서 실행한다. 각 실험의 출력 폴더는 새 경로여야 한다. 검증과 측정을 동시에 실행하지 않는다.

```bash
make build && make data
sha256sum -c results/v5/zbi_hpp.sha256
make exhaustive
make verify-paths
mkdir -p work/v5-checks
for g in sosd adv cert; do R="$PWD/work/v5-checks" bash bench/verify_all.sh "$g"; done
# Only generate missing query pairs. Existing pairs are checked against the protocol hashes.
for ds in dense sparse; do
  mkdir -p "work/r8q/$ds"
  if [ ! -f "work/r8q/$ds/queries.hit.bin" ]; then
    build/zbi_r8bench gen "data/uniform_${ds}_200M_uint32" "work/r8q/$ds/queries" 25000000 20261105
  fi
done
for ref in crr r8 rs bs0 bs; do
  ZBI_REFERENCE=$ref ZBI_COUNTS=1,10,100,1000,10000,30000,100000,1000000,10000000,50000000 \
    python3 compare/run_r8pair_v3.py "work/v5-$ref" 4
done
ZBI_REFERENCE=bs0 ZBI_COUNTS=1,1000,10000,30000 python3 compare/run_r8pair_v3.py work/v5-small 20
ZBI_REFERENCE=crr ZBI_NOHINT=1 ZBI_COUNTS=1000,10000,30000,100000,1000000,10000000,50000000 \
  python3 compare/run_r8pair_v3.py work/v5-stream 4
```

### v4 실행 파일 복원

v4를 기록한 커밋 `bd3d9a56e008`에서 필요한 파일을 추출한다. 현재 소스는 그대로 둔다.
이 VM에서는 복원 후 빌드한 실행 파일의 SHA-256도 [측정한 v4](previous/meta.json)와 일치했다.

```bash
v4=$(mktemp -d work/v4-source.XXXXXX)
git archive bd3d9a56e008 include compare/zbi_r8bench.cpp compare/crr.hpp | tar -x -C "$v4"
(cd "$v4" && sha256sum -c ../../results/v4/zbi_hpp.sha256)
g++ -O2 -std=c++17 "$v4/compare/zbi_r8bench.cpp" -o "$v4/bench"
```

### 큰 페이지 실험

Linux에서 별도 복사본에만 큰 페이지를 요청한다. 커널과 파일 시스템에 따라 요청이 적용되지 않을 수 있다.
최초 세 실험의 두 파일에서는 측정 직전 2 MiB 정렬 매핑을 진단했을 때 각각 `FilePmdMapped`가 780,288 KiB였다.
이는 그때의 진단값이며 모든 실행에 같은 매핑이 유지된다는 보장은 없다. 추가 확인과 두 기능을 끈 비교 직전에는 큰 페이지 요청을 다시 적용했다.

```bash
export SOSD_DATA=$(mktemp -d work/v5-pages.XXXXXX)
python3 - <<'PY'
import mmap, os, pathlib, shutil
for ds in ('sparse', 'dense'):
    src = pathlib.Path('data') / f'uniform_{ds}_200M_uint32'
    dst = pathlib.Path(os.environ['SOSD_DATA']) / src.name
    with src.open('rb') as inp, dst.open('xb') as out:
        shutil.copyfileobj(inp, out, 8 << 20)
        out.flush()
        os.fsync(out.fileno())
    with dst.open('rb') as f:
        os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
        with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
            m.madvise(mmap.MADV_HUGEPAGE)
            sum(m[i] for i in range(0, len(m), 4096))
PY
small=1,10,100,1000,3000,10000,30000,100000
ZBI_REFERENCE=bs0 ZBI_COUNTS=$small python3 compare/run_r8pair_v3.py work/v5-coverage 10
ZBI_REFERENCE=bs0 ZBI_NOHINT=1 ZBI_BOTH_CALLS=1 ZBI_COUNTS=$small \
  python3 compare/run_r8pair_v3.py work/v5-online 6
ZBI_V4_BENCH="$v4/bench" ZBI_COUNTS=1000,3000,10000,30000,100000 \
  python3 compare/run_r8pair_v3.py work/v5-previous 6
# Repeat the page preparation on the scratch copies before the second group.
python3 - <<'PYCODE'
import mmap, os, pathlib
for path in pathlib.Path(os.environ['SOSD_DATA']).glob('uniform_*_200M_uint32'):
    with path.open('rb') as f:
        os.posix_fadvise(f.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
        with mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
            m.madvise(mmap.MADV_HUGEPAGE)
            sum(m[i] for i in range(0, len(m), 4096))
PYCODE
ZBI_REFERENCE=bs0 ZBI_NOHINT=1 ZBI_BOTH_CALLS=1 ZBI_COUNTS=1000,3000 \
  python3 compare/run_r8pair_v3.py work/v5-recheck 20
ZBI_REFERENCE=probe ZBI_COUNTS=1000,10000,30000,100000 \
  python3 compare/run_r8pair_v3.py work/v5-ablation 6
unset SOSD_DATA
```

### 보관된 결과 확인

```bash
copy=$(mktemp -d work/v5-summary.XXXXXX)
cp results/v5/r8/{meta.json,samples.csv} "$copy/"
python3 compare/run_r8pair_v3.py --summarize "$copy"
diff -u results/v5/r8/summary.md "$copy/summary.md"
```

[일반 검사](verify/exhaustive.txt)와 [경로별 전수 검사](verify/paths.txt)는 키 2천만 개 파일을 사용했다.
[2억 키 파일](verify/sosd.txt), [치우친 분포](verify/adv.txt), [인증 경계](verify/cert.txt)는 무작위 혼합 검사다.
162회 총 60,208,510,412건에서 불일치는 없었다.
