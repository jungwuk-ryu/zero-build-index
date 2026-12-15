# ZBI v4 검증과 측정

[현재 구현](../../include/zbi.hpp)과 [설계·검증·재현 명령](../../REPORT.md#710-v4에서-바뀐-질의-처리와-검증)을 함께 볼 수 있다.
저장소 루트에서 `sha256sum -c results/v4/zbi_hpp.sha256`으로 검증에 쓴 헤더인지 확인한다.

## 총 시간

SOSD dense와 sparse 2억 키 파일에서 각각 1건부터 5천만 건까지 9가지 질의 수를 썼다. 추가 확인과 매핑 실험은 아래 표의 질의 수만 썼다.
실행마다 데이터 파일을 순차로 읽고 단일 스레드, 새 프로세스, 512 MB 제한에서 측정했다.
총 시간은 파일 열기, 탐색, 질의 중 만드는 모델과 테이블의 비용을 포함한다.
질의 파일을 읽는 시간과 답을 검사하는 시간은 R8 규약에 따라 제외한다.

| 비교 대상 | 질의 수 | 호출 | 조건별 반복 | 원자료 | 실행 정보 |
|---|---|---|---:|---|---|
| [v3](paired/summary.md) | 선언 | 묶음·단건 | 10 | [CSV](paired/samples.csv) | [JSON](paired/meta.json) |
| [v3](online/summary.md) | 미선언 | 묶음·단건 | 4 | [CSV](online/samples.csv) | [JSON](online/meta.json) |
| [v3 추가 확인](recheck/summary.md) | 미선언, 1건·10만 건만 | 묶음·단건 | 20 | [CSV](recheck/samples.csv) | [JSON](recheck/meta.json) |
| [매핑을 앞당긴 실험](early/summary.md) | 미선언, 2만·3만·5만·10만 건 | 묶음·단건 | 6 | [CSV](early/samples.csv) | [JSON](early/meta.json) |
| [팀 R8의 Linux 이식](r8/summary.md) | 선언 | 묶음 | 4 | [CSV](r8/samples.csv) | [JSON](r8/meta.json) |
| [팀 보고서로 재구현한 CRR](crr/summary.md) | 선언 | 묶음 | 4 | [CSV](crr/samples.csv) | [JSON](crr/meta.json) |
| [매핑 후 이진 탐색 bs0](bs0/summary.md) | 선언 | 묶음 | 4 | [CSV](bs0/samples.csv) | [JSON](bs0/meta.json) |

각 표에서 같은 회차의 기준 구현 시간과 v4 시간의 비를 구했다. 기하평균이 1을 넘으면 v4가 빠르다.
95% 구간이 1을 포함하면 차이를 확인할 수 없다. 측정 묶음이 다른 절대 시간끼리는 비교하지 않는다.
CRR과 bs0는 v4와 같은 실행 파일에서 `ZBI_METHOD`로 선택하므로 실행 파일 해시가 같다. CSV의 `method` 열로 구분한다.

보관된 CSV에서 요약을 다시 만들 때는 작업용 복사본을 쓴다.

```sh
mkdir -p work
copy=$(mktemp -d work/v4-summary.XXXXXX)
cp results/v4/paired/{meta.json,samples.csv} "$copy/"
python3 compare/run_r8pair_v3.py --summarize "$copy"
diff -u results/v4/paired/summary.md "$copy/summary.md"
```

## 정확성

- [묶음 및 단건](verify/exhaustive.txt)과 [경로를 지정한 검사](verify/paths.txt)에서 2천만 키 파일을 대상으로 모든 uint32 값과 64비트 경계 14개를 12회 확인했다.
- [공식 2억 키](verify/sosd.txt), [치우친 키](verify/adv.txt), [등차 구간과 경계](verify/cert.txt)는 무작위 혼합 질의와 접근 정책별 검사다.
- 각 비교 실행의 JSON에는 측정 전에 최대 질의 수의 답을 모두 대조한 결과가 있다. 추가 확인과 매핑 실험은 10만 건, 나머지는 5천만 건이다. 개별 시간 측정에서는 존재·부재 질의의 체크섬을 비교했다.
