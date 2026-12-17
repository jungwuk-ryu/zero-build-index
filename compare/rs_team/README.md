# SOSD 2단계 RadixSpline 소스 패키지

자료구조실습 프로젝트 비교 보고서에서 A 또는 RadixSpline으로 측정한 구현입니다.
Windows 10/11 x64와 Visual Studio 2022 이상에서 C++20으로 빌드합니다.
Visual Studio Installer에서 **C++를 사용한 데스크톱 개발**을 설치하세요.

## 빌드

ZIP을 폴더로 압축 해제한 뒤 그 폴더에서 PowerShell을 엽니다.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

build/radixspline.exe와 build/job_runner.exe가 생성됩니다.
소스와 빌드 스크립트를 포함하며 SOSD 대형 입력 데이터는 별도로 준비해야 합니다.

## 정수 키 입력 검색

다음 명령에서 파일 경로를 실제 데이터 파일 경로로 바꾸세요.

```powershell
.\build\job_runner.exe .\build\radixspline.exe --data "C:\data\uniform_sparse_200M_uint32" --backend spline --interactive
```

실행 후 공백 또는 줄바꿈으로 구분한 정수 키를 입력합니다.
키마다 원본 데이터에서 처음 나타나는 **0 기반 위치**를 한 줄씩 출력합니다.
없는 키 및 uint32 범위 밖 정수는 **-1**을 출력합니다.
PowerShell에서 **Ctrl+Z, Enter**로 입력을 종료합니다.
1 기반 위치가 필요하면 --one-based를 추가합니다.
데이터는 오름차순으로 정렬되어 있어야 하며 중복을 허용합니다.

## 일괄 측정

```powershell
.\build\job_runner.exe .\build\radixspline.exe --data "C:\data\uniform_sparse_200M_uint32" --backend spline --hit "C:\data\queries.hit" --miss "C:\data\queries.miss" --queries 10000000
```

--queries는 존재·부재 검색을 합친 총 Q이며 짝수로 지정합니다.
각 파일 앞부분에서 Q/2개씩 사용하므로 파일마다 그 이상의 쿼리가 필요합니다.
build_ms에는 데이터 파일 열기, 정렬성 검사, 인덱스 준비와 쿼리별 구축 계획이 들어갑니다.
주 점수 total_ms는 build_ms + hit_ms + miss_ms입니다.
query_io_ms는 쿼리 파일 읽기 비용이고 runner_wall_ms는 프로세스 실행 전체 시간입니다.
조회 결과는 체크섬으로 소비합니다. 일괄 측정은 모든 위치를 화면에 출력하는 모드와 다릅니다.
--miss-first를 추가하면 부재 쿼리를 먼저 처리합니다.

독립 정답 파일이 있으면 --verify를 추가합니다.
쿼리 파일 뒤에 .answers를 붙인 파일명으로 준비합니다.
mismatches가 0인지 확인한 검증 실행과 시간 측정용 실행을 별도로 수행하세요.

## 파일 형식

모든 숫자는 little-endian 이진 값입니다.

| 파일 | 내용 |
| --- | --- |
| 데이터 | uint64 행 수 N + 정렬된 uint32 키 N개 |
| 존재·부재 쿼리 | uint64 쿼리 수 Qc + uint32 키 Qc개 |
| 쿼리 정답(.answers) | uint64 쿼리 수 Qc + int64 첫 위치 또는 -1 Qc개 |

200M 데이터 파일 하나의 크기는 800,000,008바이트입니다.
텍스트 파일을 위 --data, --hit, --miss 옵션에 직접 넣으면 형식 오류가 납니다.

## 코드 구성과 검색 방식

- src/spline.hpp에 SplineIndex가 있습니다. 65,536행씩 분할하고, 간격 8로 키를 샘플링하여 청크별 spline 모델과 radix 디렉터리를 구축합니다.
- 기본 spline은 16개의 쿼리 단계를 단일 스레드에서 번갈아 진행합니다. 예측 창은 ±24이며 값·경계를 검사하고 필요하면 갤로핑과 lower_bound로 보정합니다.
- 알려진 Q와 묶음별 청크 조회 빈도로 모델 구축을 조절합니다. 임계값은 512입니다. 이 계획 시간도 빌드에 포함합니다.
- --backend spline_scalar는 단건 처리, --backend spline_lazy는 조회 중 지연 구축을 사용합니다.
- --interactive는 총 Q를 알 수 없어 지연 구축·단건 검색 경로를 사용합니다. 보고서의 대량 Q 점수는 --hit/--miss 일괄 실행에서 측정한 값입니다.
- src/platform.hpp는 읽기 전용 파일 매핑과 메모리 풀 및 정확 탐색 함수입니다.
- src/main.cpp는 정수 입력과 일괄 측정 실행기입니다.
- src/job_runner.cpp는 Windows Job 메모리 제한 실행기입니다.

## 메모리 제한

job_runner는 프로세스를 정지 상태로 만든 뒤 Job에 배정하고 실행합니다.
프로세스와 Job의 커밋 상한은 각각 **512,000,000바이트**이며,
작업 프로세스 하나만 허용하고 논리 CPU 2에 고정합니다.
고정 CPU가 존재하도록 논리 프로세서가 3개 이상인 실행 환경이 필요합니다.
검색과 구축은 단일 스레드입니다.

이 구현은 원본 전체를 읽기 전용 파일 매핑으로 참조합니다.
Job 커밋 상한과 파일 매핑 페이지를 포함하는 작업 집합은 집계 범위가 다릅니다.
200M 실험에서 최대 작업 집합은 약 830 MB였습니다.
프로그램 JSON의 peak_working_set_bytes와 Job 실행기 stderr의 peak_job_commit_bytes를 함께 확인하세요.

## 측정본과의 관계

spline.hpp, platform.hpp, job_runner.cpp는 비교 실험에 보존한 baseline-src의 파일과 바이트 단위로 동일합니다.
main.cpp는 해당 측정본에서 RadixSpline의 세 백엔드만 남긴 실행기입니다.
입력 계약, RadixSpline 생성 옵션과 측정 루프는 같은 방식으로 유지했습니다.
재컴파일한 실행 파일은 새 바이너리이므로 기존 성능 실험의 실행 파일 해시와 구분해야 합니다.
SOURCE_INFO.json과 SHA256SUMS.txt에서 출처 및 파일 해시를 확인할 수 있습니다.
