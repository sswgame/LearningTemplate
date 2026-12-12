# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결(2026-12-06)

- w-integ(w-namespace · w-notes 병합 끝)를 메인 폴더에서 처음 검증한다: CMake 다시 구성, 옛 DevFeature DLL 지우기, `MatchState` · `CoasterTrain` 상태 바이트 단위 테스트를 먼저 돌린다. w-notes 의 이어 돌기 설계(`verify_record`)는 실제 preflight 로 한 번도 돌리지 않았다.
- `AsyncBufferReadback::onGPUCompletion`(Source/Engine/Graphics/RHI/AsyncBufferReadback.cpp)이 `_pDevice->isDeviceLost()` 가 참이면 `AsyncBufferReadback.FailedReadBackSlot` 경고를 내지 않게 한다(손실은 `RHI.DeviceLost` 가 이미 알렸다). 그 뒤 `devicerecreate` · `devicelost` 시나리오의 같은 id `AllowLog`(임시 우회, c28e2243be · e572d822bf)를 지운다.
- `Net.loginConnect.mmo` 가 3 번 중 1 번 졌다(77d2637899, `hub_north` frame 26 에서 원격 폰이 씬에서 사라져 `Hub.RemotePawnFloor` 가 1 → 0). 원인을 못 잡았다. `verify-history flaky` 로 흔들림인지 보고, 흔들림이면 원격 폰 생성 · 제거 시점의 넷 복제를 조사한다.
- w-fwddecl(13 커밋)을 w-integ 에 병합한다. 충돌 파일 37개(`Source` 헤더의 include ↔ 전방 선언)는 w-integ 쪽을 취하고 린트 `cpp-style` 규칙 28 이 내는 목록으로 전방 선언을 다시 적용한다. 병합하면 워크트리를 바로 지운다.
- 값 멤버 표시를 `PROPERTY( ... )` 하나로 모은다: `SW_TRANSIENT` → `PROPERTY( Transient )`, `SW_CODEC_STATE` 제거. 새 표지 매크로를 더하지 않는다는 규칙을 `docs/agents` 에 적는다.
- 손으로 쓴 `AbsolutePath`(100) · `AssetID`(84) · `Duration`(26) 전방 선언을 공용 전방 선언 헤더 하나로 모은다.
- cmake 정리: `WindowsToolPaths.cmake`(lib.exe · mt.exe 탐색)와 `FindLlvmBin.cmake` · `DetectToolchain.cmake` 의 도구 탐색을 `Scripts/environment_setup` 의 `toolchain_config.json` 으로 모으고, `ExcludedSources.cmake` 의 `sw_read_source_folder_table`(표 대 폴더 검사)을 린트 규칙으로 옮긴다. 메인 폴더 configure 로만 검증된다.
- `deploy/dashboards/server-overview.json` 을 지운다(참조 없음). `AssetLibrary/`(3.1GB, 추적 안 함)는 지울지 repo 밖으로 옮길지 사용자 결정이 필요하다.
- 단일화 · 결함 남은 몫(병합 담당이 묶음마다 줄인다):
  - 한 프로세스에 엔진이 여럿이면 오브젝트 이름 몫의 합이 풀 상한을 넘을 수 있다(풀은 프로세스 하나). 되돌리기 스냅샷마다 XML 을 한 번 직렬화하는 비용을 잰다. `AppearanceSelection` 을 반사 형식으로 옮겨 칸 셈 대신 직렬화 크기로 센다.
  - 자동 저장: `migrate-saved-leftovers` 는 모든 개발 기계에서 한 번 돌린 뒤 지운다.
  - `VisemeTrack::makePathForAudio`(VisemeTrack.cpp:427)가 `/voice/` 글자로 립싱크 원본을 고르고 산출물 자리를 확장자 바꾸기로 손으로 짓는다 → 정본 `AssetIdentityRules::makeOutputID`(정체성 규칙의 팩 포함 원본 줄이 고른다). Animation 층이 규칙 표(`getProjectRules`)를 부를 수 있는지 층 표와 대조한 뒤 옮긴다.
  - `NetSessionSubsystem` 에셋 다이제스트가 raw 도메인도 보낸다 — 런타임이 읽지 않는 raw 는 뺀다. Cooked 정책 개발 실행은 raw/… 를 못 읽는다(임포트 원본을 읽는 개발 도구가 그 정책에서 도는지 대조).
  - 설정 참조 검사: 도메인 기준 패턴(PackConfig `_split._listChunkRule._listPattern`)은 모든 도메인에 닿아 한 도메인의 옮기기로 고치지 않는다(지금 비었다). 에디터 옮기기 미리보기(`planAssetMoves`)의 바깥 참조 도메인 묶음에 설정 파일이 들지 않는다(고칠 목록에는 든다). 파이썬 있음 집합에 공유 저장소(`_store`) 산출물이 없다(.meta 산출물 표 밖 — 저장소만 가리키는 패턴은 C++ 는 통과, 파이썬은 건다). 쓰는 자리 칸(`_listWriteTargetField`)이 이름 표다 → 리플렉션 메타데이터(PROPERTY 인자 → 파서 표).
  - 팩 목록: `ContentPackList::loadCached` 가 목록을 값으로 돌려줘 부를 때마다 복사한다(측정에서 걸리면 `shared_ptr<const>`). 미룬 청크 팩(PackChunkLoader)에 매니페스트가 들면 기동 검사(`AssetManager.GamePackListNotMounted`)가 읽지 못한다(청크 나누기 규칙이 매니페스트를 빼는지 통합 쿠킹에서 본다). 옮긴 데이터 줄의 owner 는 미니게임 이름 그대로다(팩 하나에 미니게임 여럿, kitdemos 4 · shooter3d 6). 데이터 표 목록이 파일 이름만 보여 두 팩의 같은 이름(quests.xml)을 가르지 못한다. 콘텐츠 브라우저 CaptureEditorUI 골든이 있으면 게임 루트가 늘어 다시 찍는다. 선언 표 종류(tags · flags)를 목록 전체 찾기(`ContentPackList::findKind`)로 물으면 허브 · common 두 팩이라 오류다(지금 그렇게 묻는 곳은 없다). TextureImportConfig 패턴은 산출물 이름에만 맞는 것이 있어(avatarsample_d) 빈 패턴 검사를 켤 수 없다(산출물 색인으로 판정하는 검사가 생기면 켠다).
- Content 배치 재설계 남은 것(L7 이전 `migrate-content-layout` 뒤 — 게임마다 팩 `Content/game/<게임>/`, 허브 `game/hub` 가 게임 프리셋 팩 루트): ④ 옮긴 원본 149 개와 허브 정리가 옮긴 원본(testhead · avatarsample_d · vrm 텍스처 · valley 높이 · Space Kit 16)의 산출물은 1 절의 전체 다시 임포트가 만든다. ⑦ 이전 명령 `migrate-content-layout` 은 열린 작업 갈래가 모두 새 배치로 합쳐진 뒤 지운다(그 전에 git 이 추적하지 않는 빈 옛 playground 팩 폴더 트리도 지우게 한다 — 남은 빈 트리를 쿠커가 도메인으로 잡는다).
  - L1(w-d4-01) 남은 것: L2 — 임포터 · ImportedAssetStore · AssetImportDigestUtil(`syncOutputTable` 이 옛 배치 id 로 원본을 찾음, `/Content_Raw/` 표지 판정)을 새 자리 · `makeImportStampID` 로, TestImportedAssetStore id. L3 — PackCooker `readPackedIdentity` 는 `AssetIdentityRules::readIdentity` 사본(읽기 함수를 인자로 받는 한 형식), 팩 포함 원본 제외의 폴더 이름 판정, TestPackReachableSet · TestAnimationSet 의 `common/models/…`. D4-01 빠진 것 — `CookInput::_contentHash` 0 = 없음 표지(기록 판 올림), 임포트 장부 · 자동 저장 원본 해시가 읽기 실패를 0 으로 접음, 쿠커 이름 `CookerId` 열거 · `CookJobDesc` 생성자 비공개.
- 이름 판정 제거 물결 2 ~ 5(약 33 갈래): 2-1 Duration `PROPERTY(Units=)` 필수 · 2-2 머티리얼 텍스처 번호 · 채움 칸(셰이더 형식 아님 — 리플렉션이 typedef 를 버림, C++ 선언 표 + 매크로) · 2-3 텍스처 `.meta` kind(이름 제안 없음) · 2-4 `Bin/SourceTree.json` · 2-5 에셋 종류 판정 · 2-6 EnumInfo::tryParseText · 2-7 줄 키 표 · DevCommandReply 원격 트리 · 2-8 · 2-9 · 2-10 · 2-11 의도 트랙 kind(옛 기록은 끊고 다시 녹화) · 2-12 · 2-13 에디터 잠금 · 복구의 pid 이름(→ FileSession) · 3-1 자동화 단계 속성 · 3-2 동반 경로 · 3-3 쿠킹 범위 · 3-4 첨부 `_role` 필수 + 첨부 이름 형식(RenderPipelineAsset 대소문자 6 곳) · 3-5 ~ 3-10 · 3-11 `"_generated"` 표지(훅 정책 파일 바꿈 승인됨) · 4-1 AutomationTarget · 4-2 편집기 핸들 · 4-3 에셋 위치(Content 재설계와 합침) · 4-4 HandRead · 4-5 · 4-6 · 4-7 카탈로그 칸(`isGradientChannel` 포함) · 5-1 파서 계약 · 5-2 팩 priority/patchOf(낸 팩 없음, 호환 코드 없이). 계획 원문은 각 물결 착수 때 naming-rules 보고에서 다시 뽑는다.
- 결함 물결 5D · 6D(폴더를 하나씩 읽어 결함을 뽑고 고친다). 5D: `Engine/Scene`(SceneSubsystem · ObjectHash) · `Dev` · `Game/Framework/Client` 의 Ability · Flow(GameInstanceClient · TitleMenuComponent) · `Game/Samples/Hub` 의 Server 밖 · `Kits/Feature/Network` 의 NetMMO · NetDestruction · NetSimulation · NetSequence · NetPairedAnimation · `Kits/Feature/Online` 의 Account(인증 밖) · Admin · Chat · Economy · Leaderboard · LiveOps · Mailbox · Matchmaking · Social · ServerDirectory · Trade 의 TradeStoreLogic · 플러그인 편집기(CharacterEditor · GameplayTools · MeshModifiers 의 View) · `Runtime`(Base · Character · Gameplay · Online) · 장르 키트(Action · CardGame · Casual · Horror · RPG · Simulation · Strategy · World). 6D: `Dev` 의 단계 · 명령 · `Host`(ModuleManager · Server) · `Programs` · MeshModifiers 의 Model · `Runtime`(Base 의 SQL · Save · Trigger, Character/AI, Gameplay 의 Gimmick · Inventory · Interaction · Match, Online 의 예약 · 쓸기 · 보안) · `Game` 의 World.

## 0. 구조 개편(사용자 요청 2026-12-04)

목표: 최상위 `Core` · `Foundation` · `Engine` · `Game` · `Editor` · `Dev` · `Host` · `Programs` 가 두 축을 지킨다. 높이(Core → Foundation → Engine → Game → Host)와 종류(Runtime → Dev → Editor) 두 축이고, 한 칸은 높이 · 종류가 같거나 낮은 칸만 include 한다. 배포에는 Runtime 만 든다. Dev 기능은 배포에 들지 않는 DLL 로 두고 데코레이터 · 관찰자로 붙으며 핫 리로드된다(Web 은 정적 링크). 반사는 Foundation 위 모든 층이 쓴다. 단계마다 그 단계가 옮기는 파일의 이름(함수 · 변수 · 형식 · 매크로 · 설정 키)도 고친다.

다. 최상위 이동(폴더별 병렬)

라. 정적 등록 · 서브시스템 단일화
- 서브시스템 종류(여섯 이상)와 상향 호출 칸 다섯 벌(ObserverSlot 43 곳 · DelegateSlot 23 · MulticastDelegate 82 · SubscriptionList 115 · RegistrationSlot 19)을 정리한다. 모듈 오름 · 내림 알림 짝(`TypeRegistry::subscribeModuleTypesRegistered` · `subscribeModuleUnloading`)도 센다. 정본 등록 장치는 실행 중에 지은 항목과 문맥 포인터(`_pBoundFunc` · `_pContext`)를 받아야 한다.

바. 반사로 바꾸기(폴더별 병렬)
- `Source/Dev/Game` 의 `#include "Game/…"` 는 56 파일 230 줄이다(남은 것은 디버그 섹션 · 자동화 단계 · 인자를 손으로 읽는 명령 · 여러 형식을 훑는 감시 값). 이 수를 기준선으로 두어 늘지 않게 막는다.

## 1. 통합 빌드에서 할 일(메인 폴더)

시나리오는 `App -scenario=<Content 기준 경로> -unattended -scenario-keep-going`(`engine/automation/editor/` 는 `-EnableEditor`)로 돌리고, 아래 짧은 이름은 `game/testbed/automation/<이름>.scenario.xml` 이다.

- 생성물 · 골든을 다시 뜨는 큰 통합을 `preflight` 차례로 한다. sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터 골든은 `py -3 -m Scripts golden-review` 로 보고 `regen-goldens <체인>` 으로 함께 다시 뜬다. `engine/automation/editor/flowterrain` 의 카메라가 바뀌었는지 본다.
- 처음 확인할 것: `preflight` 의 TestNetTransport(IOCP). `linux-verify` 의 TestNetTransport(epoll) · 응답 형식 복사 불가(Linux 전용 TU) · 대소문자만 다른 include · dzn 체인 `RHI.PipelineFeatureMissing`. `cmake --build --preset Android-Release` 의 Android 전용 TU. `passvisibility` · `vfxgpumeshslots` 를 `-scenario-backends=dx11 -rhi-validation` 으로 돌려 RAW → BUFFER_STRUCTURED 되읽기 복사. `load/locomotion2d` 가 8 명을 그리는지.
- 그림을 본다: `camerashake`, 메시 모디파이어 노이즈(`engine/automation/editor/meshmodifiers`), RigIK 방향 -q(`engine/automation/editor/rigdebugpanel` · `kaykitrig`), TAA(`taalinegrid`) · 구름 기록 칸(`skyclouds`), 픽셀 마을 `walk_Down`(`pixeltown_slice`). `-gv_transientAliasing=0` 을 붙여 비교해 TAA 출력의 앨리어싱 제외를 지울지 정한다.
- 묶음을 돌린다: `py -3 -m Scripts login-connect-session mmo`(`match` · `respawn`) · `lockstep-session run` · `online-service-session run` · `telemetry-session run`. Server · Shipping 링크는 `bash Scripts/verify/preflight.sh --no-linux`, 웹 · Android 는 `cmake --preset Web-Release`(`Android-Release`) 뒤 `cmake --build --preset` 으로 본다.
- 네 백엔드 체인을 `-scenario-backends=all -rhi-validation` 으로 돌리고 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 0 을 본다.
- `App --cook-shaders -webgpu -cooked-dir=<폴더> -unattended` 로 vfx_simulate · mesh_morph · scene_voxelize 가 구워지는지 본다.
- 데스크톱 WebGPU(Dawn) 로 시나리오 체인과 `py -3 -m Scripts web-check` 를 돌려 PSO 생성 오류(`WebGPU.ShaderBindingUnreadable` · `WebGPU.StorageTexelFormatUnknown` · `WebGPU.StageBindingMismatch`)와 바인드 그룹 · 동적 오프셋 검증 오류가 0 인지 본다. 그룹 0 을 명시 레이아웃 · 동적 오프셋으로 바꿨다.
- vector 복사를 잰다: `Ninja-Release-NoChecks` 빌드에서 `App --test --test-run-disabled --test-filter=ContainerBenchTest.*` 를 5 번 돌려 줄마다 중앙값을 본다(잡음 10 %). `VectorCopyCost` 의 vector<uint32> 65536 복사가 STL 보다 느리면(지난 값 8.5M 대 6.1M ns/1000) 환경 변수 `MIMALLOC_PURGE_DELAY=-1`(되돌림 끔, mimalloc 3.5.3 기본 1000 ms)을 주고 다시 잰다. 그래서 빨라지면 해제 뒤 새 블록의 첫 쓰기 페이지 폴트가 원인이니 되돌림 지연을 기동 설정으로 둔다. `SmallVectorCopyCost` 가 STL 보다 느리면 small_vector size · capacity 를 4 바이트로 좁힌다(좁히는 변환 약 50 곳, 빌드하며).
- 쓰기 입구 비용을 잰다: `App -scenario=engine/automation/editor/saveroundtripcatalog.scenario.xml -EnableEditor -unattended` 를 Tracy(또는 VS 성능 프로파일러 샘플링)로 떠서 `FileWriteTarget::open`(쓰기마다 폴더 핸들 열기 + 실제 경로 읽기)과 `AutomationScratchWorkspace` 의 `allowWrite`(`canReach` · `isUnder` 의 `resolveRealPath` 최대 4 번) 몫을 본다. 걸리면 지킬 뿌리의 실제 경로를 쓰기 문을 세울 때 한 번 잡는다(쓰기 문 서명을 상태를 쥐는 델리게이트로).
- `ctest --test-dir build/Ninja-Release -R Pack.CookedContent` 를 돌리고 모든 쿠킹에서 `PackCookNoIdentity` 0 을 본다.
- `py -3 -m Scripts server-image` 를 돌린다.
- 임포트 산출물을 Content 로 옮긴다(w-onecontent 병합 뒤 한 번, 이 차례대로): ① 메인 폴더의 `Derived/` 를 통째로 지운다. ② `git lfs install` 을 확인한다(`.gitattributes` 가 Content 의 바이너리 산출물을 LFS 로 둔다). ③ `App --import-models --import-textures --import-heightfields -unattended` 를 돌린다(산출물 · `import.stamp` 와 원본 `.meta` 산출물 표를 함께 쓴다. 립싱크 트랙 · 옷차림 아틀라스도 `--import-models` 가 만든다). 손 에셋을 덮게 되는 원본은 임포트하지 않고 `AssetImportEntry.OverwriteTarget` 줄에 그 파일을 남긴다(FolderLayout §5). 그 손 파일을 `move-asset` 으로 비키거나 지운 뒤 ③ 을 다시 돌린다(사람이 돌리면 `py -3 -m Scripts import-assets` 가 목록을 보이고 덮을지 묻는다). ④ `App --check-models --check-textures --check-heightfields -unattended` 가 0 인지, `py -3 -m Scripts import-outputs` 가 어긋남 0 인지, `py -3 -m Scripts asset-ids` 가 결함 0 인지 본다. ⑤ Content 의 산출물 · `import.stamp` · 바뀐 원본 `.meta` 를 커밋한다(`git lfs ls-files` 로 .mesh · .dds 가 포인터인지 본다). ⑥ 쿠킹(`Pack.CookedContent`)과 에디터 콘텐츠 브라우저 시나리오(`contentbrowser` · `savedsearch` · `placement` · `flowedit` · `selectionsync` — `content.open game/testbed/models`)를 돌린다. 이어서 `App --gather-text` 결과를 커밋한다.
- 슈터 적 풀링: `shooter3d_enemydeath` · `shooter3d_dismemberment` · `shooter3d_effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지 본다.
- `impostorforest` 여유(9.1 %/10 %)가 `-scenario-backends=all` 에서 남는지 보고, 판 자기 그림자 PDO 를 머티리얼 훅으로 넣는다(`impostor.hlsl` 은 깊이를 내지 않는다).
- 모듈 관리를 본다: `cmake --preset Ninja-Release` 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간. `Linux-Fuzz` 빌드 뒤 `ctest --test-dir build/Linux-Fuzz -R Fuzz.SaveHeader.Smoke`. `Ninja-Release-Server` 의 Server 를 `-gv_serverStartPaused=1` 로 띄워 개발 콘솔. `module.reload SWGame` 뒤 로그 `GameHostLoop.SceneObjectStateRestored`.
- 리로드 · 캡처 음성 테스트를 돌린다: `ctest --test-dir build/Ninja-Release -R "Scenario.hub.desktop.editor.playreload|Scenario.engine.negative.capturewindowminimized"` 와 단위 테스트 `-test-filter=AutomationHotReloadStepsTest.*`. playreload 는 판 probe-foreign 이 리로드 준비에서 지고(`ModuleTypeRegistry.GlobalVariableBelongsModule` 2 번) 판 101 로 계속 도는지, 캡처는 이유 글 `the window is not in front` 로 통과하는지 본다.
- 병합한 트리에서 `py -3 -m Scripts tidy --out <파일>.json` 을 다시 돌려 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 가 0 인지 본다(w-tidy 는 메인 컴파일 DB 와 폴더 배치가 달라 TU 2929 개 가운데 1664 개를 열지 못했다).
- 개발 기능 DLL 리로드: `App -scenario=engine/automation/devfeaturereload.scenario.xml -unattended` 가 지나는지(`DevFeature_RHIValidation` 을 다시 올린 뒤 `RHI.BindlessValidatorLayers` 1) 보고, 웹 · Android 개발(정적 링크)에서 같은 기능이 엔진이 선 뒤에 붙는지(`DevFeature.Attached` 1, 오류 `DevToolsHostSubsystem.DevFeatureRegistryMissing` 없음) 본다.
- RHI 검증 겹 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 네 판으로 견준다. (1) 이 묶음 앞 커밋, (2) 이 묶음(검증 겹이 붙고 수준 Off), (3) (2) 에 `-gv_validateBindlessIndex=DeadIndex`, (4) `Source/Dev/Features/RHIValidation/DevFeature_RHIValidation.module.json` 의 `_bEnabledByDefault` 를 false 로 두고 다시 configure 한 판(겹 없음). (2) 와 (4) 의 차이가 잡음(약 10 %)을 넘으면 `BindlessIndexCheckSite::isEnabled` 를 바인드 묶음 밖으로 올린다.
- 캡처 창구 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 `d2f561d38f`(캡처가 렌더러 멤버 `FrameCapture`)와 `96f96408e6`(캡처가 `IFrameCapture` 창구 뒤, 개발 도구가 건다)에서 견준다. 사진이 없는 프레임은 뷰의 Present · Canvas 패스마다 가상 호출 `isPresentActive` 가 늘 뿐이라 잡음 안이어야 한다. 넘으면 `FrameRecorder::resolvePresentTarget` 이 프레임 앞에 한 번 읽어 둔 값을 쓰게 한다.

## 2. 결함 수정

- Task 메모리 태그 범위에서 만든 `TaskNodePool` 을 다른 스레드가 풀 때 `SW_CHECK_INDEX`(4/4)로 죽는다(테스트 목록 인덱스 · `ConcurrentQueue` · `InlineSuccessorList` · `MemoryProfiler` 태그 칸은 코드로 뺐다). Core 에서 "index N (size N)" 을 내는 해제 길 후보는 `DenseHashTable::eraseAt`(끝 · 낡은 반복자로 지우기)와 `vector::erase(position)` 다. 6f1ca6b516 의 태그 단언을 const `listShared` 로 되살린 실행에서 스택을 받아 고친다.

## 3. 단일화

- 통합 빌드 뒤 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다.
- 자동 플레이 조종 동기화 4 벌과 뷰 동기화 모델 셋을 하나로 모은다.
- 개발 명령 인자 개수 검사(`invalidArguments()` 266 곳 / 93 파일)를 사용법 글에서 최소 · 최대를 구해 `DevCommandRegistrySubsystem::run` 입구에서 한 번 하게 한다.
- 그래프 문서 기반(`EditorGraphDocumentPanelBase`)을 쓰지 않는 그래프 편집기 2 개를 옮긴다: `MaterialGraphPanel`(미리보기 패널 파생이라 두 기반이 `EditorDocumentPanel` 에서 겹친다. 미리보기를 멤버로 내리거나 미리보기 기반에 그래프 캔버스를 더한다), `GimmickGraphPanel`(문서 패널이 아니다. 문서로 열 대상부터 정한다).
- 서버 HTTP 프로토콜 엔진 `HTTPClient`(1.1) · `HTTP2Client` 를 ALPN 으로 고르는 클라이언트 하나로 모은다.
- Source 의 sleep 폴링 루프 25 곳을 조건 변수 · 이벤트 · 완료 알림으로 바꾼다(일부러 쉬는 15 곳 — 재시도 · 물러나기 · 틱 · 프레임 맞춤 · 고장 흉내 — 은 남긴다): Core `PosixProcess.cpp` 624 · 761, `WindowsProcess.cpp` 852, `WindowsCrashHandlerProcessHook.cpp` 260(`s_hReportFinished` 가 있다) / Dev `AutomationHangWatchdog.cpp` 207, `AutomationPerBackend.cpp` 798 / Editor `EditorNetPlaySessionSubsystem.cpp` 822 · `.h` 182 / Engine `OpenGLRHIDevice.cpp` 1136, `DebugChannel.cpp` 238 · 300 / Foundation `IOUringAsyncFileIOBackend.cpp` 266, `IocpAsyncFileIOBackend.cpp` 166, `NetEndpoint.cpp` 765, `INetTransport.cpp` 23 · 169, `IocpStreamTransport.cpp` 755 · 850 / Game `AccountTicketSubsystem.cpp` 118, `PasswordHashQueue.cpp` 189, `RESPCacheStore.cpp` 758, `LocalStoreChannel.cpp` 120, `LocalPlatformServices.cpp` 157, `ServiceStore.h` 574 / Programs `LoadBotLocalServer.cpp` 54.
- 서버 사이 공유 고정 창 카운터(캐시 INCR + TTL, `LoginLogic::recordAttemptInWindow`)를 `Runtime/Online/RateLimit/Server` 정본으로 올리고, 서버마다 따로 세는 파티 초대 한도(`PartyLobbyLogic` 의 `TokenBucketMap` 둘)가 쓰게 한다.
- `PackReachableSet.cpp:86` 의 `kListSeparators` 손 나누기를 `StringUtil::forEachToken` 으로 옮긴다.
- 통합 끝에서 새로 갈라 `PassConstant` → `EngineConstant` 개명, `rename-symbol --reapply --dry-run` 의 옛 이름 75 개 확인, HousingLayout 류 배치 제외 칸 찾기를 한다.
- Vulkan 핸들 소유 형식 `VulkanOwned<T>`(멤버 선언 순서로 해제)를 두고 손 해제 사슬 · `abandonReleases()` 두 번 부르기를 지운다.
- 같은 일 두 벌: 형상 `MergedMesh::merge` · 메시 `CharacterMeshUtil::mergeMeshes`(메시 수준 하나로), 리매핑 파일 형식 `<UserBindings>` · `DebugKeyActionsSubsystem` `<bind>`, 입력 맵 세 목록을 한 구조체로(G2), 2D · 3D 강체 컴포넌트 몸통(S11).
- 표에 없어 만들지 않은 공용 형식을 정한다: 컴파일 타임 형식 키(TaskValue), 씬 오브젝트 소멸 구독(id 키 서브시스템마다 덜어 내기), 정렬 · 겹침 없는 목록(PackChunkManifest), 강형 FileID · WideFileID, 정수 전역 변수 범위 선언, 빌드 타깃 열거, RHI 필수 · 선택 기능 표(`RHIRequiredFeature`, 다섯 백엔드), 상태 바이트 레이아웃 선언(쓰기 · 읽기를 한 선언에서), RHI 텍스처 한 변 상한 상수, WebGPU 콜백 userdata (장치 세대, 시리얼) 등록표.
- 태그 선택기 `DeclaredNameCombo<TagID>`(속성 칸 · CallInEditor 인자)를 이름순 납작한 목록에서 `TagRegistry` 의 부모 · 자식으로 접고 펴는 나무로 바꾼다(언리얼 GameplayTag 선택기). 플래그는 계층이 없어 목록 그대로 둔다.
- `PrimitiveRegistry::getAll` 을 `MeshComponent*` 로 바꿔 `SceneVoxelizer` 의 `static_cast` 를 지운다. 레지스트리 버퍼 표 키를 열거자로 바꿔 `getEngineStructuredBufferKey` 의 `g_` 떼기를 지운다.
- 렌더 이름 칸을 `hashed_string` 으로: 패스 이름(`RenderGraphPassDesc::_name`)과 프레임 그래프 자원 이름 칸 넷(`_name` · `_listIndirectArgs` · `_listCopySource` · `_listCopyDestination`).
- Windows 핸들을 손으로 닫는 곳(`CloseHandle` 8 파일 33 곳)을 `ScopedWindowsHandle` 로 옮긴다(이동 지원부터). `Engine::update` 가 받는 게임 시간을 `GameSeconds` 로.
- 문서 입구 깊이 256 과 자산별 깊이 상수 약 10 곳을 `ReadLimits` 로 옮긴다(가장 큰 자산을 재 XML · JSON 읽기 전체의 개수 · 바이트 상한부터 정한다).
- 조건식 컴파일 뒤 `forEachCall` 로 인자를 따로 대조하는 곳(`AssetTags::compileTest` · 지역 `compileExpr`)을 칸 형식으로 모은다(어트리뷰트 이름 등록표가 먼저 있어야 한다).

## 4. 리플레이

- 다른 CRT(MSVC · glibc) 수학 확인: Windows 에서 기록한 `.swreplay` 를 Linux(WSL) 에서 재생해 끝까지 갈라지지 않는지 본다(같은 기계의 워커 수 · 키 복원은 `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 가 본다). ARM 기기 대조는 8 절 실기기 몫이다.

## 7. Linux

- `.linux` 골든을 다시 뜬다(빈 장면까지 거의 모두 100 % 차이, 기록 없는 골든 30 개 남짓). WSL D3D12 드라이버가 바뀐 뒤 GL 체인 editor.flowterrain 이 `libd3d12core.so` 안에서 죽는 것도 본다.
- `linux-verify` 를 돌리고 진 것을 고친다: sequencercuts · sequencerkeys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), themepark 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), `editor.screenrectview`(사진 앞 대기를 정착 조건으로). `scenario_bisect.py --golden-coverage` 로 빈 골든을 채운다. Android · Linux · Web 오디오 백엔드 3 TU 의 include, ATSPI, PlatformFileUtil, autoplay cctv `.vk.linux` 골든을 본다.
- 흔들리는 게임 골든은 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 커밋 본문에 적고 원인을 고친다.

## 8. 플랫폼 · 실기기

- Web-Shipping → `py -3 -m Scripts web-check`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started` · 프리패스 포워드 팩 파이프라인), 입력 시나리오 `game/testbed/automation/web/dominput`, 링 컨테이너.
- `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번 돌린다.
- Android 실기기: `CookAssets` → `py -3 -m Scripts build-package --platform Android --skip-build` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합(P-4 [14]). `adb reverse` + `-fileserve` 기동.
- 실장치에서 Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯을 본다.
- 원장 경로 부하(O-12 [30]): PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Hub.external.json`)를 돌려 재시도 · busy · 버린 도착 수를 본다(종료 코드 5 는 재화 보존 깨짐).

## 9. 리소스

- Sprite Fusion 타일셋(CC0, `https://www.spritefusion.com/downloads/tilesets/<이름>.zip`), 1Bit Platformer(Kenney 원본), VFX 25 종(MIT, 시트로 굽기)을 받는다.
- 플레이스홀더 · 원시 도형 자리를 `-gv_screenshot` 으로 모아 CC0 팩으로 바꾼다.
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `Content_Raw/common/models/quaternius` 에 넣고 UBC 리타깃 상체 층을 만든다.

## 10. 에이전트 도구

- 손으로 쓴 현지화 표(editor.strings.xml · 번역 · po · tm)를 수집기 꼴(순서 · sourceHash)로 다시 쓰는 `Scripts` 명령을 둔다.
- 작업자 완료 보고에 셀 수 있는 일은 세는 명령과 "남은 / 전체" 를 적게 한다(`_subagentStart` 주입 글).
- 검증 시간을 줄인다(우선): `cpu` 의 ASan nogpu(`SanitizerCpuJob`)가 늘 `ctest -L nogpu` 전부를 돈다. `changed` 의 `select_unit_tests` · `make_unit_runs` 처럼 바뀐 파일이 닿는 단위 테스트만 ASan 프리셋으로 돌게 하고, 전부 도는 길은 `--full` 에만 남긴다. 단위 테스트가 `UnitTests.<i>` 몫으로 나뉘는 구조와 어떻게 맞추는지 먼저 정한다.
- `changed` 가 앞 실행 뒤 바뀐 것만 돌아 `passed.json`(통째로 통과한 ctest 항목 · 체인 단계)이 이번 실행 몫만 담는다. 앞 실행에서 통과한 항목도 같은 sha 의 `gpu-release` 가 건너뛰게 `passed.json` 을 누적한다(입력이 바뀐 항목은 뺀다).
- `preflight --from` 이 코드가 바뀐 뒤에는 낡은 바이너리를 돌리지 않고 거절하게 한다. `preflight` 의 모든 단계에 시한이 있는지 확인해 없는 단계에 더한다.
- 훅 넷(`agent_prompt_check` · `reply_guard` · `run_tool_policy` · `tool_policy`)과 규칙 파일 둘(`HookRules.json` · `ToolPolicyRules.json`)을 진입점 하나와 규칙 파일 하나로 합친다. `scenario-debug-before-manual-scenario` 오탐(`-scenario=` 글을 쪼개면 우회된다)을 고치고, PreToolUse 매처가 `mcp__` 도구를 덮는지 확인한다.
- RenderDoc `.rdc` 를 RenderDoc 파이썬 API 로 읽는 `Scripts` 명령과 `scenario-debug` 절을 둔다. 헤드리스 파이썬 실행법은 공식 문서로 먼저 확인하고 실제 `-renderdoc` 캡처로 검증한다. 서드파티 RenderDoc MCP 는 등록하지 않는다. w-renderdoc 병합 뒤 `.git/info/exclude` 의 `Tools/RenderDoc/` 줄을 지운다.
- 새 에이전트 정의(scout · mechanical · implementer)가 합쳐진 뒤 `scout` 를 한 번 띄워 hand-back 이 오는지 본다.

## 사용자에게 받을 것

- 에셋(받으면 `/AssetLibrary/<출처>/<묶음>/` 에 두고 INDEX.md 에 줄을 더한다): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
