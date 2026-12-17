# results/ — 측정과 검증의 원자료

여기 있는 파일은 보고서(`REPORT.md`)의 수치가 나온 원자료입니다. **측정한 그대로 두는 기록**이므로 고치지 않습니다.
새로 잰 결과는 `work/`(git이 무시)에 쓰고, 보고서에 반영하기로 한 측정만 새 폴더로 추가합니다(AGENTS.md 참고).
파일 안의 `/home/user/...` 경로는 측정한 기계의 경로입니다.

| 경로 | 내용 | 보고서 |
|---|---|---|
| `summary.md`, `bench_raw.csv`, `fig_total_vs_q.png`, `fig_speedup_vs_q.png`, `bench_run.log`, `ablation_run.log` | 중간보고서 규칙의 비교(ZBI·BS·RS)와 ablation, v2 | §5.2, §5.5 |
| `bench_cold.csv`, `cold_run.log` | 페이지 캐시가 차가울 때의 보조 실험, v2 | §5.7 |
| `r8proto/<data>-<method>/` | 팀 R8 프로토콜(`compare/run_experiment.py`)의 실행 하나하나: `samples.csv`·`samples.jsonl`(원자료), `summary.csv`, `config.json`, `query_manifest.json`(질의 파일 해시), `verification.json` | §5.3 |
| `r8proto/summary.md`, `r8proto/fig_*.png` | R8·CRR·bs0·ZBI(v2) 요약표와 그림 | §5.3, §5.4 |
| `r8proto/*-null/`, `null_bound.md`, `null_bound_*.txt` | 모델 없는 null 프로그램으로 잰 하한(불가능성 증명) | §3.6 |
| `hw_constants*.txt`, `hw_constants.json` | 이 기계의 기본 연산 비용(읽기, 폴트, 스캔 등) | §3.5–3.6 |
| `ceiling.md`, `r8proto/fig_ceiling.png` | 속도 향상의 천장, 지배 조건, 1000배 교차점 | §3.5–3.6, §5.4 |
| `reads_per_query_sparse.txt` | sparse에서 질의당 읽기 횟수 | §6-7 |
| `verify_*.txt`, `verify_*.log` | v2의 정확성 검증 로그(2^32 전수, 존재 키 전부, 무작위 혼합, 테이블, SIMD 커널) | §4 |
| `zbi_hpp.sha256` | v2 검증 당시 `zbi.hpp`의 해시(지금의 `include/zbi_v2.hpp`) | §8 |
| `v3/` | **v3(최종 구현)** 검증 로그 222개 실행, 창 모양 측정(`win_probe.txt`, `frt_probe.txt`), 검증한 `zbi.hpp`의 해시 | §7.4, §7.7 |
| `r8proto/v3pair/` | v2와 v3를 짝지어 잰 R8 프로토콜(720회): `samples.*`, `meta.json`, `summary.md` | §7.8 |
| `r8proto/v3/` | 같은 비교를 팀 프로토콜의 블록 순서 그대로 잰 것 | §7.8 |
| `r8proto/v3_prefix/` | 호출 단계 문제를 고치기 전 v3의 측정(고친 이유의 기록) | §7.8 |
| `page_cache_2026-12-15/` | 데이터 파일이 큰 폴리오로 캐시된 상태에서 bs0 대 ZBI 짝 측정(`paired/`, `compare/pair_methods.py`)과 `compare/quick_compare.py` 실행들. 설명과 명령은 폴더의 `README.md` | §7.9-9 |
| `v5_windows/` | **Windows 11 실측**: v5 대 R8·CRR·RS(재구현·중간보고서 원본)·BS·bs0의 짝 측정 12개 실험(`summary.md`, `samples.csv`, `meta.json`), `win_prices.exe`의 원시 연산 비용, 조건·해시·한계를 적은 `README.md` | §7.13 |
| `archive/` | 개발 중 이전 단계의 측정·검증(보고서가 인용하지 않음). 비교용으로만 남김 | — |

README의 그림(`docs/figures/`)은 `python3 scripts/make_figures.py`가 이 폴더의 `ceiling.md`와 `r8proto/v3pair/summary.md`에서 다시 그립니다.
