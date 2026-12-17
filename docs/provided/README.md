# 중간보고서 자료와 원본 코드

[과제 안내](assignment.pdf) · [RadixSpline 소스](../../compare/rs_team/) · [비교 결과](../../results/v5_midterm/) · [최종 보고서의 참고문헌](../../REPORT.md#참고문헌)

팀이 제공한 두 패키지를 풀어서 보관했다. 원본 알고리즘과 이 저장소의 측정용 코드를 구분한다.
각 문서에서 보고한 수치는 해당 문서의 실험 조건에서만 유효하다.

## 자료별로 확인한 내용

| 문서 | 관련 쪽 | 확인한 내용과 비교에 미치는 영향 |
|---|---|---|
| [과제 안내](assignment.pdf) | 2–4 | 정수 키의 위치를 찾고 빌드·적중·부재 시간을 합산한다. 속도, 자료구조 선택, 정당성 분석이 각 10점이다. 원문의 `512Mb`는 두 팀 실행기가 적용하는 512,000,000바이트로 해석했다. |
| [검색 성능 개선 팀 프로젝트 보고서 초안](draft.pdf) | 3–7, 9–13 | 청크 경계, 표본 스플라인, 예측 창 검증, 조회 수에 따른 모델 생성과 그룹 프리페치를 설명한다. 5장의 합성 데이터 실험은 7.1절에 한계가 명시돼 있다. 2억 키 비교에는 첨부 소스의 실제 상수와 동작을 적용했다. |
| [알고리즘 선정 및 예비 성능 비교](preliminary.pdf) | 1–3 | 이진 탐색, 보간과 갤로핑, radix로 후보 구간을 좁히는 방법을 비교한다. 2쪽의 모의 실험은 메모리 접근 수를 이해하는 자료다. 실제 파일 매핑과 페이지 폴트는 별도로 측정해야 한다. |
| [Adaptive Lazy-CRR](crr.pdf) | 1–3 | 상위 16비트, 중간 8비트, 하위 8비트로 나누며 4,096건 이하에는 경계 키를 쓰는 방안을 설명한다. 이 문서의 표본 기반 dense 처리와 [기존 CRR 재구현](../../compare/crr.hpp)의 전수 검사에는 차이가 있다. 문서의 Windows 성능을 v5 측정값과 나눠 배율을 계산하지 않았다. |
| [ARH80 통합 기술 설계서](arh80.pdf) | 1–5, 12–14 | 등차 접두부와 압축 접미부를 결합하고 한 리프에서 56개를 넘는 경우 Elias–Fano 표현으로 최대 80개를 다룬다. v5는 56바이트 한도를 넘긴 그룹을 원본에서 이진 탐색한다. ARH80은 설계 비교 자료로 사용했다. |

초안과 제공 코드에서 청크당 임계값은 512회, 표본 간격은 8개로 일치한다. 실험의 기준은
[제공된 헤더](../../compare/rs_team/src/spline.hpp)와 [원본 실행기](../../compare/rs_team/src/main.cpp)다.
초안과 중간보고서 원본 코드의 관계는 [비교 분석](../../results/v5_midterm/README.md)에 정리했다.

## 동봉된 R8 실험 기록

두 폴더의 `config.json`에 기록된 데이터 SHA-256은 이번 [2억 키 실험](../../results/v5_midterm/rs_team/meta.json)의 dense·sparse 파일과 각각 일치한다.
동봉 기록은 Windows 11에서 실행 전 파일을 순차로 읽고 적중 500건과 부재 500건을 처리한 2회의 평균이다.

| 입력 | 빌드(ms) | 적중(ms) | 부재(ms) | 총시간(ms) | 별도 검증 불일치 |
|---|---:|---:|---:|---:|---:|
| [dense](r8/results/dense-check/summary.csv) | 2,097.648 | 0.133 | 0.031 | 2,097.812 | [0건](r8/results/dense-check/verification.json) |
| [sparse](r8/results/sparse-check/summary.csv) | 2,455.675 | 0.075 | 0.109 | 2,455.859 | [0건](r8/results/sparse-check/verification.json) |

두 파일에서 빌드가 총시간의 약 99.99%를 차지한다. 질의가 적을 때 초기 구축 비용을 별도로 기록해야 하는 이유다.
기계와 운영체제가 달라 v5 대비 배율은 [동일한 Linux 환경에서 R8과 v5를 짝지어 측정한 기록](../../results/v5/r8/summary.md)을 사용한다.

## 파일 출처와 보존 범위

- `RadixSpline_SOSD_Source.zip`의 `RadixSpline_SOSD/` 아래 파일 8개를 [compare/rs_team/](../../compare/rs_team/)에 그대로 보존했다.
  [SOURCE_INFO.json](../../compare/rs_team/SOURCE_INFO.json)에 따르면 측정본에서 ARH80 선택 코드를 걷어 낸 실행기이며 핵심 헤더와 Job 러너는 측정본과 같다.
  명시된 실행 파일 해시는 과거 Windows 측정본의 값이다. 이번에 빌드한 실행 파일 해시는 각 측정 폴더의 `meta.json`에 있다.
- `SOSD_Provided_Documents.zip`의 PDF 다섯 개는 위 표에서 내려받을 수 있다. 파일명을 짧게 바꾸고 과제 안내와 초안에서는 문서 메타데이터를 지웠다. 초안 첫 쪽의 작성자 계정 표시도 제거했다. 나머지 세 PDF는 원본과 바이트 단위로 같다.
- 내부 `R8_SOSD.zip`의 소스·스크립트·README 7개는 [기존 R8 원본](../../compare/r8_team/)과 모두 일치했다.
  함께 온 [생성기](r8/gen_uniform.py), [도구 검증 기록](r8/tool_validation.json), [실험 기록](r8/results/)을 추가했다.
  도구 검증은 소형 합성 입력을 대상으로 한다. 동봉된 두 결과 폴더의 `config.json`은 각 2억 행, 질의 1천 건, 2회 실행을 기록한다.
  컴파일 산출물과 바이너리 질의 파일은 제외했으며 동봉 실행 파일은 실행하지 않았다.
- [생성기의 업스트림](https://github.com/learnedsystems/SOSD/blob/f52f4cba01dfcd37f1574551fccef00198863b88/gen_uniform.py)과 동봉 파일의 Git blob이 `8f65c8c7fdcdc0739857ac678e6c29b8c1126d0f`로 같다. [해당 프로젝트의 라이선스](r8/LICENSE.SOSD)를 함께 보관한다.

## 무결성 확인

| 사용자 제공 파일 | SHA-256 |
|---|---|
| `RadixSpline_SOSD_Source.zip` | `77d89cc6a3d791ee395433280a7078ac74e49fc555137620b84b74c23896b4f1` |
| `SOSD_Provided_Documents.zip` | `84cb6a6fcb8bdd0b93bd028006d336be543120d3c3f029c6646edb5666370b26` |

[original.sha256](original.sha256)은 문서 패키지를 처음 풀었을 때의 파일명과 해시다.
저장소에 게시한 파일은 루트에서 다음 명령으로 확인할 수 있다.

```sh
(cd compare/rs_team && sha256sum -c SHA256SUMS.txt)
(cd docs/provided && sha256sum -c published.sha256)
```
