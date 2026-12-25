# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결

- 이어받기(2026-12-25 둘째 세션이 끊겼으면): `D:/Projects/Personal/LT-wt/notes/session-20261225b/handoff.md` 를 읽고 갈래를 잇는다. 워크트리를 지우거나 되돌리지 않는다. 모두 병합했으면 이 줄을 지운다.
- 작업자 상한 50 은 2026-12-25 둘째 세션에만 쓴다(사용자 지시). 모델 · effort 는 그 세션 도중에 작업자 표 기본값으로 되돌렸고 UltraCode 는 쓰지 않는다(사용자 지시). 그 세션이 끝났으면 이 줄을 지운다.
- 규약위반 정리(사용자 지적 2026-12-26, 갈래 `w-cppconv`): 헤더의 주인 없는 자유 함수(`DevSourcePath.h`) → `XxxUtil`, `std::atomic` 혼용 → `sw::atomic` 을 Base 로 옮겨 통일, 파일 통째 `printf` 예외 좁히기, 다시 연 `namespace` 합치기. 각각 `Source` 전수와 린트까지.
- 디컴파일 저장소 넷(`zeldaret/tp` · `VideogameSources/gta3-decomp-alt` · `creativewild/rdr2-scripts-decompiled` · `Dannode36/StardewValleyDecompiled`)에서 가져올 게임 시스템 · 기술을 확인한다(사용자 지시 2026-12-26). 설계 생각만 참고하고 코드 · 데이터 · 에셋은 옮기지 않는다(닌텐도 · Take-Two · Rockstar · ConcernedApe 저작물).
- 던그리드 · 스컬의 게임 요소 조사(사용자 지시 2026-12-26): 공개 소개 · 위키에서 뽑아 우리 키트 · 미니게임과 대조한다. 규칙만 참고하고 그림 · 이름 · 수치 표는 옮기지 않는다.
- 게임 추가(사용자 지시 2026-12-26): 이 세션에서 말한 게임을 모두 허브 월드 미니게임으로 넣는다 — 젤다 황혼의 공주 · GTA3 · RDR2 · 스타듀밸리 · 던그리드 · 스컬 · 멜티블러드 · 악튜러스 · Escape From Duckov · Hollow Knight 시리즈 · SD건담 G 제네레이션 이터널 스타일. 조사 → 키트 대조 → 게임별 설계 → 구현(w-contentin · w-minigames 병합 뒤 그 구조 위에). 이름 · 캐릭터 · 기체 · 그림 · 맵 · 음악은 새로 만든다.
- 미니게임 설계(`LT-wt/notes/session-20261225b/reports/minigame_plan.md` · `minigame_plan2.md`): 공통 선행(데이터 게임 동작 · 카메라 상황 볼륨 · 전체 지도 · 적 패턴 상태 기계, 갈래 `w-minicommon` / 판 목표 디렉터 · 액션 로그라이크 바탕) → 지하 등불 → 종루(던그리드) → 철갑 전선 → 골짜기(스타듀밸리) → 가라앉은 사원 → 가면 릴레이(스컬) → 별길 순례 → 마지막 야영지(RDR2) → 고철 원정 → 달빛 결투 → 항구 심부름꾼. 허브 자리는 앞 일곱이 48 · 49 · 51 · 52 · 54 · 57 · 59, 뒤 넷이 64~67(바닥이 덮는지 확인).
- 호스트 · 서버 상태를 받는 키트의 남은 둘(`w-wake` 병합 뒤): 자기 몸이 보간 지연(0.13~0.2 초)만큼 늦게 보이는 것을 자기 몸 예측으로 없애고(레이드 장판이 몸보다 앞서 보인다), `SeatPawnReplica` 의 표본 버퍼 · 화면 시계를 `NetPoseTrack` 하나로 합친다.
- 배틀로얄에 정조준 · 숨 참기 규칙을 넣는다(지금은 소총 · 조준경의 조준 수치가 듣지 않는다).
- 젤다 · GTA3 대조에서 들일 것(`LT-wt/notes/session-20261225b/reports/decomp_compare.md`): 데이터에서 시스템을 부르는 게임 동작 · 볼륨 카메라 상황 전환 · 플레이어 주변 인구(보행자 · 차량) · 출동 대응 · 시간대 x 날씨 색조 표. 농장 · 항해 키트의 낚시 구현 둘은 하나로 합친다.
- RDR2 · 스타듀밸리 · 던그리드 · 스컬 대조에서 들일 것(`LT-wt/notes/session-20261225b/reports/decomp_compare2.md`): 로그라이크 방의 대시 · 2단 점프 · 방향 조준, 장신구 · 각인 누적과 런 포만 음식, 구출 NPC 가 여는 마을 시설, 가공 · 선물의 태그 · 품질 조건. 대시 입력 결함 후보(`w-dashinput`)와 낚시 합치기(`w-fishing`)는 작업 중이다.
- 작업자가 `sleep N; cat …` 으로 폴링하는 것이 거절 규칙을 빠져나간다(2026-12-26 측정: 린트 시간 작업자 92 분 중 58 분). `.claude/hooks/HookRules.json` 의 폴링 규칙을 고치고 테스트를 더한다.
- 임포트 결과의 `imported` 공유 저장소와 해시 이름을 없앤다(사용자 결정 2026-12-26, 갈래 `w-flatimport`): 다른 것은 원본(모델)별 폴더로 나누고 읽을 수 있는 이름을 쓴다. 클립 · 리그 · 머티리얼 · 꺼낸 이미지가 대상이다. 내용 키 · 안 쓰는 파일 지우기 · 정체성 건너뛰기 예외를 지우고, 같은 원본 안에서 이름이 겹치면 임포트 오류다. 배치는 텍스처와 같이 `raw/` 경로를 비춘다(사용자 지적 2026-12-26). 커밋 dd405c99d48 은 해시 이름을 남겨 다시 고친다.
- 에디터 3D 렌더 썸네일(머티리얼 · 메시 · 프리팹)과 HDRI · 미리 보기 모델: 렌더한 그림을 썸네일 텍스처로 올리는 길을 만든다(아이콘 · 2D 썸네일은 w-editorux).
- 픽셀 글꼴(Galmuri · Neo둥근모): 미니게임마다 자막 글꼴 · 테마를 고르는 칸을 만든 뒤 들인다(`w-fonts` 뒤).
- 게임 요소 줄을 모두 구현한다(사용자 지시 2026-12-24). 기능마다 단위 테스트 · 콘텐츠 연결 · `Expect` 시나리오를 만들고, 마지막에 preflight 를 돌린다. 갈래는 게임이 아니라 공용 시스템(욕구 · 관계 · 수배 · 체간 · 총기 · 로그라이트 · 렌더 …)으로 나눈다. 착수할 때 사용자가 말한 게임들에 그 시스템과 이어지는 특이 요소가 더 있는지 웹에서 검색해 빌릴 것을 함께 넣는다(사용자 지시 2026-12-24).
- 남은 일의 차례(사용자 지시 2026-12-25): 갈래 병합 → namespace 합치기 · 서식 → 개명 일괄(`SceneObject` → `GameObject` 포함) → `Source` 폴더 이동 · 콘텐츠 뿌리 → 컴파일 통과 → 데이터 손 읽기 0 · 저장 형식 판 0 · 기능 갈래 → 기능 ↔ 시나리오 대조의 빈 곳 채우기 · 부하 테스트 개편 → 측정 → 성능 · 결함 수정 → 폴더별 code-simplifier → `new-api-names` 이름 검토 → preflight 한 번 → push. 병합 · 단순화가 남은 동안 preflight 를 띄우지 않는다. 컨벤션 위반 · 헤더 하나와 cpp 합치기 · 에셋 참조 guid · `module.json` · `clangd` 줄도 이번 차례 안에서 끝낸다(사용자 지적 2026-12-25): 파이썬 · CMake · 데이터 몫은 개명과 나란히, C++ 몫은 컴파일 통과 뒤 code-simplifier 앞. 이 폴더별 code-simplifier 는 갈래가 닿은 폴더만이 아니라 `Source` 전체 폴더를 돌며 전체 리팩토링(과설계 · 과분할 · 중복 · 공통화)을 함께 한다(사용자 지시 2026-12-25). 문서의 나머지 줄도 "사용자에게 받을 것" · 보류 · 이 기계에 장비가 없는 확인을 빼고 모두 이번에 한다(사용자 지시 2026-12-25).
- `Scripts` · CMake 를 개편하고 실행 · configure · 빌드 시간을 줄인다(사용자 지시 2026-12-25). 기준: 명령 · 린트 · 생성기 · 모듈 · 타깃 · 플랫폼을 더하고 빼고 바꿀 때 고칠 곳이 한 곳이다.
- 무료 상용 이용 가능 리소스를 웹에서 더 찾아 넣는다(사용자 지시 2026-12-25 "지금 너무 적어"). 라이선스는 FolderLayout "5 콘텐츠". 받은 것은 `D:/Projects/Personal/LT-wt/asset-staging/` 에 두고 콘텐츠 뿌리 이동 뒤에 들인다.
- 함수 · 형식 이름을 한 번에 바꾼다(사용자 지시 2026-12-25). 정한 이름 전부와 `SceneObject` → `GameObject`(파일 레코드는 `Node` 접미사, 씬 태그 `<entity>` 포함)를 code-simplifier 앞에 끝내, 같은 파일을 이름 때문에 다시 고치지 않는다.
- `Source` · `Test` 폴더 이동(2026-12-25 조사, 개명 뒤 `move-source`): 파일만 모인 큰 폴더를 기능별로 나눈다(`Engine/Audio` · `RHI` · `System/Config` · `Editor/Panels` 를 `Asset`/`Diagnostics`/`Level`/`Session`/`Settings` 로, `Dev` 를 영역별로), `Editor/Common` 을 `Editor/Base` · `Shell` 로 풀고 규칙(FolderLayout · EditorLayers · editor_layers.py)을 함께 고친다, `Engine/Net/Network` 를 `Net/HTTP` · `Net/Session` 으로(include 방향을 먼저 잰다), `Foundation/File` 을 `Foundation/AsyncFile` 로. 키트의 `Component/` 하위 폴더는 그대로 둔다.
- `Scripts` 개편(사용자 지적 2026-12-25): 폴더를 나누는 기준을 하나로 정하고, `.py` 파일 수를 줄이고, 같은 일의 함수를 공용으로 모은다. w-cmake · w-sclint · w-scverify 병합 뒤 설계대로 옮긴다.
- 정적 접근자 예외(`_staticAccessors`)를 없애고 표를 비운다(사용자 지시 2026-12-25, 숨은 싱글턴 금지): w-structfix 병합 뒤 남는 26 곳. `AssetIdentityProjectRules::get` 처럼 린트에 안 걸리는 정적 접근자도 함께 없앤다.
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 평평한 옛 `generated` · `Lib` · `Bin/Packs`, `ActiveGame.txt` · `ResolvedModules.txt`, 옛 `LocalState` · `DerivedData`)을 지우고 다시 쿠킹해 새 배치를 확인한다(preflight 뒤).
- 헤더 하나를 cpp 둘 이상이 나눠 구현하는 곳을 합친다(사용자 지시 2026-12-22, 라이브러리 래퍼 · 플랫폼 종속 제외): `ThemeParkSimulation`, `CharacterEditorPanel`, `EditorCommandGUI`+`EditorDefaultCommands`, 에디터 `EditorDebugHUDControls` · `EditorDockLayout` · `EditorDocumentPanel` · `EditorFontSetup` · `EditorNodeGraph` · `EditorPreviewGizmo` · `EditorPreviewPanel` · `EditorPreviewViewport` · `EditorViewportCamera` · `EditorWidgets` 와 `Model/` 짝. 남의 cpp 에 든 멤버(`EditorChrome` · `AssetIdentityRules` · `ServerRecord` · `ShaderCompiler` · `AutomationRunner`)도 제 파일로 옮긴다.
- 코딩 컨벤션 검사 결과를 고친다(사용자 지시 2026-12-25): C++ 확정 위반 2006 · 후보 3881(이름 접두사 · `ENUM()` 빠진 열거 · Internal 이름), `TargetMacroCheck.h` 오류 글의 옛 cmake 경로. 이름은 개명 일괄 뒤 남은 것을 다시 세고, 고친 규칙은 린트로 올린다. 셰이더의 낱말(고유 549) · 약어(58) · 꼴 3 곳은 콘텐츠를 옮긴 뒤 고친다. `Scripts/` 의 죽은 코드 · 중복 · 큰 파일 분해와 `Tools/DCC` 파이썬 4 파일도 함께 한다. 상세 목록은 `D:/Projects/Personal/LT-wt/notes/convention/`.

- 서드파티 · 도구를 최신 판으로 올린다(vcpkg 기준선 · overlay 포트 · 벤더링 · `SearchPaths.defaults.json` 도구 · Android SDK/NDK/Gradle, 사용자 지시 2026-12-24). vcpkg 최신 기준선보다 상류 안정 릴리스가 새로우면 overlay 포트로 상류 판까지 올린다(OpenSSL 처럼 기준선이 내려가는 것도 상류 최신으로). 기준선 밖 대상: OpenSSL 4.1.1 · glad 2.0.8 · Tracy 0.15.1(뷰어 포함) · Vulkan 1.4.370 · Dawn 20261222 · HarfBuzz 15.2.0 · mimalloc 3.7.3 · ACL 2.2.0 · RTM 2.4.0 · libpq 19.0 · imgui-node-editor 0.9.4. 판 고정은 그대로 두고 해시를 함께 바꾸며, 성능 갈래의 전 · 후를 잰 뒤에 빌드해 섞이지 않게 한다.

- 프레임 나눠 처리: 이번 프레임에 끝낼 필요가 없는 일을 주기 · 예산으로 나눈다. 에디터 hierarchy 패널 · visualizer, 그다음 메시 LOD 고르기 · 먼 로컬 라이트의 동적 그림자 갱신(그림이 바뀌므로 골든 확인)을 잰다. 결정적 실행은 지금처럼 매 프레임 모두 한다.

- 패스 기록 비용: material_params 는 GPU 0.41 ms 인데 `RT.Packet.submitGraph` 0.90 ms 다. 일이 작은 패스까지 병렬로 나눈 비용을 재고 줄인다.
- LightGrid: DX12 0.49~0.85 ms 대 Vulkan 0.02 ms 의 원인(타임스탬프에 잡힌 큐 대기인지 실제 비용인지)을 가리고 고친다.
- 장면의 GPU 한계: instance_churn 의 ForwardOpaque 1.11 · DepthPrepass 0.89 ms 를 8000 개의 LOD · 삼각형 수로, locomotion_2d · townsfolk 의 ForwardOpaque · Shadow · MeshSkin 을 패스별로 줄인다.
- 게임 스레드 · 에디터: 애니메이션 평가(locomotion_2d 2.61 · townsfolk 1.33 ms), panels(규모 20 = 큐브 8000) `Editor.updateUI` 0.89 · GPUScene 갱신 0.37 ms.
- 깊이 · 그림자 패스의 읽는 정점 바이트와 프레임 시간을 dx12 에서 전 · 후로 잰다(스트림과 텍스처 채널 · 밉 보기는 main 에 있다. 남은 틈은 그림자를 끈 풀 36 → 12 B, `w-posstream` 6533ea61cc0, 병합 대기).
- bindless 가 없는 백엔드(DX11 · GL · WebGPU)의 텍스처 칸을 고친다(사용자 지적 2026-12-26 — 문제가 되풀이된다): 32 칸은 하드웨어 한도가 아니라 엔진이 정한 폭이라, 칸 번호는 논리 id 그대로 두고 폭을 넓히며 역할 선언을 한 곳(X 매크로)으로 모은다(DX11 은 역할 96, GL 은 48 이상. 넘으면 정적 단언 · 기동 검사가 멈춘다. 셰이더마다 다시 매기는 안은 역할이 48 을 넘을 때 본다). 조용히 꺼지는 기능은 0 이 되어야 한다. 웹은 단계당 16 장 제한이라 변형별 예산으로 켠다. 단계와 끝 조건: `LT-wt/notes/session-20261225b/reports/plan_texture_slots.md` 5 절. `w-rendertech` · `w-wake` 병합 뒤.
- 렌더러에 없는 기법 넷을 들인다(DirectX11-With-Windows-SDK 대조, w-dxref): 순서 무관 반투명(OIT) · VSM/ESM 그림자 필터 · 동적 큐브맵 반사 · MSAA.
- 컴퓨트 셰이더 후보(사용자 질문 2026-12-24, 옮기기 전 · 후를 잰다): 먼 · 군중 캐릭터의 애니메이션 평가를 `instance_animation` 길로(소켓 · 루트 모션 · 히트 판정이 없는 것만), 인스턴스 메시 LOD 고르기를 `gpu_cull` 에 합치기. 새 기능은 처음부터 컴퓨트로: 군집 이웃 탐색, 눈 · 모래 도장(도장 수를 잰 뒤), 바다 파도 · 항적 · 물거품, 가닥 머리카락 · meshlet 컬링 · 가상 그림자 맵, 그림용 대량 입자(경험치 보석 등). 게임 판정(내비 군중 · 캐릭터 이동 · 탄도 · 붙잡는 힘장 · 트래픽)은 리플레이 · 서버 결정성 때문에 CPU 에 둔다.


- 게임 · 렌더 스레드가 겹친 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
- Vulkan `GPU.DepthPrepass`: instance_churn 에서 DX12 892 대 Vulkan 1115 µs(`GPU.Frame` 차이 +0.28 ms 의 대부분). `robustBufferAccess` 는 원인이 아니다(끄고 1125). 다음은 깊이 이미지의 전송 usage, 렌더 패스 load · store · 레이아웃 전이 순서로 가린다.
- `Source` 전체를 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 최소화 · 단일화 / 공통화 기준으로 리팩토링한다. 새 헤더 · 파일 분리는 하지 않고, 안 읽은 파일 읽기로 갈음하지 않는다. 동작 설명이 어긋난 주석은 그 파일을 고칠 때 함께 고친다.
- clang-tidy 진단(`0ac0f77891` 의 preflight 비동기 tidy 에서 1234 건, `615899a010` 때 362 건)을 고치고, `py -3 -m Scripts tidy --out <파일>.json` 에서 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 0 을 본다.
- 구성(`Configuring done`)은 4.7~4.9 s 다(시작 21.8 s, 목표 5 s 이내 — 사용자 지시 2026-12-23). 더 없앨 수 있는 것(어림 실제 시간): 모듈 해석 · 도구 체인 `setup` 파이썬 실행을 `run-generators` 에 합친다(실행마다 시작 · import 0.1 s. 해석 인자 가운데 RHI 모듈 이름은 `run-generators` 가 내는 CookContract 에서 와서 파이썬이 직접 읽게 해야 한다) · 유니티 묶음 직접 배정 함수 1.0 s 는 층 타깃의 `Source` + `Test/Unit` 혼합을 풀어야(단위 테스트 별도 타깃) 없어진다. `Generating done` 4 s 는 따로 본다.
- 금지 이름 표(`_bannedNames` 9190 줄)를 줄인다(사용자 질문 2026-12-23). 개명 이력 줄은 옛 바탕 갈래를 합칠 때(`rename-symbol --reapply`)만 쓰므로, 병합 안 된 갈래가 없어지는 묶음 끝에 비운다(기록은 git). 다시 만들면 안 되는 모양은 낱말 · 구 규칙으로 올리고, 규칙으로 못 쓰는 것만 손으로 남긴다. `CLAUDE.md` · `NamingCpp.md` · `preflight` 의 해당 문장을 함께 고친다.
- codegraph 1.6.7(설치함)의 인덱스 반영 시간을 다시 잰다. MCP 서버를 다시 띄운 뒤 `%APPDATA%\npm\node_modules\@colbymchenry\.codegraph-*` 남은 폴더를 지운다.
- 캐릭터 8000 의 개수 상한을 푼다(래그돌 바디 약 4096 명 · 내비 1024 · 자기 칸 스킨 약 2000 명). 이어서 "이번 프레임에 할 일이 있는 유닛 목록"으로 서브시스템의 전원 순회를 없앤다(중요도 + 차례 온 유닛만, 래그돌 히트 존은 가까운 유닛만, 보이고 바뀐 유닛만 스키닝 · 팔레트). 애니메이션 마무리 순회는 갈래 w-perfanim 에서 끝났다.
- 먼 구름 굽기 기본값(`gv_cloudFarBake`)을 통합 측정으로 정한다. 항해 키트의 CPU 항적(`SeaVoyageSimulation::_listWake`)을 `WaterWakeComponent` 로 옮긴다(w-rendercompute 병합 뒤).
- 히어로 슈터 나머지: 레이드 사람 협동 복제(w-coop 병합 뒤 `PickupComponent` · `CoopGroupComponent` 대조).
- 게임 여러 개 구조(사용자 결정 2026-12-25): game 아래에 게임마다 폴더를 두고(지금 것은 hub) 그것을 인식한다. DLC 는 게임 폴더의 dlc 아래 이름별 폴더다. engine · common · editor · 게임 · DLC 뿌리는 모두 형식 · 묶음 · 파일의 같은 상대 경로를 쓴다(형식 · 묶음 이름이 서로 같다). 콘텐츠 뿌리 묶기와 함께 옮기고, 도메인 수집 · 게임 이름 상수 · 게임 프리셋의 팩 루트를 목록으로 바꾸고, 린트가 같은 모양을 지킨다.
- DLC 남은 몫: 스토어 SDK 의 소유 조회(그전까지 배포본은 DLC 를 붙이지 않는다, 견본 AppID 는 자리표시), 본편에 없는 셰이더 변형을 쓰는 DLC, 씬을 싣는 DLC 의 항상 담기 규칙 · 청크 나누기, 전용 서버의 DLC 마운트, 출시한 본편 빌드 기록과의 비교.
- Linux ARM64 서버를 지원한다(사용자 결정 2026-12-24, 사용자에게 장비가 있다. GPU 는 없으므로 전용 서버만 대상이고, 쿠킹처럼 GPU · x64 전용 도구가 드는 단계는 x64 에서 해 결과만 가져간다): 트리플릿 · LLVM 도구 · 서버 프리셋 · 컨테이너를 잇고, 실기에서 빌드 · 단위 테스트 · 서버 기동 · x64 기록 리플레이 대조를 돌린다.
- automation 배속(실행기 배속은 main 에 있다): 손으로 적은 배율을 옮긴 `w-timescale` dd63c10d3bb 병합 뒤 1 배속과 8 배속의 판정을 대조한다.
- 시나리오 실행 시간을 줄인다(사용자 지시 2026-12-24): 단계별 시간을 재서 느린 것부터 고치고, 긴 고정 진행은 조건 대기로 바꾸고 작은 시나리오는 모은다. 게임 걸음(프레임 시간)은 그대로 둔다.
- 시나리오 전수 점검(사용자 지시 2026-12-25): 코드의 기능(키트 · 런타임 · 엔진 · 에디터 · 온라인)과 사용자가 요청한 기능 목록을 대조해, 누락됐다가 넣은 기능까지 결과를 `Expect` 로 단언하는 시나리오가 있게 한다. 파일만 있고 단언이 없으면 없는 것으로 친다. 구현이 없는 요청 기능은 구현한다. `Source/Core` · `Source/Foundation`(리플렉션) · `Source/Dev` · `Source/Host/App` · `Source/Programs` 도 대조한다(사용자 지적 2026-12-25). 화면이 없는 층은 시나리오 대신 결과를 단언하는 단위 테스트 · 벤치로 본다.
- 기능에 맞는 에디터 플러그인(사용자 지적 2026-12-25): 키트 · 런타임 · 엔진 기능마다 데이터를 만들고 고치고 보는 에디터 도구가 있는지 대조해 빠진 것을 만든다(상용 엔진이 그 일에 전용 에디터를 두는 것을 기준으로 한다). 지금 키트의 에디터 플러그인은 `NetSequence` · `Admin` · `Housing` · `ThemePark` · `RealTimeStrategy` 5 개다. 만든 도구는 에디터 시나리오로 단언한다.
- 부하 테스트 개편(사용자 지시 2026-12-25, 성능 최적화와 결함 찾기 겸용): 공통 틀 하나로 규모 두 단계 이상(N · 4N)의 증가율, 도중 생성 · 삭제 반복, 여러 시스템을 겹친 장면, 로그 오류 · 메모리 증가 · 종료 누수 판정을 둔다. 검증 층 · 교착 탐지는 시간 측정과 다른 실행으로 돌린다. 대조에서 비용이 개체 수에 따라 느는 기능을 모두 담고, 잰 값으로 고친 뒤 다시 잰다.
- 보류(사용자 지시 2026-12-22): `REFLECT_CONTAINER` 삭제 여부.

## 00-1. 병합 대기 갈래(main 에 들어가면 그 줄을 지운다)

- 배틀로얄 정조준 · 숨 참기(`w-brads`, 머리 34249b8a37c): 검토 지적 반영, 병합 담당에게 넘김. 컴파일 전. 균형이 바뀌어 통합에서 배틀로얄 시나리오를 모두 돌린다. 병합 뒤 정조준 줄을 지운다.
- 콘텐츠 안쪽 정리(`w-contentin`): 미니게임 폴더 이름 = 묶음 이름 등 콘텐츠 배치. 병합 도구 결함을 고치는 중. 차례는 `w-scenfill-*` · `w-hardcode` 다음.
- 입력 맵 합치기(`w-inputmaps`, `w-contentin` 위): 공통 맵 21 개 → `common.input.xml` 하나.
- 오버월드 선택지 화면(`w-overworld`, `w-contentin` 위): 검토 필수 7 건을 고쳐 머리 d6a6bd80e7e. `w-contentin` 병합을 기다린다.
- DLC 팩 쿠킹(`w-dlc`, `w-contentin` 위): 검토 필수 2 건을 고쳐 머리 1cc07ed58d0. `w-contentin` 병합을 기다린다.
- 미니게임 정의를 팩마다 XML 하나로(`w-minigames`, `w-contentin` 위): 정의 69 개를 `hub.minigames.xml` · `dev.minigames.xml` 로 옮김. 검토 필수 2 건을 고쳐 머리 3ca6fd784bc, `w-contentin` 병합을 기다린다(`contentin_move/kinds.py` 를 먼저 돌린다). `w-scenfill-s36` · `s45` 를 합친 뒤 옮김 스크립트를 다시 돌린다.
- 에디터 3D 렌더 썸네일 · 미리보기 하늘과 도형 고르기(`w-thumb3d`): 검토 필수 4 건을 고치는 중. 통합 때 캡처를 눈으로 보고 `content_thumbnails` 시간을 잰다.
- 글꼴 · 아이콘 들이기(`w-fonts`, 머리 dda693e1b3d): Pretendard · IconPark, Kenney 글꼴 삭제. 검토 지적을 고쳐 병합 중. 통합 때 골든을 다시 기록한다.
- 범위 형식 정리(`w-scopes`, 머리 b8e9a4e780c): `ShardedCounter` 삭제, `ConsumerLock.h` 합침, `SeqlockCell` 유지, 한 곳짜리 `Scoped…` 를 `ScopeExit` 로. 검토를 통과해 병합 중.
- 자체 형식과 `std::` 혼용 정리(`w-stdmix`, 머리 98f3dfdae61): 약 880 곳과 `cpp-style` 린트. 검토 지적을 고쳐 병합 중. `w-cppconv` 와 합치면 `_facilityOwner` 를 `경로|종류` 꼴로 더해야 한다.
- 형식 · 파일 이름 개편(`w-typenames`, 734 파일): `PassKeyAccess` · `…AutoRegister` · `MessageBroker` · `PathUtil` · `AsyncLoadResult` · `ConsumerOwnership` 등. 검토 필수 2 건을 고치는 중. 코드 갈래 가운데 맨 뒤에 합치고 `rename-symbol --reapply` 를 돌린다.
- 린트 시간 개편(`w-linttime`, 머리 79fdc301e8a): 색인을 sqlite 하나로. 검토 지적을 고쳐 병합 중.
- 빠진 시나리오(`w-scenfill-s1` · `s2` · `s36` · `s45` · `s7`): 검토 지적을 고쳐 병합 중(합치는 차례 s1 → s7 → s36 → s2 → s45). `s2` 6 개 · `s36` 11 개는 실행 값을 알아야 해 남았다.
- 데이터 접근 · 이름 하드코딩(`w-hardcode`, 머리 94ff6c6db70): 검토 지적 반영, 병합 담당에게 넘김. 컴파일 전이고, 데이터의 이름이 틀리면 시작 · 로드가 실패하는 모드가 늘었다. `StatBlock` 을 변수에 담아 읽는 이름(JRPGParty · TrampolineArena)은 남았다.
- 리눅스 빌드 고침(`w-linuxbuild`): WSL 빌드 · 단위 테스트 중.
- w-accessors 6ea546761a6: 검토 지적 반영, 병합 담당에게 넘김. 컴파일 확인 전. 예외 표는 16줄 남음.
- w-plugins f0695507ad6: 검토 지적을 고쳐 병합 중. 남은 몫은 순위표 · 매칭 규칙 검증, 스프라이트 라이브러리 창, 렌즈 플레어 · 진동 미리보기, 전리품 · 스폰 · 거점 그림 보기, 머티리얼 그래프 노드 · 문화권 표 로더.
- w-arm64 56dc1fcaee7: 검토 지적 반영, 병합 담당에게 넘김. main 과 네 파일 충돌. ARM64 실기 확인이 남아 ARM 서버 줄은 지우지 않는다.
- 폴링 거절 보강(`w-hookpoll`, 머리 0f615e37732): 병합 대기. `sleep N` 만 따로 부르고 다음 호출에서 읽는 꼴, `bash -c` 안의 명령은 못 잡는다.
- `imported` · 해시 이름 제거(`w-flatimport`, 머리 d0eb16c7361): 검토 지적 반영, 병합 담당에게 넘김. `w-contentin` 뒤에 합치고 재임포트로 스탬프 말고 바뀌는 파일 · 골든 · 팩 쿠킹을 본다. `.partfit.xml` 은 21 → 7 개(옷 종류마다 하나)로 모았다.
- 낚시 판정 합치기(`w-fishing`, 머리 60491d87e15): 검토 승인, 병합 중. 통합에서 `harvest_valley_gather` · `sea_voyage/deck` 시나리오를 돌린다. 병합 뒤 젤다 · GTA3 줄의 낚시 문장과 다음 줄의 `w-fishing` 언급을 지운다.
- 남의 cpp 에 든 멤버 옮기기(`w-onecpp`, 머리 6770184e6ec): 병합 대기. NEXT 의 나머지 대상은 12-25 커밋으로 이미 cpp 하나였고, 병합 뒤 그 줄을 지운다.
- 액션 플랫포머 대시 · 세로 입력 · 한 방향 발판(`w-dashinput`, 머리 e9c982052e4): 검토 지적을 고쳐 병합 중. 시나리오 거리 문턱은 계산값이라 통합에서 돌려 본다.
- 항해 CPU 항적 옮기기(`w-wake`, 머리 9f73a21d9a3): 검토 지적 반영(DX11 · GL · WebGPU 항적 · 키트 스냅숏 보간), 병합 담당에게 넘김. 통합에서 `testbed/water_wake` 를 모든 백엔드로, 항적 모양을 옛 그림과 견준다. 병합 뒤 항해 항적 문장만 지운다.
- 규약위반 정리(`w-cppconv`, 머리 fb060c230a0, 785 파일): 검토 지적 반영, 병합 담당에게 넘김. 컴파일 전. main 과 36 파일이 충돌하고, 병합 뒤 그 NEXT 줄을 지운다. 자유 함수 예외 124 곳은 `CppStyle.json` 의 `_freeFunction` 에 까닭이 있다.
- 레이드 협동의 픽업 결함 둘(`w-raidcoop`, 머리 d5d299d12b1): 검토 지적 반영, 병합 담당에게 넘김. 사람 협동 복제는 이미 main 에 있었다. 병합 뒤 "히어로 슈터 나머지" 줄을 지운다.
- 렌더 기법 넷(`w-rendertech`, 머리 7dfffd6dba3): 반투명 순서 무관 · VSM/ESM · 실시간 반사 프로브 · MSAA, 기본 끔. 검토 중. 컴파일 전이고 main 과 다섯 파일이 충돌한다. 통합에서 셰이더를 다시 굽고 새 골든을 뜬다. 병합 뒤 "기법 넷" 줄을 지운다.
- 미니게임 공통 선행(`w-minicommon`, 머리 b29b9ae70d4): 검토 지적 반영, 병합 담당에게 넘김. 컴파일 전. `w-contentin` · `w-minigames` 와 `ActionPlatformerCatalog.cpp` 가 충돌한다.

## 0. 1 ms 측정(큰 것부터, 전후 값을 적는다)

- 1 ms 에 가깝거나 넘는 구간을 줄일 수 있는 만큼 줄인다(Release · D3D12, load 시나리오, 2026-12-23 재측정):
  - `GT.Scene.serviceJob.SceneNavigationSubsystem` 3.2 ms · 그 안의 `GT.Navigation.waitCrowd` 2.8 ms(`nav_crowd`)
  - `GT.Editor.publishDrawSnapshot` 2.5 ms · `GT.Editor.step.panels` 1.1 ms(`panels`, 규모 20)
  - `GT.Physics.moveCharacters` 2.3 ms(`character_move`, 개수 비례, 감시)
  - `GT.Animation.evaluate` 1.8 ms(`townsfolk`) · 1.4 ms(`appearance_churn` 50 명)
  - `RT.Packet.submitGraph` 1.4 ~ 1.7 ms(안쪽 스코프로 나눠 본다)
  - `RT.PrepareHook`: 지난 값 1.9 ms. 이번 load 보고에는 없어 어느 실행에서 도는지부터 본다(에디터 실행)
  - `CharacterAppearanceComponent` 틱: 지난 값 6.7 ms CPU 합(400 명)을 같은 조건으로 다시 잰다
- load 시나리오가 밟지 않는 게임플레이 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- `TickDispatchOrderBench` 를 벤치를 더한 커밋과 풀 칸 순서를 바꾼 뒤에서 돌려 전 · 후를 잰다.
- 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다.
- `ui_widgets` 의 `Job.UI.Paint`(분할 전 2.15 ms)를 다시 잰다.

## 1. 통합 빌드에서 할 일(메인 폴더)

시나리오는 `App -scenario=<Content 기준 경로> -unattended -scenario-keep-going`(`engine/automation/editor/` 는 `-EnableEditor`)로 돌리고, 아래 짧은 이름은 `game/testbed/automation/<이름>.scenario.xml` 이다.

- 생성물 · 골든을 다시 뜨는 큰 통합을 `preflight` 차례로 한다. sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터 골든은 `py -3 -m Scripts golden-review` 로 보고 `regen-goldens <체인>` 으로 함께 다시 뜬다. `engine/automation/editor/flowterrain` 의 카메라가 바뀌었는지 본다.
- 처음 확인할 것: `linux-verify` 의 TestNetTransport(epoll) · 응답 형식 복사 불가(Linux 전용 TU) · 대소문자만 다른 include · dzn 체인 `RHI.PipelineFeatureMissing`. `cmake --build --preset Android-Release` 의 Android 전용 TU. `passvisibility` · `vfxgpumeshslots` 를 `-scenario-backends=dx11 -rhi-validation` 으로 돌려 RAW → BUFFER_STRUCTURED 되읽기 복사. `load/locomotion2d` 가 8 명을 그리는지.
- 그림을 본다: `camerashake`, 메시 모디파이어 노이즈(`engine/automation/editor/meshmodifiers`), RigIK 방향 -q(`engine/automation/editor/rigdebugpanel` · `kaykitrig`), TAA(`taalinegrid`) · 구름 기록 칸(`skyclouds`), 픽셀 마을 `walk_Down`(`pixeltown_slice`). `-gv_transientAliasing=0` 을 붙여 비교해 TAA 출력의 앨리어싱 제외를 지울지 정한다.
- 웹 · Android 링크를 `cmake --preset Web-Release`(`Android-Release`) 뒤 `cmake --build --preset` 으로 본다.
- 네 백엔드 체인을 `-scenario-backends=all -rhi-validation` 으로 돌리고 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 0 을 본다.
- 데스크톱 WebGPU(Dawn) 로 시나리오 체인과 `py -3 -m Scripts web-package-check` 를 돌려 PSO 생성 오류(`WebGPU.ShaderBindingUnreadable` · `WebGPU.StorageTexelFormatUnknown` · `WebGPU.StageBindingMismatch`)와 바인드 그룹 · 동적 오프셋 검증 오류가 0 인지 본다. 그룹 0 을 명시 레이아웃 · 동적 오프셋으로 바꿨다.
- vector 복사를 잰다: `Ninja-Release-NoChecks` 빌드에서 `App --test --test-run-disabled --test-filter=ContainerBenchTest.*` 를 5 번 돌려 줄마다 중앙값을 본다(잡음 10 %). `VectorCopyCost` 의 vector<uint32> 65536 복사가 STL 보다 느리면(지난 값 8.5M 대 6.1M ns/1000) 환경 변수 `MIMALLOC_PURGE_DELAY=-1`(되돌림 끔, mimalloc 3.5.3 기본 1000 ms)을 주고 다시 잰다. 그래서 빨라지면 해제 뒤 새 블록의 첫 쓰기 페이지 폴트가 원인이니 되돌림 지연을 기동 설정으로 둔다. `SmallVectorCopyCost` 가 STL 보다 느리면 small_vector size · capacity 를 4 바이트로 좁힌다(좁히는 변환 약 50 곳, 빌드하며).
- 쓰기 입구 비용을 잰다: `App -scenario=engine/automation/editor/saveroundtripcatalog.scenario.xml -EnableEditor -unattended` 를 Tracy(또는 VS 성능 프로파일러 샘플링)로 떠서 `FileWriteTarget::open`(쓰기마다 폴더 핸들 열기 + 실제 경로 읽기)과 `AutomationScratchWorkspace` 의 `allowWrite`(`canReach` · `isUnder` 의 `resolveRealPath` 최대 4 번) 몫을 본다. 걸리면 지킬 뿌리의 실제 경로를 쓰기 문을 세울 때 한 번 잡는다(쓰기 문 서명을 상태를 쥐는 델리게이트로).
- `py -3 -m Scripts server-image` 를 돌린다.
- `App -renderdoc` 로 뜬 dx12 · vk 캡처(`<DevCommand line="renderdoc.capture"/>`, `-unattended` 없이)에 `py -3 -m Scripts render-doc-inspect --png` 를 돌려 패스 트리 · 마지막 드로우 그림이 나오는지 본다(처음 띄울 때 qrenderdoc 분석 동의 창에 한 번 답한다).
- 임포트 산출물을 Content 로 옮긴 뒤(커밋 05a813673e) 남은 확인: 에디터 콘텐츠 브라우저 시나리오(`contentbrowser` · `savedsearch` · `placement` · `flowedit` · `selectionsync` — `content.open game/testbed/models`)를 돌린다. 이어서 `App --gather-text` 결과를 커밋한다.
- 슈터 적 풀링: `shooter3d_enemydeath` · `shooter3d_dismemberment` · `shooter3d_effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지 본다.
- `impostorforest` 여유(9.1 %/10 %)가 `-scenario-backends=all` 에서 남는지 보고, 판 자기 그림자 PDO 를 머티리얼 훅으로 넣는다(`impostor.hlsl` 은 깊이를 내지 않는다).
- 모듈 관리를 본다: `cmake --preset Ninja-Release` 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간. `Linux-Fuzz` 빌드 뒤 `ctest --test-dir build/Linux-Fuzz -R Fuzz.SaveHeader.Smoke`. `Ninja-Release-Server` 의 Server 를 `-gv_serverStartPaused=1` 로 띄워 개발 콘솔. `module.reload SWGame` 뒤 로그 `GameHostLoop.GameObjectStateRestored`.
- 리로드 · 캡처 음성 테스트를 돌린다: `ctest --test-dir build/Ninja-Release -R "Scenario.hub.desktop.editor.playreload|Scenario.engine.negative.capturewindowminimized"` 와 단위 테스트 `-test-filter=AutomationHotReloadStepsTest.*`. playreload 는 판 probe-foreign 이 리로드 준비에서 지고(`ModuleTypeRegistry.GlobalVariableBelongsModule` 2 번) 판 101 로 계속 도는지, 캡처는 이유 글 `the window is not in front` 로 통과하는지 본다.
- 개발 기능 DLL 리로드: `App -scenario=engine/automation/devfeaturereload.scenario.xml -unattended` 가 지나는지(`DevFeature_RHIValidation` 을 다시 올린 뒤 `RHI.BindlessValidatorLayers` 1) 보고, 웹 · Android 개발(정적 링크)에서 같은 기능이 엔진이 선 뒤에 붙는지(`DevFeature.Attached` 1, 오류 `DevToolsHostSubsystem.DevFeatureRegistryMissing` 없음) 본다.
- RHI 검증 겹 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 세 판으로 견준다. (2) 지금(검증 겹이 붙고 수준 Off), (3) (2) 에 `-gv_validateBindlessIndex=DeadIndex`, (4) `Source/Dev/Features/RHIValidation/DevFeature_RHIValidation.module.json` 의 `_bEnabledByDefault` 를 false 로 두고 다시 configure 한 판(겹 없음). (2) 와 (4) 의 차이가 잡음(약 10 %)을 넘으면 `BindlessIndexCheckSite::isEnabled` 를 바인드 묶음 밖으로 올린다.
- `py -3 -m Scripts import-assets --textures` · `--models` 로 산출물(`pixel_gallery` 텍스처, 놀이공원 손님 메시 · 손님 · RTS 임포스터 아틀라스, 사슴 · 늑대)을 만들어 커밋한다.
- `wild_west_heist` · `wild_west_ecology` · `wild_west_wildlife` · `voxel_craft_island` 시나리오를 돌리고 사슴 · 늑대의 방향 · 크기 · 색을 본다.
- 후처리 머티리얼 없는 씬 · 대신/뒤 머티리얼 · HDR(FSR 유무) · `screen_rotation` 캡처 · 렌더 텍스처 뷰를 돌린다.
- 포워드 계열 · `lane_battle` ridge · `meadow_village_housing` 의 house 4 개 골든을 다시 뜬다.

## 4. 리플레이

- 다른 CRT(MSVC · glibc) 수학 확인: Windows 에서 기록한 `.swreplay` 를 Linux(WSL) 에서 재생해 끝까지 갈라지지 않는지 본다(같은 기계의 워커 수 · 키 복원은 `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 가 본다). ARM 기기 대조는 8 절 실기기 몫이다.

## 7. Linux

- 리눅스에서만 드러나는 빌드 결함을 Windows 에서 먼저 막는다(사용자 지적 2026-12-26, 같은 모양이 되풀이된다): `FUNCTION` · `PROPERTY` 앞뒤의 `[[nodiscard]]` 순서는 커밋 린트로, 유니티 빌드가 가리는 빠진 include 는 유니티를 끈 컴파일을 통합에 넣는 비용을 재서 정한다. `w-linuxbuild` 병합 뒤.
- `.linux` 골든을 다시 뜬다(빈 장면까지 거의 모두 100 % 차이, 기록 없는 골든 30 개 남짓). WSL D3D12 드라이버가 바뀐 뒤 GL 체인 editor.flowterrain 이 `libd3d12core.so` 안에서 죽는 것도 본다.
- `linux-verify` 를 돌리고 진 것을 고친다: sequencercuts · sequencerkeys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), themepark 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), `editor.screenrectview`(사진 앞 대기를 정착 조건으로). `scenario_bisect.py --golden-coverage` 로 빈 골든을 채운다. Android · Linux · Web 오디오 백엔드 3 TU 의 include, ATSPI, PlatformFileUtil, autoplay cctv `.vk.linux` 골든을 본다.
- 흔들리는 게임 골든은 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 커밋 본문에 적고 원인을 고친다.

## 8. 플랫폼 · 실기기

- Web-Shipping → `py -3 -m Scripts web-package-check`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started` · 프리패스 포워드 팩 파이프라인), 입력 시나리오 `game/testbed/automation/web/dominput`, 링 컨테이너.
- `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번 돌린다.
- Android 실기기: `CookAssets` → `py -3 -m Scripts build-package --platform Android --skip-build` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합(P-4 [14]). `adb reverse` + `-fileserve` 기동.
- 실장치에서 Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯을 본다.
- 원장 경로 부하(O-12 [30]): PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Hub.external.json`)를 돌려 재시도 · busy · 버린 도착 수를 본다(종료 코드 5 는 재화 보존 깨짐).

## 사용자에게 받을 것

- 에셋(받으면 쓰는 파일만 `Content/common/raw/<종류>/<출처>/<묶음>/` 에 넣고 `credits.md` 에 올린다. 목록은 `Content/common/resource/asset_sources.md`): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
- 확률 상품의 연령 검사: 연령 기록이 기기에만 있어 클라이언트에서만 한다. 서버가 거절하려면 연령 정보를 서버에 모아야 한다(개인정보) — 모을지 정해 주면 구현한다.
- 캐시 상점의 실제 결제 연동: 구현 전에 사용자에게 묻는다(지금은 개발 다리 "dev").
- 한 줄짜리 파일을 없앤다(사용자 지시 2026-12-26): 공유 머티리얼만 가리키는 슬롯 파일 168 개는 슬롯 표를 모델 쪽 한 곳에 두어 없애고(손 데이터의 슬롯 주소가 지문 변경에 깨지지 않게), 내용이 겹치는 `.partfit.xml` 21 개는 캐릭터 묶음마다 하나로 모은다.
- `Scripts` 는 파일 하나에 명령 · 규칙 하나를 두는 제약을 없애고 주제별 파일로 모은다(사용자 지시 2026-12-26, 설계 `LT-wt/notes/session-20261225b/reports/plan_scripts.md` 의 278 개를 다시 잡는다). 스크립트만 읽는 데이터(`Config/Lint/`, `Config/Verify/`, `LayerGrid.toml`, `FormatSnapshot.json` 가운데 C++ · CMake 가 읽지 않는 것)는 `Scripts/` 아래로 옮긴다. 함께 린트 · 훅 시간을 재고 줄인다(사용자 지시 2026-12-26): 병합 커밋에서 `comment-refs` 4.5 초 · `python-style` 4 초, 규칙 예산 50 ms. 훅 호출은 최솟값 139 ms · p95 701 ms(예산 50 ms).
