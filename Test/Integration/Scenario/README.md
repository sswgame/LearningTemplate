# Test/Integration/Scenario — 시나리오

그림 · 입력 · 씬이 돌아야 하는 확인은 `Content/<도메인>/dev/automation/<묶음>/*.scenario.xml` 시나리오다(에셋 id 는 `dev/<도메인>/automation/…`). 단계는 적은 순서대로 돌고, 이미지는 백엔드별 골든과 견준다. 이 폴더는 시나리오를 CTest 항목으로 올린다. 단위 테스트는 [Test/Integration/README](../README.md), 지킬 규칙은 [Testing](../../../docs/agents/Testing.md), 실패 추적은 스킬 `scenario-debug`.

## 형식

```xml
<Scenario name="engine.debughud" fixedDelta="0.0166667" timeoutFrames="300" startAfter="ScenePlaying" startTimeoutFrames="900" input="exclusive">
	<Launch variable="gv_firstScene" value="guid:18182025ed2be61069d33dff8765efc9"/>     <!-- 기동 때만 정해지는 값(체인은 부모 App 이 자식 명령줄로 옮긴다). 에셋은 guid: 로 적는다(dev/editor/maps/outdoor/fog_showcase.scene.xml) -->
	<AllowLog id="Audio.DeviceLost" reason="CI 러너에 오디오 장치가 없다"/>           <!-- 이 시나리오에서 나와도 되는 로그 id -->
	<DevCommand line="hud off"/>
	<WaitUntil watch="DebugHUDSubsystem.Shown" equals="0" timeoutFrames="60"/>                  <!-- 조건이 설 때까지 -->
	<Press slot="Key.LeftControl"/>
	<Tap slot="Key.F3"/>                                                                 <!-- 판정 아래 입력은 읽기가 다음 프레임으로 넘긴다 -->
	<Screenshot file="hud.ppm"/>
	<ExpectImage file="hud.ppm" golden="hud" region="0,0,0.3,0.45"/>                    <!-- 백엔드별 골든과 비교 -->
	<ExpectImagesDiffer first="off.ppm" second="on.ppm" region="0,0,1,1" minDiffering="0.02"/> <!-- 같은 실행의 두 장이 다른지(음성 대조) -->
	<ExpectImagesDiffer first="full.ppm" second="lod.ppm" minDiffering="0" maxDiffering="0.01"/> <!-- 비용을 줄이는 값이 그림을 깨지 않는지(상한) -->
	<Pass/>
</Scenario>
```

- 시나리오 이름 · 속성은 단위 테스트 `ScenarioFilesTest` 가 앱을 띄우지 않고 모두 검사한다.
- 곁 `.meta` 가 있는 에셋은 글 칸에도 `guid:<32자>` 로 적는다. 어느 칸이 글 칸인지와 경로로 적는 예외는 [AssetLoading](../../../docs/agents/AssetLoading.md).
- 장치 능력이 없어 그 그림을 그리지 않는 백엔드는 `<SkipUnless watch="RHI.MaterialTessellation" reason="…"/>` 로 건너뛴다(감시 값 0 이면 Skipped, 못 읽으면 실패). 예: `automation/displacement`.
- 키트 · 에디터 확장에 기대는 시나리오는 루트에 `needsModule="Game_EditorPlugin_Admin"`(쉼표로 여럿)을 적는다. 그 모듈이 꺼진 빌드에서는 건너뛰고 정적 검사도 이름을 보지 않는다.
- 단계 종류는 그 기능의 모듈이 제 .cpp 에서 `SW_AUTOMATION_STEP` 로 등록한다(키트 · 게임 포함). 모듈을 내리면 빠지고 핫 리로드는 같은 이름을 갈아 끼운다.
- 판정 색: 스테이지가 돌았는지 보는 클리어 · 표시 색에 마젠타를 쓰지 않는다(마젠타는 오류 · 빠진 텍스처 표시다). 지오메트리 · 테셀레이션 시나리오는 청록.
- 종료 코드: 0 통과 · 10 실패 · 11 읽기 오류 · 12 시간 초과 · 13 건너뜀 · 15 처리하지 않은 로그. 표 하나 `Config/Build/ProcessExitCodes.json` → C++ `ProcessExitCode` · CMake `SW_EXIT_CODE_<이름>`.

## 대기

같은 프레임의 판정 아래 적은 입력은 읽기가 다음 프레임으로 넘긴다. 로딩 화면이 뜬 동안의 입력 시작과 `<AdvanceSimulation>` 프레임은 실행기가 시계를 붙잡아 화면이 닫힌 뒤에 센다(로딩 화면이 게임 시간을 멈춘다. 구간 도중에 씬 전환이 열려도 같다). 그 틈을 지나려는 대기를 적지 않는다. 상태를 바꾸는 단계 바로 뒤의 Render 감시 값은 실행기가 게임 시간을 멈춘 채 한 프레임을 그린 뒤 읽으니, 그 사이에도 프레임을 넣지 않는다. `<At frame>` 과 `<Wait>` 는 없다(쓰면 읽기 오류). 실패 판정 시한 말고는 고정 대기가 없다.

| 기다리는 것 | 단계 |
|---|---|
| 무언가 끝나기(로드 · 정착 · 도크 · 애니메이션 끝 · 물리 잠듦 · 입력 반영) | `<WaitUntil watch=…>`. 시한은 넘으면 실패일 뿐 통과를 정하지 않는다. 필요한 감시 값이 없으면 엔진 · 게임에 더한다 |
| 결정적 시뮬레이션의 사진 순간 | 가능하면 사건 조건(래그돌 잠듦 · N 번째 적중 · 파편 착지) |
| 사진 앞 정착 | `<Screenshot stability>`: `render`(기본 — 에셋 · 화면 덮개 + 렌더 정착), `assets`(카메라가 움직이는 장면), `none`(화면 덮개만 걷히면 그 프레임 그대로). 사진이 아닌 단계 앞은 `<WaitRenderStable/>`(화면 덮개 + 렌더 정착, `render` 사진과 같은 대기). 바로 뒤 단계가 렌더 정착을 다시 기다리면(`render` 사진) 그 `<WaitRenderStable/>` 은 기다리지 않고 프레임 경계만 남긴다 |
| 시간 자체가 내용(누른 채인 구간 · 이동 거리 · "다음 프레임에" 단언 · 프레임 경계) | `<AdvanceSimulation frames="N"/>`. 루트에 `fixedDelta` 가 있어야 한다. 그리지 않고 진행한다. 그린 결과를 읽는 단계(Render 감시 값 · 단계, 사진, 렌더 정착) 바로 앞 구간이거나 부하를 재는 실행일 때만 마지막 `_advanceDrawnFrames`(`Config/Dev/DevConfig.json:_goldenImage`) 프레임을 그린다. 읽는 단계 앞에 그 수 이상인 구간이 또 있으면 앞 구간은 모두 그리지 않는다 |
| 그린 프레임 자체가 내용(`<BeginFrameStats>` ~ `<EndFrameStats>` · `<Load>` 측정 창 · 에디터 UI 가 그려야 도는 입력) | `<AdvanceSimulation frames="N" render="true"/>`. 뒤에 읽는 단계도 `<Load>` 도 없으면 읽기 오류 |
| 에디터가 멈출 때까지 | `<EditorWaitStable/>` (아래) |

- 렌더 정착 조건은 그 상태를 만든 기능이 세 값(준비됨 · 해당 없음 · 진행 중 + 진척)으로 등록한다(`AutomationBlocker`, `AutomationBlockScope::RenderStable`). 문턱 · 정지 시한 · 반복 실패 한도는 `Config/Dev/DevConfig.json:_scenarioRun`. 진척이 `_stallFrames` 동안 그대로면 `WaitStalled`, 한 체인에서 같은 대기 실패가 `_repeatedFailureLimit` 번이면 체인이 `RepeatedFailure` 로 멈춘다.
- `<WaitUntil>` 의 시한은 `timeoutFrames`(시나리오 프레임) · `timeout`(게임 초) · `timeoutWall`(벽시계 초 — 자식 프로세스 종료 · 파일 · GPU 같은 바깥 일) 가운데 하나다. 무인 실행은 프레임이 실시간보다 빨리 돌아 바깥 일을 게임 초로 기다리면 금방 끝난다.
- 감시 값이 다시 바뀌지 않는 실패 상태를 가지면 `failIs="<그 값의 글>"` 을 함께 적는다(`<WaitUntil watch="Editor.PackagingState" is="Succeeded" failIs="Failed" timeoutWall="300"/>`). 그 값이 되면 시한을 기다리지 않고 그 자리에서 진다.
- 바깥 일(자식 프로세스 · 컴파일러 · 파일 감시 · 워커 비동기 로드 · GPU 회수 · 로컬 저장소의 쓰기와 읽기 — `Scene.Transitioning` · `Assets.Pending` · `Save.Written`)을 따르는 감시 값은 `SW_AUTOMATION_WALL_WATCH` 로 등록한다(반사 감시 값은 `FUNCTION( WallWatch = "…" )` — 필드에는 이 키가 없으니 함수로 올린다). 그 값을 기다리는 `<WaitUntil>` 이 `timeoutWall` 가 아니면 로드 오류다.
- 시한이 통과를 정하는 단계("일정 시간 동안 일어나지 않음")는 만들지 않는다. 그런 판정은 프레임 · 사건으로 센다. 단계의 벽시계 시한(`timeoutWall` · `ExpectExitWithin` · `CloseWindow within`)은 `gv_scenarioWallScale` 로 늘어난다.
- `timeoutFrames` 는 시나리오에 적은 프레임만 센다. 시계를 붙잡는 대기(`<WaitUntil>` · `<LoadScene>` · 입력 대상 자리 잡기 · 스크린샷의 에셋 대기)는 저마다 시한이 있고, 전체는 벽시계 `wallTimeout` 이 묶는다. 마지막 단계가 시한 밖이면 읽기 오류. `<Pass/>` 가 끝 차단을 기다리는 프레임은 `kMaxFinishWaitFrames` 가 묶는다.
- 에셋 일 0 을 기다리는 대기(`<WaitUntil watch="Assets.Pending">` · 렌더 정착)는 등장 디더(도착한 메시가 0.4 초 동안 나타나는 램프)를 끝낸다. 로드가 끝나면 바로 놓이므로 그 대기가 흘려 주던 게임 시간에 기대지 않는다. 부하를 재는 실행은 디더를 그대로 흘린다.
- `<WaitUntil>` 이 기다리지 않고 지나가면 로그에 `was already true` 가 남는다. 고정 대기를 조건 대기로 바꿀 때 부정형 단언을 가려내는 표지다.
- 프로파일 감시 값(`Profile.Count` · `Profile.ScopeCalls` · `Profile.ScopeMicros`)의 창 하나는 시나리오 실행에서 렌더 프레임 하나다(계측을 켠 프레임의 창만 그때 그리던 프레임의 뒷부분이 섞인다). GPU 구간(`GPU.<패스>`)은 타임스탬프가 읽힌 창에만 값이 있고 몇 프레임 늦으므로 `<Expect>` 로 읽지 않고 `<WaitUntil … atLeast="1">` · `<WaitUntil … equals="0">` 로 읽힌 창을 기다린다. 읽힌 것이 없는 창을 읽는 `<Expect>` 는 값 없음으로 진다.
- 그리지 않는 프레임(`<AdvanceSimulation>` 구간 · 게임 상태만 읽는 `<WaitUntil>`)과 게임 시계가 정하는 Render 감시 값의 `<WaitUntil>` 에는 실행기가 배속을 건다(`-gv_scenarioTimeScale`, 기본 8 · 1 이면 걸지 않는다). 걸음마다 프레임을 세고 판정하므로 단계는 1 배속과 같은 걸음에서 돈다. 시나리오의 입력이 모두 끝난 뒤에만 걸고(쥔 채 끝나면 걸지 않는다), 호스트 프레임마다 한 번 바뀌는 감시 값(`HostFrame` — `UI.*` · `Input.GlyphStyle` · `Camera.DrawnAspect`)의 대기, 부하를 재는 실행(라벨 `load`)과 시나리오가 `gv_timeScale` 을 1 이 아니게 둔 구간에는 걸지 않는다. 에디터 실행은 플레이하는 동안 걸린다(편집 상태는 게임 걸음이 없다). 재지 않는 부하 실행(`-scenario-load-check`)은 `render="true"` 진행도 묶되 호스트 프레임마다 그린다. 배속을 받은 시나리오는 끝에 `Automation.TimeScaleSteps` 줄을 남긴다 — 판정이 달라 보이면 `-gv_scenarioTimeScale=1` 실행과 견준다.
- 게임 시계가 정하는 Render 감시 값(노출 적응 `Render.ExposureAdaptation`)은 등록 줄에 `AutomationWatchTrait::GameClock` 을 적는다. 실행기가 그 대기에만 배속을 걸고 호스트 프레임마다 그려 프레임 끝에서 판정한다(`timeoutFrames` 는 게임 걸음 수다). 시나리오는 `gv_timeScale` 로 감싸지 않는다. 그린 프레임 수가 정하는 값(되읽기 · 실시간 반사 프로브의 찍기 바퀴)에는 적지 않는다. 시간을 멈춘 시나리오는 진행 길이를 가장 긴 갱신 주기의 배수까지 줄인다.

### 에디터 시나리오

- `<EditorWaitStable/>` 은 화면(창 크기 반영 · 도크 배치 끝 · 밀린 흉내 입력 없음 · 앞 단계 뒤 그린 화면이 두 번 연속 같은 배치) · 씬(전환 없음) · 에셋(씬이 기다리는 로드 · 업로드 · PSO 없음) · 끝 차단(`AutomationBlocker` 의 `AutomationBlockScope::Finish` — 비동기 일을 새로 만들면 그 모듈이 등록한다)이 모두 멈출 때까지 기다린다.
- 일어나지 않음을 보는 단언(`sameAs` · 실패 수 0)은 `<EditorWaitStable/>` 뒤에 둔다. 다른 프로세스의 답(넷플레이)은 받은 수 감시 값을 `Remember` 하고 바뀔 때까지 벽시계로 기다린다.
- 붙잡는 단계는 무엇을 기다리는지 한 줄을 넘긴다(`waitUntilReady` 의 필수 인자). 진행 중인 일에는 단계 시한이 없다. 할 일이 다 끝났는데 화면이 120 프레임 넘게 움직이면 진동하는 UI 결함으로 진다.
- 그림을 찍기 전에 `<Variable name="gv_editorUiScale" value="1.5"/>` 로 UI 배율을 고정한다.
- 에디터 실행(`-EnableEditor -scenario=…`)은 사용자 `State/Editor` 를 읽지도 쓰지도 않는다. 프로세스마다 `Automation/EditorState/editor_p<pid>` 를 쓴다(`-gv_editorStateDir` 로 바꾼다).
- `SW_EDITOR_SELF_TEST` 케이스(단계형 `SW_TEST_CASE_STEPPED`, 태그 `editorApp`)는 `Scenario.editor` 체인의 `<EditorSelfTest>` 두 시나리오(`dev/editor/automation/engine/editor/`)가 로그 게이트와 함께 돌린다. `self_tests` 는 `[editorApp],-[everyBackend]` 를 백엔드 하나에서, `self_tests_gpu` 는 `[everyBackend]` 를 모든 백엔드에서 돈다. 판정이 백엔드에 달린 케이스(GPU 수명 결함 · GPU 값)는 `SW_TEST_CASE_STEPPED( …, ._pTags = EditorSelfTestCase::kEveryBackendTags )` 로 적는다. 앞 일의 효과를 기다리는 케이스는 `test::TestStep::WaitStable` 를 돌려준다. `Continue` 는 프레임 자체가 내용일 때와 조건을 직접 볼 때만 쓴다.

### 부하 시나리오

`load/` 폴더의 파일 하나가 부하 주제 하나다. 같은 파일을 두 가지로 돈다: 시간 · 할당 · 메모리를 재는 항목(라벨 `load`, 시나리오마다 프로세스 하나가 규모를 작은 값부터 차례로)과 검증 층 · 교착 탐지를 켜고 결함만 보는 체인(`Scenario.load_check`). 쓰는 규칙은 [Testing](../../../docs/agents/Testing.md) "시나리오".

| `<Load>` 속성 | 뜻 |
|---|---|
| `frames`(필수) | 측정 창이 재는 프레임 수. 초가 아니라 프레임이라 빠른 실행도 같은 내용을 잰다 |
| `scales`(필수) | 규모 목록(1 이상, 오름차순). 이웃한 두 값끼리 증가율을 본다. 규모가 뜻이 없으면 `"1"` |
| `scope`(필수) | 재려는 프로파일 스코프, 쉼표로 여럿. 보고에 없으면 측정 경로를 타지 않은 것이라 진다 |
| `steadyMemory`(기본 `true`) | `false` 면 창 안의 메모리 기울기를 판정하지 않는다 |

- 값 안의 `{scale}` 은 이번 규모로, `{scale*K}` 는 K(양의 정수) 배로 바뀐다(`<Launch>` 값 · 개발 명령 · `<Expect>`). `-scenario-scale=` 로 규모 하나를 고르고, 없으면 `scales` 를 한 프로세스에서 차례로 잰다(규모마다 체인 단계 하나 — 게임을 새로 세우고 보고를 따로 쓴다). 목록에 없는 규모와 틀린 모양은 읽기 오류다.
- `<BeginLoadWindow/>` 가 하나 있어야 한다. 준비가 끝난 자리에 두면 그 프레임에 측정 창이 열린다.
- 창이 열린 뒤에는 에셋 일을 프레임마다 끝내지 않는다(실제 게임처럼 프레임당 시간 상한이 걸린다). 부하를 넣는 동안 `Assets.Pending` 은 0 이 되지 않을 수 있으니, 창 뒤에서 0 을 기다리려면 부하를 먼저 끈다(`<Variable name="gv_stressTestAppearanceChurn" value="0"/>`).
- 손으로 돌릴 때: `App -scenario=dev/game/automation/star_skirmish/load/<이름>.scenario.xml -scenario-scale=<규모> -memory-tracking -unattended`. `-scenario-scale` 을 빼면 규모 전부다. 보고는 `Automation/<시나리오>/<프로세스>/profile.report.json`(둘째 규모부터 폴더 이름에 번호가 붙는다)이고 구간 기록(`<EndFrameStats file>`)이 옆에 남는다.
- `-scenario-load-check` 는 측정 창과 보고를 열지 않고 같은 단계를 배속으로 돈다(체인용). `render="true"` 진행은 앞 `_advanceDrawnFrames` 호스트 프레임만 그리고 나머지 걸음은 그리지 않는다. 창의 남은 프레임을 채우지 않고 마지막 단계에서 끝난다. `-scenario-load-frames=N` 은 프레임 수를 바꾼다(긴 실행).
- `-memory-tracking` 실행은 엔진을 다 내린 뒤 기동 기준선 뒤로 남은 바이트가 `Config/Dev/DevConfig.json:_scenarioRun` 의 `_maxShutdownLeakBytes` 를 넘으면 진다(종료 코드 `Failed`). 어느 용도가 남았는지는 stderr 의 `[MemoryLeak]` 줄에 있고, 할당한 자리는 `-gv_leakWindowFullStacks=1` 로 본다.
- 판정은 `py -3 -m Scripts load-budget check`(묶음 검증의 load 단계)가 예산 표 `Scripts/verify/LoadBudgets.json` 으로 한다. 문턱은 그 표의 머리 칸에 있다(가장 작은 규모의 사양 층 상한: 평균 fps · 끊김 · 프로세스 메모리 포함). 끊김은 구간 기록(`<EndFrameStats file>`)이 있으면 구간마다 그 안의 프레임만 판정하고, 없으면 창 전체에서 본다. 구간 안 끊김으로 지면 그 줄 끝에 그 구간의 가장 긴 프레임에서 창 중앙값보다 오래 걸린 스코프가 적힌다. 시나리오가 선언한 구간과 기록 · 예산 줄의 구간이 다르면 진다. 판정과 별개로 개체 하나가 늘 때 드는 시간, 가장 작은 규모에서 느린 스코프, 구간을 둔 시나리오의 창 전체에서 긴 프레임(구간 밖 포함)을 표로 찍는다.

## 이미지 골든

- 영역을 가로 160 화소 이하로 줄여 골든 `<시나리오>.<이름>.<백엔드>.ppm`(백엔드는 `dx12` · `vk` · `wgpu` …, Linux 는 `<백엔드>.linux.ppm`)과 견준다(`AutomationGoldenUtil`).
- 골든과 시나리오 테스트 입력의 자리(`Fixtures/`, 픽스처 도메인 `fixture/…`)는 [FolderLayout](../../../docs/agents/FolderLayout.md) 3 절. 기록 실행만 `Fixtures/golden/` 에 쓰고 다른 실행은 이 폴더에 쓰지 못한다(`AutomationScratchWorkspace::allowWrite`).
- 판정은 두 축 · 세 상한이다. 넓고 얕은 차이: 색 거리(R · G · B 차의 합) 12 이상인 화소 비율 ≤ `tolerance`, 평균 거리 ≤ `maxMeanDistance`. 좁고 깊은 차이: 거리 96 이상인 화소가 4 이웃으로 이어진 가장 큰 덩어리 ≤ `maxRegionPixels`. 기본 문턱은 `Config/Dev/DevConfig.json:_goldenImage`(칸이 없으면 이미지 단언이 진다)이고 `<ExpectImage>` 속성이 덮는다.
- 결과는 `Pass` · `PassNearLimit`(한 축이라도 상한의 `_nearLimitRatio` 를 넘음) · `Fail`(`AutomationGoldenUtil::judge`). 근접은 통과이고 보고 `nearLimitGoldens[]` 와 경고 `Automation.GoldenNearLimit` 로 알린다(로그 게이트가 세지 않는다).
- `-scenario-update-golden` 은 없거나 · 크기가 다르거나 · 근접이거나 · 진 골든만 다시 쓰고 옆에 메타 `*.golden.json`(시나리오 · 커밋 · 백엔드 · 까닭 · 측정값 · 상한)을 쓴다. 스크립트(changed · gpu-release · golden-review · move-asset)는 골든의 시나리오를 메타의 `scenario` 칸으로 고르고, 칸이 없으면 멈춘다. 보고의 `updatedGoldens` 그림을 확인한 뒤 커밋한다.
- `-scenario-record-missing-golden` 은 없는 골든만 쓰고 그 시나리오는 `MissingBaseline` 으로 진다. 두 깃발을 함께 주면 이미지 단언마다 진다.
- 기록 모드가 아닌 실행은 보고 `goldenSamples[]` 에 골든마다 측정값과 상한을 남긴다. 실행 사이 흔들림은 `py -3 -m Scripts scenario-bisect --golden-margins [보고 폴더…]`.
- 검증 체인 백엔드(쿠킹 표 `scenario_backends`)마다 골든이 있는지는 `ScenarioGoldensTest` 가 본다. 백엔드를 고르는 시나리오(`<SkipUnless>` · `<SwapBackend>`)는 하나 이상이면 된다.
- 개발 겹치기 층(`CanvasOverlayLayer::DevOverlay` — 디버그 HUD · 개발 콘솔 · 디버그 드로우, 화면은 스택 밖의 `DevOverlayScreensSubsystem` 이 든다)은 캡처를 백버퍼로 옮긴 뒤에 그려 사진에 들지 않는다. 게임 UI(토스트 포함)는 든다. 감시 값 `UI.MenuStackDepth` 는 게임 화면 스택만 센다. 주 출력 층 겹치기(`CanvasOverlayLayer::MainOutput`, 캔버스 테스트 그림)는 사진에 든다.
- 같은 시나리오 안에서 같은 파일을 두 번 찍지 못한다(읽을 때 거절). 파일 쓰기와 `<ExpectImage>` · `<CaptureEditorUI>` 의 마젠타 판정은 `<Pass/>` 에서 한 번에 한다.

## 로그 · 기록

- 로그 게이트: 시나리오 구간의 Warning · Error 는 `<ExpectLog>`(기대)나 `<AllowLog>`(허용, 사유 필수)가 없으면 실패다. id 없는 줄은 허용할 수 없으니 소스에 id 를 붙인다.
- 사건은 `<ExpectLog id="영역.사건">` 로만 센다. 세려는 줄은 소스에서 `SW_LOG_*_ID` 로 쓴다. `contains` 는 그 id 줄의 값(경로 · 수)을 좁힐 때만 붙인다. `<DevCommand>` 는 명령 결과로 판정한다. 명령이 실패하면 단계가 지고, 거절을 확인하는 단계는 `expect="Failed"` 를 적는다. 답 글(`DevCommand.Reply`)을 찾아 성공을 짐작하지 않는다. 명령이 바꾼 상태는 감시 값으로 본다.
- `<Record watch="…"/>` 는 값을 보고 `records[]` 에 남기고, 부모 App(`AutomationPerBackend`)이 통과한 백엔드들의 기록을 순번대로 견준다. 다르면 실행이 실패(10)이고 `record mismatch - <시나리오>: …` 가 남는다. `<Record>` 가 있는 시나리오는 `-scenario-backend-split=independent` 에서도 백엔드 둘에서 돈다(견줄 상대가 있으면 된다. 렌더 판정이 함께 있으면 모든 백엔드). 같이 맡은 백엔드가 이 기계에서 열리지 않아(77) 기록이 한 백엔드에만 남으면 그것도 실패다.
- 산출물(사진 · 보고)은 `Automation/<시나리오>/<프로세스>/`. 무인 실행은 사용자 설정 파일을 읽지도 쓰지도 않고 사양 자동 프리셋을 쓰지 않는다.
- 실행마다 `[Scenario] <이름> timeline:` 줄(프레임 종류별 ms · 무거운 단계 · 가장 긴 대기)과 단계 사이 `stage reset took` 이 남는다. 무엇이 느린지는 새로 재지 말고 이 줄을 모은다.

## 단계 묶음

- 리로드: `<RebuildModule name="SWGame" variant="probe-next"/>`(판 표 `Config/Dev/DevConfig.json:_moduleRebuildVariants` 으로 모듈을 다시 지어 갈아 끼운다 — 끝은 `Module.ReloadPending`), `<OverwriteConfig configFile="Editor/…json" from="…"/>`, `<RestoreOverwrites/>`. 바꾼 파일은 시나리오 끝에 늘 되돌린다. 결과 감시 값 `Reload.Count.<길>` · `Reload.FailedCount` · `Reload.StaleCount` · `Reload.LastMs.<길>`(Config · Asset · Shader · Module), `Shader.RecompilePassCount`.
- 씬 · 연출: `<LoadScene path="…" timeoutFrames="600"/>`, `<Expect watch="Scene.ActivePath" isAsset="guid:…"/>`, `<PlaySequence object="이름"/>` · `<WaitSequence object="이름"/>`.
- 미니게임 입구: `<VisitMinigamePortals startX="-24" startZ="32" spacing="7" columns="8" except="…"/>` 하나가 미니게임 정의의 허브 입구를 모두 드나들며 자리 · 맵 · 에셋 정착 · 복원을 본다(`hub/hub_portals`). 입구를 더해도 시나리오를 고치지 않는다.
- 벤치마크: `<BeginFrameStats/>` … `<EndFrameStats file="bench.json"/>` 사이 벽시계 프레임 시간(평균 · p95 · p99 · fps), 가장 긴 프레임들(`worstMs`), 가장 긴 프레임의 스코프 표(`worstFrameScopes` — 프로파일러가 켜진 프레임일 때만 찬다)를 산출물 폴더에 쓴다. 예: 부하 시나리오 `game.testbed.load.benchmark`.
- 리플레이(`.swreplay`): 시작과 끝을 짝으로 쓰고 사이는 조건으로 기다린다. `<ReplayStartRecording keyIntervalTicks="120"/>` 로 활성 장면 기록을 시작하고, 틱 수로 끊을 때는 `<WaitUntil watch="Replay.RecordedTicks" atLeast="30"/>`, 조건으로 끊을 때는 그 조건을 기다린 뒤 `<ReplayStopRecording file="a.swreplay"/>` 로 산출물 폴더에 쓴다. `<ReplayStartPlayback file="a.swreplay" seek="0.25" ticksPerFrame="4"/>` 로 틀기 시작하고 `<ExpectReplayFinished timeoutFrames="600"/>` 이 끝까지 기다려 기록과 같았어야 통과다(사이에 `replay.speed` · `replay.seek` · `replay.freecam` 으로 조작할 수 있다). `<ExpectReplayHashes file="a.swreplay" other="b.swreplay"/>` 는 두 기록의 틱 상태 해시가 같아야 통과다. 의도만 다른 폰에 틀 때는 `<Intent>` · 개발 명령 `intent.play`.

## CTest 항목

| 항목 | 무엇 |
|---|---|
| `Scenario.<게임>` | 도메인마다 `automation/<묶음>/*.scenario.xml` 모두와 `automation/engine/` · `automation/engine/render/` 체인. `<게임>` 은 게임 이름의 소문자(`Scenario.hub`) |
| `Scenario.<게임>.onebackend` · `Scenario.editor.onebackend` | 게임 · 편집기 체인과 같은 목록에서 백엔드 하나씩 돌아가며 도는 시나리오만 도는 항목(Windows). 자식을 `_oneBackendSlots`(`Config/Verify/ScenarioChains.json`)개씩 띄워 슬롯도 그만큼만 쥔다. 로그는 `Testing/Logs/Scenario.<체인>.onebackend.<백엔드>.log` |
| `Scenario.<게임>.<묶음>` | 머리에 `chain="<묶음>"` 을 적은 시나리오 — 게임 체인에서 떼어 백엔드를 차례로 돈다 |
| `Scenario.engine.rhiswap.<이름>` | `rhiswap/` — 네 백엔드가 있는 Windows |
| `Scenario.engine.negative.capturewindowminimized` | 일부러 지는 판정을 보는 음성 시나리오(Windows) |
| `Net.<세션>.<하위 명령>` | `net_pair/`(라벨 `net`) — 실행기(`Scripts/network_sessions`)의 `CTEST_ITEMS` |
| `Scenario.<게임>.showcase` | Windows 밖의 묶음 `showcase/`. Windows 는 `Scenario.<게임>` 에 든다(골든 `Fixtures/golden/dev/<도메인>/automation/<묶음>/showcase/`) |
| `Scenario.<게임>.desktop.<이름>` | 팩의 `desktop/` — OS 전역 상태를 쓰거나 프로세스를 끝낸다. 하나씩 혼자(RUN_SERIAL) 돌고, `Config/Verify/ScenarioChains.json` 의 `_overlap` 에 적은 것만 겹쳐 돈다. `desktop/editor/` 는 편집기를 켠다(`…desktop.editor.<이름>`) |
| `Scenario.<게임>.sequence.<묶음>` | 팩의 `sequence/<묶음>.1` · `.2` — 같은 사용자 설정 파일로 두 번 기동 |
| `Scenario.editor` | `automation/engine/editor/` 바로 아래와 팩의 `editor/` 를 도는 편집기 체인. 첫 씬을 적지 않으면 editor_test 에서 시작하므로 팩의 시나리오는 `<Launch gv_firstScene>` 이나 `gv_firstMinigame` 을 적는다 |
| `Scenario.editor.statedir.<묶음>` | `dev/editor/automation/engine/editor/state_dir/<묶음>.1` · `.2` — 같은 편집기 상태 폴더로 두 번 기동 |
| `Scenario.<팩>.load.<이름>` · `Scenario.engine.[editor.]load.<이름>` | 팩의 `load/` · `automation/engine/[editor/]load/` 의 부하 시나리오마다 하나. 한 프로세스가 `<Load scales>` 의 규모를 차례로 잰다. 라벨 `load` 하나라 `ctest -L ^load$` |
| `Scenario.load_check` · `Scenario.editor.load_check` | 같은 부하 시나리오를 재지 않고(`-scenario-load-check`) 첫 규모로 도는 체인. 검증 층 · 교착 탐지 · bindless 검사가 켜진다(라벨 `hostgpu`) |
| `Scenario.<팩>.load.<이름>.soak` | `Config/Verify/ScenarioChains.json` 의 `_soak` 에 적은 부하 시나리오를 `_soakFrames` 프레임 돈다. 라벨 `soak`, 묶음 검증에 없고 `py -3 -m Scripts load-budget soak` 가 돌려 메모리만 본다 |

- 어느 항목도 띄우지 않는 시나리오가 있으면 Windows Release 구성이 멈춘다. 항목이 띄울 수 없는 것(디버거 · 브라우저)만 까닭 · 명령과 함께 `Config/Verify/ManualScenarios.json` 에 적는다.
- 게임 체인에서 떼어 백엔드를 차례로 도는 무거운 시나리오는 제 머리에 `chain="shooter3d"` 처럼 적는다(다른 목록에 적지 않는다). 체인 맨 뒤에 둘 시나리오(모듈 리로드), 겹쳐 돌 혼자 도는 시나리오(`_overlap` — 전경 · 커서 · OS 입력 · 빌드 트리 · 장치 제거 · 벽시계 판정에 닿지 않는 것)는 `Config/Verify/ScenarioChains.json` 에 적는다. 시나리오 이름 · 접두로 고르지 않는다.
- 항목은 프로세스 인자가 다를 때만 나눈다. 단계마다 다시 걸 수 있는 값(전역 변수 · 첫 씬 · 부하 규모)은 `<Launch>` · `<Load>` 에 적고 같은 체인에 둔다.
- 체인 하나가 시나리오 모두를 `-scenario=a,b,c -scenario-keep-going` 으로 돌리고, `-scenario-backends=all` 이 백엔드마다 자식 App 하나를 띄운다(창은 2×2 바둑판). 단계마다 세션이 빈 씬 → 전역 변수 되돌리기 → `<Launch>` → 게임 인스턴스를 새로 세운다(`AutomationSessionSubsystem::startStage`). 단계별 결과는 `Testing/Logs/<체인 이름>.<백엔드>.log` 의 `chain stage i/n`.
- 게임 · 편집기 체인은 `independent` 나누기로 돈다: 판정이 백엔드에 달린 시나리오만 모든 백엔드에서, CPU 값을 견주는 `<Record>` 시나리오는 둘에서, 나머지는 날마다 돌아가며 하나에서 돈다(전부 × 모든 백엔드는 주기 검증). 모든 백엔드에 달린 것은 `<ExpectImage>` · `<ExpectImagesDiffer>` · `<SimulateAppSuspend>`(표면을 놓고 다시 짓는다), `everyBackend="true"`, 렌더 감시 값(`Render` 로 등록한 값과 `RHI.*` · `GPU.*` · `Render.*` · `RenderView.*` · `VFX.*` · `Texture.*` · `Display.*` · `Shader.*` · `Window.*`)을 읽는 단계다. `<WaitUntil watch="Assets.Pending">` 은 준비라 세지 않는다(`AutomationPerBackend::assignScenarios`).
- Windows 에서는 그 나누기를 ctest 항목 둘이 한 몫씩 돈다: `Scenario.<체인>`(`-scenario-backend-split=every-backend` — 둘 이상의 백엔드에서 도는 시나리오, 슬롯 넷)과 `Scenario.<체인>.onebackend`(`one-backend`, 슬롯 `_oneBackendSlots`). 두 항목은 같은 목록을 받고 어느 시나리오가 어느 몫인지는 부모 App 이 정한다(합치면 `independent` 의 배정). 한 시나리오를 다시 돌릴 때는 `App -scenario=<경로>` 나 스크립트(`changed` · `scenario-bisect`)를 쓴다 — 스크립트의 단계 묶음은 `independent` 로 두 몫을 한 프로세스에서 돈다. 체인 항목을 격리(`Quarantine.json`)할 때는 두 이름을 다 적는다.
- 감시 값의 등록 원천 `DrawnFrame` 은 그려야 바뀌지만 CPU 가 셈해 백엔드마다 같은 값이다(`Log.Count` · 에디터 뷰가 모은 선분 수 · `UI.Subtitle*`). 기다리는 법은 `Render` 와 같고 백엔드 판정으로 세지 않는다 — 이름이 위의 렌더 묶음이어도(`RenderView.OverflowCount`) 등록이 앞선다. 그 값으로 렌더러 · GPU 가 남긴 것을 판정하는 시나리오는 그 백엔드 감시 값(`RHI.*` · `GPU.*` · `Render.*`)을 함께 읽어 모든 백엔드에서 돈다.
- 렌더 판정 한 줄이 시나리오 전체를 네 번 돌린다. 긴 게임 규칙 시나리오에는 넣지 않고 작은 시나리오로 뗀다(`hub_portals` 의 자막 글꼴 두 줄이 백엔드당 107 초를 네 번 돌렸다 → `hub/minigame_theme`).
- 무거운 장면 체인은 `-scenario-backend-slots=1`(이 폴더 `CMakeLists.txt` 의 `sw_add_scenario_chain_internal( … SLOTS 1 )`)로 차례로 돈다.
- 넷 시나리오: 값 판정은 클라이언트 시나리오의 `<Expect>` · `<WaitUntil watch>`, 두 프로세스 비교는 `<Record>`, 서버 사건은 로그 id 의 수다. 로그 글을 정규식으로 판정하지 않는다(`Scripts/common/app_run.py` 가 id · 수준 · JSON 본문만 낸다). 주소는 개발 명령 줄이 `{gv_onlineServerAddress}` · `{gv_gameServerAddress}` 로 받는다.
- 보이는 실행(`--show` · `SW_SHOW_WINDOWS=1`)은 디버그 HUD 맨 위에 Scenario 섹션을 그린다(`gv_debugHUDScenario` 로 끈다). 감시 값 `DebugHUDSubsystem.Shown` · `SectionCount` 는 사용자 HUD 만 센다.

## 결정적 실행

- 시나리오 세션은 `DeterministicRunSubsystem`(`Engine/Base/Subsystem/DeterministicRunSubsystem.h`)에 `setFinishAssetJobsEachFrame( true )` 를 걸어(읽기는 `DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame()`) 요청한 에셋 · PSO 가 셰이더 캐시가 빈 첫 실행에서도 같은 프레임에 보이게 한다. 확인은 `build/Cache/DDC/Shader` 를 지운 ctest.
- 환경 시간 멈춤은 `-gv_environmentAnimate=0`.
- 물리는 구성마다 같은 비트다(Jolt `CROSS_PLATFORM_DETERMINISTIC=ON`, 엔진 · 게임 TU 는 모두 FMA 축약을 끈다). 렌더는 대상이 아니다 — 골든 문턱 안의 백엔드 · 구성 차이는 렌더 차이다.
- 소스 정책(개발 실행)은 셰이더 DDC(`build/Cache/DDC/Shader`) → 실시간 컴파일이고 쿠킹본을 읽지 않는다. 디버그 코드젠은 `-gv_shaderDebugCodegen=1`. 쿠킹본 정책(배포 · `-cooked-content`)은 팩만 읽는다. 소스 트리의 `shaders/bin` 은 낡은 잔재다.
- 로딩 화면은 씬 로드 알림(`SceneSubsystem::onSceneLoadRequested`, 요청마다 `SceneLoadType` 필수)에 붙어 뜨고 그동안 게임 시간을 멈춘다. 시나리오의 첫 프레임은 늘 월드의 첫 틱이다.

## 새 시나리오 · 기준 파일(`changed` 단계)

묶음 검증(`Scripts/verify/preflight.sh`)은 빌드 직후 `py -3 -m Scripts verify-history changed --preset Ninja-Release` 로 `git diff origin/main...HEAD` 에서 (a) 바뀐 소스 · 테스트의 기능 폴더를 단위 항목에 `--test-source` 로 좁혀 돌리고, (b) 더해지거나 바뀐 시나리오를 묶음(`Verify.json` 의 `_changedScenarioBatch`)마다 체인 하나로 돈다. 백엔드는 등록된 체인처럼 나눈다(`-scenario-backend-split` — 백엔드와 무관한 시나리오는 하루에 한 백엔드). 기준 파일은 없는 것만 쓰고(`--record-missing-snapshots` · `-scenario-record-missing-golden`) 표 하나(항목 · 새것/바뀐 것 · 실패 종류 · 까닭 · 갈래)를 낸다. 모든 백엔드에서 같은 단언으로 지면 `전제`, 한 백엔드만 지면 `백엔드 <이름>`. 지거나 처음 쓴 기준 파일이 있으면 끝 줄 `CHANGED_FAILED` 로 멈추고, 그림 · 글을 보고 커밋한 뒤 `--from changed` 로 잇는다. 에디터 폴더(`/Editor/`) 케이스는 이 단계가 고르지 않는다(편집기 체인이 돈다).
