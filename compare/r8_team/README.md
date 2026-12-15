# R8 공식 SOSD 측정 도구

이 프로그램은 **사용자가 준비한 SOSD uint32 파일**로 R8의 정답, 구축·검색 시간, 메모리 제한을 검사합니다. 폴더의 시험 결과는 도구 자체를 작은 합성 데이터로 확인한 결과이며 공식 200M 실측 결과가 아닙니다.

## 1. 준비

- Windows 10/11, Visual Studio 2022 이상에서 **C++를 사용한 데스크톱 개발** 설치
- Python 3 설치 (측정 스크립트는 추가 패키지 불필요)
- 폴더 전체를 같은 위치에 둡니다. `r8_bench.cpp`가 `r8_search.cpp`를 포함하므로 두 파일을 하나의 Visual Studio 프로젝트에 별도 소스로 동시에 추가하지 마세요. 제공 빌드 스크립트 사용을 권장합니다.

PowerShell에서 이 폴더로 이동한 다음:

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
.\build\r8_search.exe --self-test
```

## 2. 공식 데이터 준비

교수님이 제공한 파일이 있으면 그것을 사용하세요. 없는 경우 공식 SOSD 저장소의 `gen_uniform.py`를 받아 생성할 수 있습니다.

- 공식 생성기: https://github.com/learnedsystems/SOSD/blob/master/gen_uniform.py
- 생성기 옵션: `--uint32 --many` = Dense 200M, 여기에 `--sparse` 추가 = Sparse 200M
- 생성기에는 NumPy가 필요하며, 데이터 생성 과정은 R8의 512MB 평가 대상이 아닙니다. 파일당 800,000,008바이트입니다.

공식 저장소를 내려받은 폴더에서:

```powershell
python -m pip install numpy
New-Item -ItemType Directory -Force data
python gen_uniform.py --uint32 --many
python gen_uniform.py --uint32 --many --sparse
```

사용한 저장소 commit, Python/NumPy 버전, 실행 명령을 기록하세요. 공식 생성기에서 확인한 기본 seed는 42입니다. 생성기의 원본을 보존하고 파일 SHA256도 남깁니다. 아래 도구는 형식·행 수·정렬성을 검사하지만 임의 파일이 공식 파일인지 자동 인증하지는 않습니다.

## 3. 전체 실험 실행

실제 파일 경로와 **아직 없는 결과 폴더**를 지정하세요.

```powershell
python .\run_experiment.py --data "C:\SOSD\data\uniform_dense_200M_uint32" --out "C:\R8-results\dense-01" --source "SOSD commit 및 생성 명령을 여기에 기록"
python .\run_experiment.py --data "C:\SOSD\data\uniform_sparse_200M_uint32" --out "C:\R8-results\sparse-01" --source "SOSD commit 및 생성 명령을 여기에 기록"
```

기본값: 실제 200,000,000행을 요구하고, Q=1천/100만/1천만, 각 10회, 존재 50%·부재 50%, 512,000,000바이트 제한입니다. 기본 정답 파일은 클래스별 500만 건, 두 파일 합계 약 120MB입니다. 성공·부재 검색 순서는 반복마다 번갈아 바뀝니다. 클래스 안 검색은 생성 순서대로 한 건씩 끝냅니다. 두 클래스를 무작위로 섞은 워크로드와는 다릅니다.

예를 들어 5천만 검색을 추가하려면:

```powershell
python .\run_experiment.py --data "C:\SOSD\data\uniform_sparse_200M_uint32" --out "C:\R8-results\sparse-02" --source "출처 기록" --counts 1000 1000000 10000000 50000000 --repeats 10
```

기존 결과 폴더를 덮어쓰지 않습니다. 중간에 실패했다면 새 결과 폴더로 재실행하세요.

## 4. 실행 순서와 측정 범위

1. **gen:** 원본 전체를 읽기 전용 매핑해 정렬을 검사합니다. 성공은 원본 행 균등 추출, 정답은 원본의 `std::lower_bound`로 구합니다. Sparse 부재는 범위 내부 균등 후보를 독립 정답 탐색으로 확인하고, Dense 부재는 범위 밖에서 생성합니다. 내부 부재 샘플링 실패 시 범위 밖을 사용합니다. 생성에는 512MB 제한을 걸지 않습니다.
2. **verify:** 생성된 정답과 R8 결과를 최대 요청 개수만큼 모두 비교합니다. 512MB 제한을 적용하지만, 이 실행의 시간은 성능 평균에 넣지 않습니다. 정답은 검증된 파일에서 작은 버퍼로 읽으며 원본 전체 배열을 함께 유지하지 않습니다.
3. **bench:** 매번 새 프로세스로 파일 열기·읽기·정렬 검사·할당·배열 초기화·구축을 측정합니다. 검색 파일은 최대 65,536건씩 읽고, 검색 반복문만 별도로 측정합니다. 쿼리 읽기·정답 읽기·checksum 계산은 검색 시간 밖입니다. checksum을 출력해 결과를 소비하고 반복 간 일치도 확인합니다.
4. **Job:** 자식을 정지 상태로 만든 후 Job에 연결하고 실행을 재개합니다. 준비 시작 전부터 process/job commit 제한이 적용됩니다. 종료 후 Job의 최대 commit을 읽습니다. 자식이 정상 종료한 경우 OS가 기록한 최대 working set도 출력합니다.

`total_ms = build_ms + hit_ms + miss_ms`입니다. `runner_wall_ms`는 프로세스 시작·종료, 쿼리 파일 읽기, 결과 처리도 포함합니다. 콘솔에 결과 수천만 개를 출력하는 시간은 측정하지 않습니다.

매 성능 실행 전 원본을 순차적으로 읽는 **사전 읽기 조건**입니다. cold 디스크 실험이 아닙니다. OS 캐시 정책 때문에 모든 페이지가 계속 RAM에 남는다고 보장하지 않습니다. 파일 SHA 계산과 검증도 파일 캐시를 데우므로 사전 읽기 없이 첫 실행을 cold라고 부르면 안 됩니다.

## 5. 결과 파일

| 파일 | 내용 |
|---|---|
| `config.json` | 데이터·실행 파일 SHA256, 출처, OS, 실행 설정 |
| `query_manifest.json` | 검색값 파일 SHA256과 seed |
| `verification.json` | 검증 건수, 불일치 수, 제한 실행 결과 |
| `samples.jsonl`, `samples.csv` | 반복별 원시 측정값 |
| `summary.csv` | Q별 평균·표본 표준편차·최대 메모리 |
| `status.json` | 전체 정상 완료 여부 |

`peak_job_commit_bytes`와 `peak_working_set_bytes`는 다른 지표입니다. Job은 commit을 제한하며 작업 집합에 512MB 하드 제한을 거는 것이 아닙니다. working set이 한도를 넘는지 별도로 검토하세요. 시스템 전체 파일 캐시 메모리와도 다릅니다.

## 6. 범위와 코드 안내

- `r8_search.cpp`: 목차 D·Low 구축, 첫 위치 반환, SOSD 순차 입력, 작은 데이터 self-test.
- `r8_bench.cpp`: 원본 기반 정답 생성·파일 검증·타이밍. 입력 파일은 little-endian uint32 SOSD 형식입니다.
- `job_runner.cpp`: Windows Job 제한 실행기.
- `run_experiment.py`: 반복 실험, 입력 출처·해시, 원시 결과와 통계 저장.
- `smoke_test.py`: 작은 합성 자료로 측정 도구의 전체 동작을 시험. 공식 데이터 성능 측정이 아닙니다.

이 버전은 Dense에도 **같은 R8 전체 구조**를 구축합니다. 연속 데이터용 산술 경로는 없습니다. 다른 보고서의 Dense 산술 검색 결과와 같은 알고리즘처럼 비교하면 안 됩니다. CRR은 포함하지 않으므로 이 도구만 실행해서 CRR 대비 우위를 주장할 수 없습니다. 매우 작은 Q는 타이머·환경 잡음의 비중이 커 평균과 표준편차를 함께 보세요.

## 7. 제한 실행기 자체 확인

```powershell
.\build\job_runner.exe 512000000 .\build\r8_bench.exe probe 67108864
.\build\job_runner.exe 512000000 .\build\r8_bench.exe probe 629145600
```

첫 명령은 할당 성공, 두 번째는 할당 거절과 0이 아닌 종료 코드가 예상됩니다. 이 시험은 성능 실험에 포함하지 않습니다.
