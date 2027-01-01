# 재현 자료 실행

조사 시점의 **macOS arm64, CMake debug 프리셋, Ninja**에 맞춘 실험이다. 테스트가 통과하는지 판정하는 용도가 아니다. 종료 코드 0은 관찰이 끝났다는 뜻이다. 결과값은 각 조사 문서의 조건 및 대조군과 비교한다. 일부 실험은 잘못된 결과를 확인했을 때 종료 코드 0을 돌려준다.

[실험별 출력 발췌](observations.md)에서 같은 이름의 절을 찾으면 실행 결과와 관련 항목을 대조할 수 있다.

## C++ 관찰 코드

검토 기준 커밋 제품 소스가 검토 기준 커밋 `42fcd7d5`와 일치할 때 저장소 루트에서 실행한다. 먼저 해당 버전의 앱·테스트 오브젝트가 필요하다. 이미 빌드한 경우 첫 줄은 생략할 수 있다.

```sh
cmake --build cmake-build-debug -j 6
review=docs/reviews/2027-01-01-project-wide/probes
python3 "$review/run.py" --list
python3 "$review/run.py" profiles profile_export records history lamp
python3 "$review/run.py" workload scale kombo recommendations
python3 "$review/run.py" arch_storage arch_journal arch_totals
```

- [run.py](run.py)는 컴파일 명령과 Ninja의 링크 명령을 읽어 재현 코드를 독립 임시 경로에 빌드한다. 기본적으로 기존 앱 오브젝트를 사용하고 앱의 진입점 이름을 바꿔 재현 함수만 시작한다. AV 전용 대역을 쓰는 경우에는 해당 테스트의 진입점을 교체한다. 빌드 후 복사·설치 작업은 실행하지 않는다.
- 프로그램마다 작업 디렉터리와 임시 홈을 분리한다. 합성 SQLite, 입력 이벤트, 작은 미디어와 테스트 대역을 사용한다. 운영 데이터나 계정 없이 실행한다. 실제 장면 전체·모바일 기기·외부 서비스에서만 확인할 수 있는 부분은 개별 보고서에 구분했다.
- 전체 C++ 관찰은 `python3 "$review/run.py" --all`로 순차 실행한다. `av_video`는 [기존 무음 테스트 영상 생성기](../../../../tests/skin_movie_clock_tests.py#L8)와 FFmpeg가 필요하다. 스킨 관찰에는 저장소의 글꼴·테스트 자료 경로를 넘긴다.
- 수치는 기기·빌드 옵션과 다른 작업의 부하에 따라 달라진다. SQL 문장·실행 명령 수, 처리한 바이트 수, 순서와 출력값을 우선 비교한다. 경과 시간은 관찰한 환경의 참고값이다.

### 개별 조건

- `--all`에는 [start_capacity.cpp](start_capacity.cpp)와 [start_export.cpp](start_export.cpp)도 들어 있다. 각각 임시 공간 1GiB와 512MiB 이상을 확인한 뒤 실행한다. 전자는 SQLite가 약 513MiB를 할당하고 후자는 연습 설정 파일을 7,229개까지 생성한다. 전체 실행에는 컴파일·링크 공간도 더 필요하다. 용량이 부족하면 목록에서 필요한 이름만 골라 실행한다.
- [fmt_source.cpp](fmt_source.cpp)는 기준 버전 [ChartViewerScene.cpp](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L317)의 범위를 추출한다. [life_scenes.cpp](life_scenes.cpp)는 [장면 대역 생성기](../../../../tests/scene_language_lifecycle_extract.py)를 거쳐 별도 링크한다. [pb_watch.cpp](pb_watch.cpp)와 [pb_modes.cpp](pb_modes.cpp)는 기존 테스트 빌드가 만든 `gameplay_terminal_scene_fixture.cpp`를 사용한다. 제품이나 테스트 파일이 바뀌면 추출 구간을 먼저 확인한다.
- [native_readme.cpp](native_readme.cpp)는 플랫폼 번역 함수를 대체한 별도 빌드를 사용한다. `res_render`는 셰이더를, `res_analysis`와 `res_records`는 글꼴을 임시 경로에 연결한다. `av_preview`와 `av_video`는 전용 테스트 타깃의 링크 구성을 사용한다.
- [ir_screen.cpp](ir_screen.cpp)는 [업로드 장면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L588)의 두 함수를 임시 코드로 추출해 목록과 버튼 상태를 확인한다. 인증·통신 또는 실제 업로드 작업을 시작하지 않는다. [legacy_resume.cpp](legacy_resume.cpp)는 합성 DB를 이관하는 자식 프로세스를 중간에 종료한 뒤 재시작한다. 두 이관 실험은 기존 픽스처의 `assert` 안에서 DB 작업을 수행하므로 실험 파일을 컴파일할 때 `-UNDEBUG`를 지정한다.
- 전체 목록은 [검토 색인](../INDEX.md)에 연결된 문서에서 확인한다. [CSV](../findings.csv)의 실험 열은 각 항목 본문에 직접 연결한 자료만 담았다. 여러 항목이 같은 프로그램의 다른 출력을 쓰기도 한다.

## Python·Java·Objective-C++ 실험

저장소 루트의 Bash 또는 Zsh에서 Python 실험을 개별 실행하거나 다음처럼 묶어 실행한다. `run.py`는 위의 C++ 실행기라 여기에서 제외한다.

```sh
review=docs/reviews/2027-01-01-project-wide/probes
for script in "$review"/lang_*.py "$review"/native_*.py "$review"/tool_*.py
do
  python3 -B "$script" || break
done
```

[네이티브 검토의 실행 절차](../native.md)는 OpenJDK로 [합성 폴더 이동](native_storage.java)을, Apple Clang으로 [블록 캡처](native_blocks.mm)를 검사하는 명령을 포함한다. [언어 검토](../localization.md)는 문자열과 숫자 입력의 대조 조건을 설명한다. [배포 도구 검토](../tooling.md)는 예시 파일과 스크립트 일부만 사용한다. 실제 환경 파일을 읽거나 배포 도구로 업로드할 필요가 없다.
