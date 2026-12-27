---
name: scenario-debug
description: "자동화 시나리오 · 크래시 결함 추적: 시나리오의 단독 · 체인 재현, 앞 단계 이분 탐색, 사진 · 임시 로그, 거짓 통과 · 골든 판정, RenderDoc 캡처(.rdc) 읽기, 크래시 덤프(.dmp)를 mcp-windbg 로 읽기. 시나리오 · 체인 단계가 지거나 흔들릴 때, <WaitUntil> gave up · did not settle 같은 판정 경고를 볼 때, App 이 죽어 덤프가 남았을 때 쓴다."
---

# scenario-debug

증거 전에 원인을 말하지 않는다. 가설은 재현 → 값 또는 사진으로 확인한 뒤에 사용자에게 말한다. 모든 결함에 드는 차례(재현 → 좁히기 → 근본 원인 → 회귀 테스트, `git bisect` 는 요청 때만)는 `ponytail` 의 "결함 고치기" 다. 아래 앞 단계 이분 탐색은 커밋이 아니라 시나리오 단계를 나누는 것이라 그냥 돌린다.

## 1. 모양 가르기

같은 시나리오를 단독과 체인으로 돌려 가른다.

```
# Windows Debug (빠르다, 먼저 시도). 백엔드는 하나로. 로그는 dbg.<백엔드>.log
# 폴더 없이 이름만 준 출력 인자는 Bin/Logs 에 남는다(폴더가 든 경로는 실행 폴더 기준)
build/Ninja-Debug/Bin/App.exe -EnableEditor -scenario=<경로,경로> -scenario-keep-going -unattended -scenario-backends=dx12 -log-file=dbg.log
# Linux
py -3 -m Scripts linux-verify stages 이름 앞단계,이름
```

- 에디터 자체 테스트는 케이스 하나만: `-scenario=dev/editor/automation/engine/editor/self_tests.scenario.xml -test-filter=hierarchy.tagFilter` (시나리오 사본을 만들지 않는다. 거르개 문법은 `App --test` 와 같다).
- 옛 바이너리로 재현하지 않는다: `App.exe` 를 직접 띄울 때는 고친 뒤 증분 빌드를 먼저 한다. `scenario-bisect` · `watch-scenarios` 는 돌리기 전에 프리셋을 스스로 증분 빌드하고, Linux 의 `chain` · `stages` · `bisect` 는 지은 커밋이 HEAD 와 다르면 멈춘다(`build` 를 먼저).
- 체인을 처음부터 다시 돌리지 않는다: 진 단계와 의심 앞 단계만 `-scenario=` 에 넘긴다. 첫 걸음은 `py -3 -m Scripts scenario-bisect <체인> --rerun-failed`(Linux `rerun <체인>`) — 마지막 체인 보고(통과가 아니거나 보고가 없는 단계)를 읽어 진 단계를 그 백엔드로 혼자 돌리고, 통과하면 보고 뒤에 코드가 바뀌지 않았을 때만 "체인에서만 진다" 로 앞 단계를 붙여 다시 돌린 뒤 이분 탐색으로 넘어간다. 한 단계부터 끝까지만은 `--from-stage <단계>`, 진행(`<AdvanceSimulation>`) 목록(조건 대기로 바꿀 후보 · 사진 앞 진행 시간 · 모두 그리는 `render="true"`)은 `--advances`. 고친 뒤 다시 도는 묶음 검증의 gpu-release 도 그 체인의 진 단계 · 돌지 못한 단계와 그 뒤 바뀐 것이 닿는 단계만 돈다(`preflight` 끝 문단). 그 실행은 앞 단계를 붙이지 않으므로 "체인에서만 진다" 로 갈린 단계는 앞 단계를 붙인 재현이 통과한 뒤에 묶음 검증으로 넘긴다.
- `-scenario-keep-going` 을 빼지 않는다. 앞 단계가 건너뜀 · 실패하면 뒤 단계가 돌지 않아 통과로 착각한다.
- 게임 시나리오는 그 시나리오 `<Launch>` 값을 인자로 함께 넘긴다.
- 단독으로만 지면: 앞 단계의 상태에 가려진 진짜 결함이나 타이밍이다. 단독 실행이 정답에 가깝다.
- 체인에서만 지면: 앞 단계가 남긴 상태다 → 2 번.
- 한 OS 에서만 지면: 다른 OS 에서 같은 묶음을 돌린다. Windows 에서 재현되면 Windows 에서 고친다(10 배 빠르다).

## 2. 앞 단계 찾기

Windows: `py -3 -m Scripts scenario-bisect <체인> <단계> [--preset Ninja-Debug] [--backend dx12] [--show]`, Linux: `py -3 -m Scripts linux-verify bisect <단계> [체인]` — 같은 함수로 앞 단계들을 이분 탐색한다(단계 목록 · 인자는 ctest 명령에서 가져오므로 게임 체인도 된다, 그 백엔드의 체인 로그가 있어야 한다). 단독 쌍으로 지지 않으면 뒤 단계와 함께 만드는 상태다. 그때는 묶음을 직접 좁힌 뒤, 범인 시나리오의 구간을 빼 가며 돌린다.

자주 나온 상태: 눌린 채 끝난 입력(단계 초기화 `EditorAutomationScenarioReset`), 그리지 않는 위젯의 마지막 값(ImGuizmo), 숨긴 창(무인 실행의 `showWindow( false )` — 최소화가 아니다), 포커스.

## 3. 값과 사진

- **사진:** 임시 사본 시나리오에 `<CaptureEditorUI file="dbg/a.png"/>` 를 넣어 돌린다(`Bin/Automation/<시나리오>/<pid>/dbg/`). 이름과 `Scratch` 경로를 바꾼 사본을 쓰고 끝나면 지운다. 가장 최근 pid 폴더를 본다(`ls -td`).
- **값:** 임시 `SW_LOG_WARNING_ID( "DBG.X", … )` 를 넣고 증분 빌드(`cmake --build --preset Ninja-Debug --target App`)로 돌린다. 프레임 번호 · `GetActiveID` · 눌림 상태를 함께 찍는다. 끝나면 되돌린다 — 커밋 전에 `git diff` 에 `DBG` 가 없어야 한다. 편집기 코드는 `ImGui::IsKeyDown` 이 금지라 `GetKeyData( … )->Down` · `GetIO().MouseDown[]` 을 쓴다.
- 임시 파일은 스크래치패드에 둔다.
- **검증 층 · 교착:** 게임 결함은 Release 에서 `-rhi-validation`(그래픽 API 검증 층, `=0` 은 끔)· `-rhi-dred`(DX12 장치 소실의 명령 진행 · 폴트 주소, Release 기본 켬)· `-rhi-breadcrumbs`(패스마다 GPU 표지 — 소실 뒤 마지막 패스 이름, Release 기본 켬)과 `-deadlock-detection`(교착 탐지)을 붙여 본다 — 따로 빌드하지 않는다. 단독 재현 명령줄에 그대로 붙인다(`<Launch>` 는 전역 변수만 받는다).

## 4. 고치기

시나리오의 시한을 늘리거나 고정 대기를 넣지 않는다(구조로 푸는 원칙은 CLAUDE.md 1).

- 입력 대상 대기는 단계가 맡는다(`waitUntilTextTarget` 등). 시나리오에 `<Wait>` 를 더하지 않는다.
- 레이블이 복합 위젯의 엉뚱한 항목에 찍히면 위젯 함수의 `pMark` 인자로 옮긴다.
- 고친 결함이 다시 나오지 않게 시나리오 단계나 단위 테스트를 남긴다. 음성 대조로 그 테스트가 진짜 잡는지 본다.

## 5. 거짓 통과 살피기

통과만 보지 않는다.

- 입력 뒤에 효과를 보는 `Expect` 가 있는가. 없으면 글자를 잃거나 엉뚱한 곳을 눌러도 통과한다.
- 끄고 켠 두 장이 실제로 다른가(`dev/game/automation/rendering/deferred_transparent` 처럼). 값을 바꿔도 그림이 같은 시나리오는 아무것도 보지 않는다.
- 기록 실행(`-scenario-update-golden` · Linux `chain --record`)은 그림이 틀려도 통과한다. 새 골든은 `-scenario-record-missing-golden` 으로 혼자 뜨고 그림을 본 뒤 커밋해 기록 없이 다시 돌린다([Test/Integration/Scenario/README](../../../Test/Integration/Scenario/README.md) "이미지 골든").
- `MissingBaseline` 은 없던 골든 · 스냅숏을 처음 쓴 것이다. 그림 · 글을 보고 맞으면 커밋한다. 진 것을 `-scenario-update-golden` · `--update-snapshots` 로 다시 뜨지 않는다(진 기준 파일까지 덮어 회귀를 가린다).
- 골든이 지면 판정 전에 `py -3 -m Scripts golden-review` 로 옛 골든 · 찍은 그림 · 차이를 나란히 본다(영역 골든은 그 영역만 잘라 견준다. 다시 뜬 뒤에는 옮겨 둔 옛 골든과 `--old <폴더>`). 비교 그림용 임시 스크립트는 만들지 않는다.
- 의도한 렌더 변경으로 여러 골든이 지면 `py -3 -m Scripts regen-goldens <체인> [--backend X]` 를 쓴다. 허용치를 넘은 골든의 `.ppm` 만 지우고 다시 떠서(`.golden.json` 은 둔다) 지지 않은 골든은 그대로다. 뜬 그림은 보고 커밋한다. 손 정규식 스크립트를 새로 만들지 않는다.
- `changed` 단계에서 진 시나리오는 표의 `전제` · `백엔드 <이름>` 묶음부터 본다(`preflight` 2 단계). 그 실행의 로그 · 보고는 `build/Ninja-Release/Bin/Automation/Changed/scenario/<시나리오>/`.
- 로그의 Error · Warning 을 선언한 것과 대조한다.
- 골든 판정의 정본은 이 절이다(preflight 의 `MissingBaseline` 처리도 여기를 따른다). 사람이 눈으로 볼 옛 · 새 · 차이 그림은 스크래치패드에 만든 뒤 `claude-artifacts`(guide 먼저)로 비공개 페이지를 올려 링크만 답에 적는다. 로그 · 비밀 · 계정이 든 것은 올리지 않고, 공개 전환은 사용자가 한다(CLAUDE.md 원칙 3 외부 공개).

## 6. 크래시 덤프(mcp-windbg)

진 줄에 `덤프 <경로>.dmp`(preflight 실패 요약의 `VerifyFailure.dump`, 크래시 처리기가 로그 폴더에 쓴다)가 있으면 스택 글만 읽지 말고 덤프를 연다.

1. MCP `mcp-windbg`(지연 도구면 ToolSearch 로 불러온다): `list_dumps` → `open_cdb_dump`.
2. `run_cdb_command` 로 읽기 명령만 쓴다: `!analyze -v` → `.ecxr` → `kb` · `~*k`(모든 스레드) · `lm`(모듈 판) · `!locks`. 외부 실행 · 확장 읽기 · 파일 쓰기(`.shell` · `.load*` · `.dump`)는 훅 `no-debugger-escape` 가 막는다.
3. 스택의 심볼은 CodeGraph 로 원문 · 호출처를 읽고, 끝나면 `close_cdb_session`.

도구는 메인 세션 · `implementer` · `survey`(`surveyor`)에 있다. `scout` · `mechanical` 에는 없다. Linux · Android 는 덤프가 없다. 로그 폴더의 크래시 문맥 · 보고 글(`CrashHandler::writeContextFile` · `writeReport`)과 그 안의 심볼 열쇠(`SymbolKey`)로 본다.

## 7. GPU 캡처 읽기(RenderDoc)

그림이 틀렸는데 어느 패스 · 드로우인지 모를 때 한 프레임을 RenderDoc 으로 떠서 글로 읽는다. 서드파티 RenderDoc MCP 는 등록하지 않는다.

1. 받기: `py -3 -m Scripts setup --install` 이 메인 작업 폴더 `Tools/RenderDoc` 에 판을 고정해 받는다(Windows. Linux 는 배포판 꾸러미).
2. 뜨기: 단독 재현 명령줄에 `-renderdoc` 를 붙이고, 볼 프레임 앞 단계에 `<DevCommand line="renderdoc.capture"/>` 를 넣는다(에디터는 뷰포트 명령 `viewport.renderDocCapture`). 캡처는 다음 Present 에 걸려 `<빌드>/Bin/RenderDoc/capture_frame<N>.rdc` 로 떨어진다. 무인 실행(`-unattended`)은 화면에 내보내지 않아(`AutomationSessionSubsystem::applyPresentPolicy` 의 간격 0) 캡처가 뜨지 않는다. `-unattended` 를 빼거나 `SW_SHOW_WINDOWS=1` 을 주거나 `watch-scenarios` 로 돌린다.
3. 읽기: `py -3 -m Scripts render-doc-inspect [캡처] [--events] [--vertices] [--png <파일>]`. 캡처를 주지 않으면 메인 작업 폴더 `build/*/Bin/RenderDoc` 의 가장 최근 캡처를 읽는다(`--preset` 으로 좁힌다). 패스(마커) 트리와 마커마다 드로우 수, API · 이벤트 · 드로우 수, 마지막 드로우를 찍는다. `--events` 는 모든 액션을, `--vertices` 는 마커마다 정점 셰이더 호출 수와 읽은 정점 바이트(호출 수 × 읽는 정점 버퍼의 보폭 합)를, `--png` 는 마지막 드로우 직후 첫 렌더 타깃을 PNG 로 낸다.

- 배포판 RenderDoc 에는 `py -3` 이 import 할 `renderdoc` 모듈이 없다. 모듈은 그것을 지은 파이썬 판에서만 읽힌다([python_module](https://renderdoc.org/docs/python_api/python_module.html)). 그래서 명령은 `qrenderdoc --py <스크립트>` 로 qrenderdoc 의 내장 파이썬(3.8)에서 돈다([faq](https://renderdoc.org/docs/python_api/faq.html#can-i-run-python-scripts-from-the-command-line)). `renderdoccmd` 에는 파이썬을 돌리는 하위 명령이 없다.
- 이 기계에서 qrenderdoc 을 처음 띄우면 분석 동의 창이 `--py` 보다 먼저 떠서 기다린다. 명령은 `--timeout`(기본 300 초)을 넘기면 멈추고 이 창을 까닭 후보로 적는다. qrenderdoc 을 한 번 열어 답해 둔다.
- 리플레이는 캡처를 뜬 그래픽 API 와 GPU 가 이 기계에 있어야 한다. 없으면 "리플레이할 수 없는 캡처" 로 멈춘다.
