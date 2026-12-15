# 페이지 캐시가 큰 폴리오일 때의 bs0 대 ZBI (2026-12-15)

`REPORT.md` §7.9-9의 원자료. 같은 VM, 같은 실행 파일(`build/zbi_r8bench`, sha256 `c9edf25f…`: `results/r8proto/v3pair/meta.json`의
v3와 같은 파일), 같은 데이터(sha256이 `results/r8proto`의 것과 같음)에서 잰 것이다.

## 측정 때의 상태

- 4 vCPU, 16GB. 두 공식 데이터 파일(각 800MB)이 페이지 캐시에 있었고, `/proc/meminfo`의 `FileHugePages`가 1,634,304kB였다.
  두 파일이 거의 전부 2MB 폴리오(큰 페이지)로 캐시에 있었다는 뜻이다. 이 상태에서는 파일 매핑의 폴트 한 번이 2MB를 매핑할 수 있어
  매핑 위에서 탐색하는 방법(bs0, ZBI가 매핑을 산 블록)의 폴트 비용이 작아진다.
- 이전 측정(`results/r8proto/`, `results/r8proto/v3pair/`) 때의 `FileHugePages`는 기록하지 않았다. 그래서 두 상태의 차이가
  폴리오 크기 때문이라는 것은 추정이다. 확인된 것은 sparse 묶음 Q = 1만에서 bs0가 29.0ms(`results/r8proto/summary.md`, §5.3)에서
  8.6ms(이번)로 3.4배 빨라졌고, 같은 v3 실행 파일은 10.4ms(`results/r8proto/v3pair/summary.md`, §7.8)에서 11.0ms로 거의 그대로라는
  것이다. 두 기록은 서로 다른 세션에서 쟀으므로 이 비교는 방향만 본다.

## 짝 측정 (`paired/`) — 결론은 여기서 낸다

`compare/pair_methods.py`로 R8 프로토콜(새 프로세스, 512MB 러너, 실행마다 데이터 파일 순차 미리 읽기, 반복마다 hit/miss 순서와
Q 순서를 바꿈)을 따르되, (반복, Q)마다 방법들을 붙여 재고 홀수 반복에서 순서를 뒤집었다. 10쌍, 묶음 호출(R8 하니스의 64K 묶음).
질의 파일은 아래 `quick_compare` 실행이 만든 것(시드 20261105)이다.

```sh
python3 compare/pair_methods.py $SOSD_DATA/uniform_sparse_200M_uint32 work/compare/<run>/zbi/queries work/pair/sparse200M \
  --counts 100 1000 3000 10000 30000 100000 --repeats 10 \
  --method zbi= --method bs0=ZBI_METHOD=bs0 --method zbi_map=ZBI_DECLARE=200000000,ZBI_NOTABLE=1,ZBI_NOSAM=1
python3 compare/pair_methods.py $SOSD_DATA/uniform_dense_200M_uint32 work/compare/<run>/zbi/queries work/pair/dense200M \
  --counts 100 1000 10000 100000 --repeats 10
```

bs0/ZBI 총 시간 비의 기하평균과 95% 구간(1보다 크면 ZBI가 빠르다):

| Q | sparse | dense |
|---:|---:|---:|
| 100 | 2.757 [1.967, 3.863] | 7.330 [4.001, 13.427] |
| 1,000 | 1.104 [0.913, 1.334] | 2.949 [2.334, 3.727] |
| 3,000 | 1.053 [0.919, 1.208] | — |
| 10,000 | **0.777 [0.643, 0.940]** | 1.494 [1.239, 1.802] |
| 30,000 | **0.765 [0.700, 0.837]** | — |
| 100,000 | 3.998 [3.641, 4.389] | 14.893 [13.885, 15.974] |

- sparse Q = 1만·3만에서 bs0가 ZBI보다 1.29·1.31배 빠르다(구간이 1을 넘지 않는다). Q = 1천·3천은 차이를 보이지 못했다.
- dense는 모든 Q에서 ZBI가 빠르다.
- `zbi_map`은 진단용이다. 질의 수를 2억으로 선언하고 표본 모델과 테이블을 끈 것이라 첫 접근부터 블록을 매핑으로 산다
  (선언을 속이므로 정책으로는 쓸 수 없다). sparse에서 기본 ZBI 대비 Q = 3천 0.619, 1만 0.323, 3만 0.292배(1.6–3.4배 빠름)이고
  Q = 100에서는 8.9배 느리다. 이 상태에서는 매핑을 사는 쪽이 더 일찍 이득이 된다는 뜻이고, 손해의 원인이 rent → buy 임계값
  (REPORT §6-9의 "읽기 8회 = 폴트 1회", 폴트가 비쌌을 때 잰 상수)이라는 근거다.

## quick_compare 실행 (나머지 폴더) — 참고용

`python3 compare/quick_compare.py <data> --counts ... --repeats N --methods ...`의 결과다. 방법마다 모든 반복을 이어서 재므로
(짝이 아님) 결론에는 쓰지 않는다. 폴더마다 `summary.md`(평균), 방법별 `summary.csv`, `config.json`(`env`에 `ZBI_` 변수),
`verification.json`(모든 답의 대조 결과)이 있다. 질의 파일(`*.bin`)과 원 샘플은 넣지 않았다.

| 폴더 | 데이터 | 방법 | Q | 반복 |
|---|---|---|---|---:|
| `uniform_sparse_20M_uint32-…133354` | sparse 2천만 | r8, crr, bs0, zbi | 1, 1천, 10만 | 2 |
| `uniform_sparse_20M_uint32-…133407`, `…133505` | sparse 2천만 | bs0, zbi | 100, 1천, 1만 | 10 |
| `uniform_dense_20M_uint32-…133408` | dense 2천만 | bs0, zbi | 100, 1천, 1만 | 10 |
| `uniform_sparse_200M_uint32-…133440` | sparse 2억 | bs0, zbi | 100, 1천, 1만 | 10 |
| `uniform_sparse_200M_uint32-…133543` | sparse 2억 | zbi (`zbi_map`과 같은 환경 변수) | 1천, 1만 | 10 |
| `uniform_sparse_200M_uint32-…133546` | sparse 2억 | bs0, zbi | 1천, 1만 | 10 |
| `uniform_sparse_200M_uint32-…133607` | sparse 2억 | bs0, zbi | 1천–100만 | 5 |
| `uniform_dense_200M_uint32-…133622` | dense 2억 | bs0, zbi | 1천–100만 | 5 |

2천만 키 파일(`tools/gen_sosd_uniform.py`로 만든 작은 파일)은 동작 확인용이고 과제의 데이터가 아니다.
