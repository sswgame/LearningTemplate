---
name: linux-verify
description: "이 저장소의 Linux 검증 절차: WSL 클론 빌드, Xvfb 에서 시나리오 체인(Vulkan dzn · GL d3d12, --gpu software 는 lavapipe · llvmpipe), .linux 골든 기록과 비교, Linux Release 단위 · 서버 Debug 단위 테스트. Linux · WSL · Xvfb · lavapipe · llvmpipe · .linux 골든 · Linux 시나리오 · X11 코드를 다룰 때, 또는 사용자가 Linux 검증을 요청할 때 쓴다."
---

# linux-verify

입구는 `py -3 -m Scripts linux-verify <명령>` 하나다(`Scripts/verify/linux_verify.py`). Windows 에서 부르면 WSL 에서 다시 뜬다. 임시 스크립트를 새로 만들지 말고 여기에 더한다.

## 순서

Linux 검증은 사용자가 요청할 때만 돌린다. 통과 기준은 빌드가 되고 크래시가 없는 것이다(사용자 결정 2026-12-30). 단언 · 새니타이저 보고 · 멈춤은 크래시로 본다. 그 밖의 시나리오 판정 실패와 골든 차이는 고치지 않고 보고에만 적는다. 아래는 요청받았을 때의 차례다.

1. 처음 한 번: `setup`(Xvfb · 글꼴을 sudo 없이 `~/lt-deps` 에 푼다). 클론과 `build/Linux-Debug`(컴파일러 캐시) · `build/Linux-Server` 구성은 아래 "클론 환경" 을 따른다.
2. `all`: 부른 작업 폴더의 지금 판으로 Release 빌드 → (Release 단위 ‖ 서버 Debug 빌드 → 기동 → 단위 — 시간을 판정하지 않는 CPU 일끼리 겹친다) → 모든 체인(Release · Vulkan, 4 개씩 동시 — 체인은 혼자 돈다). 끝 줄 `LINUX_OK=<sha>`(커밋하지 않은 변경이 있으면 `LINUX_UNCOMMITTED_OK=<sha>+modified.<해시>` — 그 커밋의 통과가 아니며 push 판정에 쓰지 않는다). 앞이 지면 긴 체인을 돌리지 않는다. 체인 · 골든의 정본은 Release 하나이고 Debug 클라이언트는 짓지 않는다 — Debug 단언은 `sanitize`(Debug)가 본다(Windows 묶음 검증은 Debug 를 짓기만 한다).
3. 영향 범위만: `build` → `chain <이름…>`(또는 `stages`). 커밋하지 않은 수정도 그대로 지어 볼 수 있다. `chain` · `stages` · `bisect` 는 Release 를 지은 판(`build/Linux-Release/built-tree.txt`)이 부른 작업 폴더의 지금 판과 다르면 돌리지 않고 멈춘다 — 고치거나 커밋한 뒤에는 `build` 를 다시 돌린다(증분).
4. 새니타이저: Linux 를 돌릴 때마다 `sanitize`(ASan + UBSan, `Linux-Debug-ASan`) 한 번 — `preflight.sh` 에는 새니타이저가 없어 `all` 뒤에 손으로 돌린다(지면 `SANITIZE_FAILED`). `sanitize thread`(TSan — `x64-linux-tsan` 트리플릿을 따로 깐다)는 손으로 돌린다: 검증할 변경이 스레드 · 잠금 · 원자 값 · 작업 큐 · 스레드 사이에 넘기는 수명(렌더 · 오디오 · 네트 스레드, `TaskSubsystem`, `mutex`)을 고쳤으면 한 번. 끝 줄 `SANITIZE_OK=<종류>`. 누수는 기준선을 만들기 전까지 끈다(`detect_leaks=0`).
5. 퍼징: `sanitize`(address) 끝에 퍼저 타깃(`Test/Integration/Fuzz`, 프리셋 `Linux-Fuzz`)을 타깃마다 30 초 돌린다 — 크래시 · 새니타이저 보고, 또는 시작 줄 `Loaded N modules` 가 2 미만(커버리지가 실행 파일에만 닿는 심볼 숨김 결함)이면 `SANITIZE_FAILED=fuzz`. 오래 돌릴 때는 `fuzz [이름…] --minutes N`(끝 줄 `FUZZ_OK`). 찾은 크래시 입력은 그 테스트 옆 `Snapshots/` 에 넣고 단위 테스트 케이스로 남긴다(위치는 docs/agents/FolderLayout.md 3 절).
6. 골든을 새로 뜰 때(판정은 `scenario-debug` 5 절): `chain --record <이름…>` → `goldens`(메인 작업 폴더로 복사, 한 색 사진 경고) → 표본을 눈으로 본다 → 커밋 → `build`(판이 바뀌었다) → `--record` 없이 다시 `chain`.

## 서버 장비(Linux ARM64 · GPU 없음)

`python3 Scripts linux-verify server` 를 그 장비의 체크아웃에서 돌린다(설치 → 서버 빌드 → 단위 → 기동, 끝 줄 `SERVER_OK=<sha>`). WSL 클론 · Xvfb 를 쓰지 않는다. x64 에서 구운 팩으로 배포본을 짓는 법과 x64 기록 리플레이 대조, 요구 판 · 꾸러미는 docs/agents/Platform.md.

## 지킬 것

- 시나리오 드라이버는 기본이 WSL GPU 다(Vulkan 은 dzn, GL 은 d3d12, 처음 한 번 `setup-dzn`). 소프트웨어(lavapipe · llvmpipe)는 명령 앞에 `--gpu software`. `.linux` 골든은 dzn 으로 뜬다.
- dzn 은 `vkCreateDevice` 에 `descriptorIndexing` 묶음 비트가 있어야 bindless 셰이더를 받는다(없으면 크기 없는 텍스처 배열 PSO 컴파일에서 죽는다). 드라이버 진단(`DZN_DEBUG=nir`)은 백엔드 자식 프로세스의 콘솔로 나와 체인 실행에서는 버려진다 — `Bin/App -EnableEditor -vk -scenario=…` 를 직접 띄워 본다.
- **Linux 검증은 Windows 빌드 · 검증(preflight)과 겹쳐 돌리지 않는다**(사용자 결정 2027-01-02). 같은 PC 의 CPU · 메모리 · 디스크를 나눠 써 둘 다 느려지고 시한이 진다. Windows 쪽이 도는 동안에는 코드 읽기 · 고치기만 하고 WSL 실행은 끝난 뒤에 띄운다.
- 이 명령은 클론당 하나만 돌린다(체인 병렬은 명령 안에서 한다).
- 같은 기계에서 다른 빌드가 돌면 명령 앞에 `--jobs N` 으로 빌드가 쓸 코어 수를 줄인다(기본은 WSL 의 코어 수, vcpkg 포트 · Release · 새니타이저가 N, 단위 실행과 겹치는 서버 빌드가 그 절반).
- `sanitize` 는 클론을 새 판으로 옮기지만 Release 는 짓지 않는다. 그 뒤의 `chain` 은 위 검사에 걸려 멈추니 `build` 를 먼저 돌린다.
- `build` · `all` · `sanitize` · `fuzz` 는 클론을 부른 작업 폴더와 같게 맞춘다(git 이 보는 파일만 — 추적 파일과 무시되지 않은 새 파일. rsync 로 옮기고 없는 것은 지운다. 빌드 · Tools 같은 무시 대상은 남는다). 클론에서 고친 것은 사라지니 작업 폴더에서 고친다. 기록한 골든은 다음 `build` 전에 `goldens` 로 옮긴다. 옮기지 않은 기록은 클론의 `build/ReplacedGoldens/<시각>/` 에 떠 두고 그 자리를 한 줄로 알린다.
- 옮기는 동안에는 작업 폴더를 고치지 않는다. 끝에 클론의 판을 다시 읽어 다르면 다른 파일 이름을 찍고 멈춘다.
- 멈출 때는 `stop` 을 쓴다. 게임 프로세스는 이름이 `GameThread` 로 바뀌어 `App` 으로 찾으면 놓치고, Xvfb 도 남는다.
- 긴 체인은 백그라운드로 돌리고 알림을 기다린다. 결과를 짐작해 말하지 않는다.
- 로그: `~/LT-linux/build/Linux-Release/Testing/Logs/Scenario.<이름>.vk.log`. 판정 경고 밖의 Error · Warning 분류는 로그를 직접 읽는다.
- X11 헤더 주의: `Core/Base/X11Headers.h` 는 `None` · `True` · `False` · `Success` 매크로를 지운다. Windows 빌드는 이 코드를 컴파일하지 않으니 X11 을 고치면 `build` 로 확인한다.

## 클론 환경 (WSL `~/LT-linux`)

클론 · vcpkg 다시 깔기(`-DSW_VCPKG_FORCE_INSTALL=ON`) · Xvfb(`2560x1440x24`, 창 관리자 없음) · 드라이버 환경 · 글꼴 · 콘텐츠 복사 · 전용 서버 Debug 구성(`build/Linux-Server`)은 `Scripts/verify/linux_verify.py` 가 맡는다(`setup` · `build` · `all`. 자리 · 배포판 상수는 `linux_verify.py` 머리). 그 값을 여기 다시 적지 않는다. 손으로 하는 것만 남긴다.

- 창 관리자가 없어 `dev/engine/automation/engine/window_present` 의 최소화 단계는 건너뛴다. 골든은 `<시나리오>.<이름>.<백엔드>.linux.ppm`.
- Wayland(`SW_ENABLE_WAYLAND`, 기본 빌드에 없음): `~/lt-deps/root` 에 sudo 없이 푼 `libxkbcommon-dev` · `wayland-protocols`(.pc 의 prefix 를 그 폴더로)를 `PKG_CONFIG_PATH` 로 주고 `cmake --preset Linux-Debug -B build/Linux-Wayland -DSW_ENABLE_WAYLAND=ON`. 실행은 `SW_WINDOW_BACKEND=wayland`.

단계가 지면 `ponytail` 의 결함 차례(시나리오는 `scenario-debug`)로 넘어간다. 진 체인만 다시는 `rerun <체인>`.
