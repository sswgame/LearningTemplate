# 할 일

한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지운다.

## 000. 차례

- 남은 갈래를 모두 합친다 → `w-integ` 를 빌드 · 검증 · push 한다 → 이 문서가 빌 때까지 잇는다(사용자 지시 2026-12-28). 그 뒤의 차례: 테스트 틀 개편(5 절, 전체 검증 20 분 — 남은 몫은 5 절의 20 분 줄) · 1 ms 성능(0 절 — 이미 잰 값(`reports/perf-candidates.md` · load 결과)으로 지금 고치고, push 뒤 다시 잰다) → GameFramework 층 재정리(3 차, 차마다 빌드 · 검증 · push) → 폴더별 code-simplifier(2 절) → 검증 · push → 미니게임(3 절). code-simplifier 동안에는 기능 갈래를 띄우지 않는다.
- GameFramework 층 재정리: 모든 게임 공통은 올리고, 장르 공통 기능은 다시 만들고, 게임 고유만 하위에 남긴다. `Runtime` 의 Arcana · Taming · Population · Dispatch 는 남긴다. 조사는 세션 보고 `reports/gameframework-*.md` · `kit-rules-*.md`. 1 차(묶음 01 ~ 10)는 아래 한 줄만 남았고 push 뒤 새 작업자가 맡는다(판정과 함정은 `reports/w-layer2.md` · `w-layer3.md`).
  - 08 편집 모델의 이름 상수 110 개(칸 79 · 원소 31, 17 파일 + ModSupport 3)를 런타임 칸에서 얻게 한다: 멤버 포인터 → `PropertyInfo` 조회(정적 초기화 순서 때문에 게으른 함수) 하나를 더하고 철자는 `XMLFields::getAttributeName` 으로 낸다. 런타임 칸 하나와 짝인 48 개부터 바꾸고, 여러 정의가 같은 철자를 쓰는 27 개는 쓰는 곳마다 어느 정의의 칸인지 적는다. 짝을 못 찾은 것 4(Leaderboard 의 `startMs` · `endMs`, CameraPreset 의 `offset` · `yaw`). 원소 이름 31 은 2 절 확장 지점 줄의 카탈로그 칸 줄 뒤다. 짝 표는 `reports/w-layer3-name-pairs.txt`(정규식으로 낸 것이라 컴파일로 다시 본다).

## 00. 진행 중인 물결

- 이 세션 한정: 작업자는 모두 fable, 상한 16. 끝나면 이 줄과 `HookRules.json` `_agentPrompt.kinds` 의 fable 등급을 지운다.
- 병합할 때 갈래 커밋 본문 · 보고의 남긴 것은 고치거나 이 문서의 줄로 옮긴다.
- 현지화 프로젝트 줄을 `TextList` 로 옮긴다(`App --gather-text` 로 출처를 다시 모은다. `reports/w-left10.md` 남긴 것 1).
- 대화 시나리오가 개발 명령 대신 입력 액션으로 고르게 하고, `failIs` 를 판 결과 대기에 건다(`reports/w-left10.md` 남긴 것 2 · 3).
- 익명 네임스페이스가 둘 이상인 89 파일을 하나로 모은다.
- WGSL 표본을 굽는 단계를 둔다(`reports/w-left10.md` 남긴 것 7).
- 하위 레벨(`SceneSubLevelSubsystem`)의 기하를 주 씬의 내비에 반영한다.
- 쿠킹 실행에서 세이브가 다른 레이어 구성을 얹으면 쿠킹본 내비가 거절되는 것을 타일별 입력 해시로 가른다.
- `WaylandTextPainter` 가 글리프 크기를 검사하게 하고, Detour 되돌리기 길에 단위 테스트를 둔다.
- 커밋 남긴 일 가운데 `w-left6` 이 하지 못한 17 건(4 · 27 · 28 · 33 · 39 · 40 · 45 · 47 · 54 · 55 · 58 · 61 · 73 · 74 · 76 · 79 · 88)과 장비 · 실행이 필요한 4 건(49 · 50 · 59 · 80)을 고친다(`reports/w-left6.md`, push 뒤 새 작업자).

## 00-1. 병합 대기 갈래

- `w-localid`(`2c023b47e56`, 프리팹 · 씬의 로컬 id — push 뒤 다음 묶음에서 합친다. 보고 `reports/w-localid.md`). 합친 뒤 할 일:
  - 프리팹 덮어쓰기 가운데 대상이 없는 것을 버리지 않고 남긴다(결정: 유니티처럼 보존 — 인스턴스마다 쓰이지 않은 덮어쓰기 원문을 들었다가 `Scene.cpp` 의 인스턴스 저장이 다시 얹는다).
  - 덮어쓰기 키 글이 숫자 꼴로 적히는 것 · 로드 오류에 파일 이름이 없는 것(`ObjectLoadContext` 에 출처 칸) · 린트가 건너뛰는 덮어쓰기 키 15 개(`_base` 씬의 오브젝트에 얹는 14 · `<Part>` 안 1)를 고친다.

## 2. 개명 · 구조 정리

- 파일 · 형식 · 함수 · 변수 이름과 폴더 배치의 일관성을 전체에서 맞추고 린트로 올린다(조사는 세션 보고 `reports/consistency-*.md`). 기준은 게임 업계(상용 게임 엔진 · 스튜디오 코딩 표준)이고, 거기서 쓰지 않는 이름 규칙은 규칙부터 바꾼다. Kind → Type · 함수와 변수 이름 개명 뒤 남은 몫:
  - 데이터 종류 접미사와 폴더를 `move-asset` 으로 옮긴다(`surfacekinds` 3 파일 · `socketkinds` · `passkinds` 와 `pass_kinds/` 폴더, `ContentFolders` 의 `_formatFolders` 3 줄, 매니페스트 `<Data type="surfacekinds">`).
  - 문자열 속 영어 kind 379 곳(204 파일)을 고친다(속성이 `type=` 으로 바뀐 뒤 옛 낱말로 남은 오류 글부터).
  - 파이썬 · CMake · Tools 가 주인인 kind 이름을 고친다(`sw_add_modules_of_kind` · `SW_SANITIZER_KIND` · `ModuleKinds.cmake` · SQLite 열 `runKind` · Tools 의 `ValueKind` · `EntryKind` · CookContract 의 `target_excluded_asset_kinds`).
  - Mode 로 볼 수 있는데 Type 인 열거(`ServiceStoreJobType` · `SceneLoadType` · `AsyncIOBackendType` · `TickPrerequisiteType` · `UIGridTrackType`, 중첩 `Type` 둘)와 `ComputeShaderParameters.h` 의 비형식 템플릿 인자 이름 `Type` 을 정한다.
  - `acquire*` 90 개의 동사를 가르고(naming-contracts 에 안내를 더한다) 금지 동사 9 개를 고친다.
  - `fn…` 매개변수 31 개 · `…List` / `…Array` 110 개와 `fieldList` · `optionList` 36 개 · `gv_` 접두어 · `PROPERTY( Name = "_arrUntilMs" )` 한 곳을 고친다.
  - 범위 밖에 남은 옛 습관을 고친다: `Scripts` 파이썬의 지역 이름 · Tools 의 JS · 생성 코드가 내는 `s_arr…` · `kArr…`.
  - 이름 계약(`NamingContractsBaseline` — try-out · mutable-query · failing-require, 목록 `reports/w-baseline-naming-contracts.tsv`)을 0 으로 줄인다. `DevMacrosBaseline`(허용 꼴 등록부) · `HeaderIncludeLimitsBaseline`(상한 표)은 줄이는 대상이 아니다. `NetFlowLog.cpp` 를 Dev 모듈로 옮길지 본다.
- TU 이름과 다른 `XxxInternal` 219 개를 맞춘다: Test 159 개는 `<대상>TestInternal` 꼴을 규칙 문서에 적고, Source 60 개는 한 TU 의 도우미 구조체를 합친다.
- 고친 테스트 형식의 지역 변수 `rig` · `bench` · `probe`(ImGui 창 id `##EditorSelfTestProbe` · `kProbeWindowName` 포함)와 줄임말 `Fqn`(`typeFqn` · `findEnumByTypeFqn` · `_pTypeFqn`)을 고친다.
- `NamingCpp.md` 의 상수 규칙 근거 "구글 `kName`" 을 게임 업계 기준으로 다시 정한다.
- 테스트하는 형식과 다른 폴더에 있는 테스트 파일 46 개를 옮긴다(모듈이 바뀌는 13 · `Test/Unit/Game` 24 등 — `reports/consistency-folders.md` 남긴 것 2).
- `Source/Game` 의 폴더를 규칙에 맞춘다: `Samples/Hub/Net` → `Network`, `Plugin/Editor/MeshModifiers/Model/Modifiers` → `Modifier`, `Runtime/Online` 의 파일 한두 개짜리 폴더, `Runtime/World/Water`, `Dev/Game` 에만 있는 폴더 셋.
- 형식 하나짜리 폴더와 테스트 파일의 자리를 린트로 올린다(뒤는 위 46 개를 옮긴 뒤).
- `cmake/Toolchain` 의 하위 폴더 넷(파일 1 ~ 4 개)을 FolderLayout 3 절의 기준에 맞춘다.
- 함수 이름 + 인자 바이트를 제 손으로 적는 받는 쪽 2 곳(`CommerceDemoComponent` 의 `CommerceCommand` · `CaseViewComponent::receiveCommand`)을 `GameCommandCall` 로 합친다.
- 가방 명령을 원격으로 열 때: 장비 컴포넌트를 원격 대상으로 등록하고, 함수별 호출률 상한(데이터)과 줍기의 거리 판정을 넣는다.
- code-simplifier 의 범위: 폴더별로 `Source` 전체. 성능(1 ms 넘는 비용, 측정 먼저) · 과설계 · 과분할 · 단일화 / 공통화를 보고 `new-api-names` 이름 검토 · 컨벤션 위반 · 헤더와 cpp 합치기 · 에셋 참조 guid · `module.json` · `clangd` 잔여 · 어긋난 주석을 함께 끝낸다. 새 헤더 · 파일 분리는 하지 않는다.
- 코딩 컨벤션 위반을 고치고 린트로 올린다: 해시된 이름을 값으로 받기 · `ENUM()` 빠진 열거 · 목록 접두사 · 복수형 이름 · 생성자 괄호 초기화 · Internal 이름 · 포인터 접두사 · 지역 epsilon · 소유자 도우미 풀어 쓰기 · bool 접두사 · 셰이더 낱말과 약어 · `Tools/DCC` 파이썬.
- 하나를 더할 때 고치는 곳이 2 이상인 확장 지점을 1 로 줄인다(목록과 건별 까닭은 `reports/w-extpoints5.md` 「남긴 것」): 같은 모듈이 열거와 표를 따로 적은 39 곳(대부분 딸린 값이 구조체 · 함수 포인터 — 종류를 줄 주소로 드는 구조 변경이 자리마다 필요하다) · 다른 주인의 열거에 값을 주는 손 표 24 곳(위층이 아래층 결과를 옮기는 9 · 다른 모듈의 열거에 제 값 · 위젯 · 글을 주는 13 · 셰이더 컴파일러의 백엔드 줄 2) · CSS 커서 이름(`CursorShape`)과 `ImageUse` · 카탈로그 칸 줄 150(39 형식 — 생성기가 `PROPERTY( Element = … )` 에서 줄을 낸다. 형식 하나로 먼저 돌려 본다. 설계는 보고 3 번) · `Test/` 의 손 표 3 곳. RHI 백엔드 · 플랫폼 OS · 서드파티 라이브러리 값 대응(ImGui 커서 · Box2D · Jolt)은 예외다(CommonStructures).
- 우리 열거에 값을 더할 때 고쳐야 하는 switch · `== 열거자` 분기를 표 한 줄로 모은다(전수 `reports/w-switch-census.tsv`, 판정 `reports/w-switch2-verdicts.tsv`. push 뒤 새 작업자 여럿이 맡는다). Source 473 곳 가운데 Engine · Core 의 switch 309 · `==` 82 는 모두 판정했고 남은 몫은 아래다. 외부 API 94 곳은 예외다.
  - Engine · Core 의 미수정 열거 14 개(switch 40 · `==` 4): `BindingType` 6 · `ReflectBuiltinType` 7 · `UserSettingType` 4 · `InputDeviceType` 3 · `RawInputEventType` 3 · `ReflectBuiltinLayout` 3 · `LayoutFieldType` 3 · `AssetIdentityType` 3 · `AssetComposeContext::ParentRule` 2 · `ComputeShaderParameterType` 2 · `ContainerElementCategory` 2 · `LightGridProducer` 2 · `SurfaceStampShape` 2 · `UserSettingTargetType` 2(자리와 걸림돌은 `reports/w-switch2.md` 「남긴 것」 1 의 표).
  - "분기가 옳다" 로 둔 54 곳을 다시 본다(이중 디스패치 19 · 상태 · 결과 35 — `PropertyFieldCategory` 6 · `SerializeFormat` 6 포함).
  - Editor · Game · Dev · Foundation · Host · Programs 의 몫(앞 조사의 남은 460 가운데 Engine · Core 밖 — 흩어진 열거 · 값 한 곳으로 기계 분류만 했고, 몸통이 한 곳인 233 은 읽지 않았다). if / else 사슬 · 열거자 하나만 견주는 if · Test 의 switch 는 세지 않았다.
  - `PhysicsShapeType3D` 의 남은 5 곳과 `JoltPhysicsScene.cpp` 가 접촉 종류를 정수 0 · 1 로 가르는 곳을 옮기고, 같은 개념의 열거 둘(`InputBindSource` · `InputDeviceType`)을 하나로 합친다.
  - Gimmick 종류 이름 두 표(`registerBuiltinTypes` · `findBinding`) · `ElementStepRule` 의 XML 원소 이름 줄 · `PropertyMetadata.h` 의 플래그 22 개와 이름 배열을 한 곳씩으로 모은다.
  - 읽고 남긴 값 표 후보를 옮긴다: `ContentBrowserFileDropRules.cpp` 등 6 · `RenderDebuggerViewModel.cpp` · `MultiplayerConditionsViewModel.cpp` · `AutosaveController.cpp` 2 · `ContainerVisitor.cpp` 2(자리는 `reports/w-switch.md`).
- `CompressionCodecInfo::registerAll` 과 `EngineCoreSubsystemSlots.cpp` 의 구독 짝을 지우고 코덱 레지스트리의 생성자가 외부 라이브러리 코덱을 넣게 한다(호출처 4 곳과 "외부 코덱 없는 레지스트리" 를 전제한 테스트를 함께 본다).
- 주석만 있고 잠금 계약이 없는 칸 4 곳(`Connection::_bClosedQueued` · `PrimitiveRegistry` 의 `_liveSlotCount` · `WebGPURHIDevice` 의 `_resourceDestroySerial` · `CacheStats` 의 `_windowHitBase`)에 계약을 붙인다.
- 읽지 못한 통계 · 업적 파일을 버리는 `discardRefusedStats` 를 부르는 배포 화면을 둔다.
- 글로 `PROPERTY` 를 읽는 도구 넷(`cpp_statements.py` 의 기본값 자리 검사 · `asset_reference_scan.py` · `serialization_compat_check.py` · `hot_reload_debug_check.py`)이 목록 매크로가 낸 칸을 읽게 한다.
- 금지 이름 표를 줄인다: 병합 안 된 갈래가 없을 때 개명 이력 줄을 비우고 `CLAUDE.md` · `NamingCpp.md` · `preflight` 문장을 고친다.
- 게임 프리셋의 `_packRoot` 칸을 지울지 통합 빌드에서 정한다.
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 옛 `generated` · `Lib` · `Bin/Packs` · `LocalState` · `DerivedData`, `CookedPacks.txt`)을 지우고 다시 쿠킹한다.
- `REFLECT_CONTAINER` 삭제 여부(보류).
- 허브 현지화 키 101 개의 ja 번역 여부와 데이터의 한글 원문 157 줄(`Content/game/hub/resource`)의 원문 언어를 함께 정한다(영어 원문 + ko 번역으로 바꿀지. 허브 프로젝트의 문화권이 ko 뿐이다).
- 독립 검토의 Medium 10 건을 고친다(`reports/verify2-review-a.md` 3 ~ 7 번 · `verify2-review-b.md`): 테스트가 닿지 않는 새 분기 둘(`PlayerStatsSubsystem::save` 의 읽지 못한 통계 · `RTSBattlefieldViewComponent` 의 색 모자람) · `LocalPlatformServices` 의 슬롯 읽기 판정 두 벌 · `SeaCrewInput` 의 축 양자화 식 두 벌 · 테스트의 `"_progressFile"` 두 곳 · LaneBattle 봇 생각 간격 하한과 걸음 길이 · 이름 → 반사 함수 길 세 벌과 줄 명령 받기 다섯 벌.
- 감시 값 · 뷰모델의 글 칸이 "표의 글 / 그대로 보일 글" 을 형식으로 들게 한다(지금은 감시 값마다 손으로 푼다 — `Commerce.PanelLabel` · `Career.Summary` 두 곳이 push 뒤에 드러났다).
- 기여 에디터 서브시스템의 초기화가 제 메모리 용도로 돌게 한다(지금은 부르는 쪽 용도 그대로다).
- 값이 안 풀리는 탈퇴 줄을 건너뛰는 귓속말 정리의 속도(`_deleteCount` 32)를 감사 표 크기에 맞춰 설정으로 올릴지 본다.
- 태그가 바뀔 때마다 조건 · 층을 푼 지문이 모두 낡는 것을 지문이 기댄 태그를 적어 좁힌다(`AssetComposition` 의 에셋별 태그 목록을 쓴다).
- 윈치 거리 구속의 지름길 표시 등 `w-gpufix` 가 남긴 9 건을 고친다(`reports/w-gpufix.md` — NaN 을 되살리는 회귀 테스트 포함).

## 3. 게임

- `ubc.bodyshape.xml` 의 `Shoulder.Width` 넓은 쪽(3인칭 두 손 견착이 닿게 좁힌 2.5 cm)을 대상 `TwoHandHold` 를 체형 비로 당겨 되돌린다.
- `ShooterViewComponent::computeLocomotionFootSpeed` 가 곱하는 다리 길이 비(`computeLegLengthRatio`)의 분모를 레퍼런스 스켈레톤이 아니라 클립의 뼈 길이로 맞춘다.
- 1인칭 총의 팔 길이 비를 상태로 싣는다(3인칭에서 체형을 바꾸고 돌아온 첫 한두 프레임과 되살린 첫 프레임이 옛 비로 총을 둔다).
- 체형 스케일이 겹쳐 `Arm.Length` 짧은 쪽이 8.8 % 줄어드는 것(`Leg.Length` 0.9 도 같은 꼴)이 데이터가 뜻한 값인지 정한다.
- 병합 뒤 `hub_portals` 로 허브 복귀 시간을 재고, 남으면 문서 내용 짓기 · 등록까지 건너뛴다. `hub.scenario.xml` 에 복귀 한 번의 게임 모드 시작 수 단언(`WesternGameMode.Opened` 1 줄)을 넣는다.
- 처음 보는 셰이더를 쓰는 맵의 첫 진입 시간을 단독 실행으로 잰다(`Automation.Timeline` 에 느린 프레임의 상위 구간을 싣고, 로딩 화면이 PSO 준비를 기다리게 할지 정한다).
- 허브 월드 미니게임으로 게임 추가: 젤다 황혼의 공주 · GTA3 · RDR2 · 스타듀밸리 · 던그리드 · 스컬 · 멜티블러드 · 악튜러스 · Escape From Duckov · Hollow Knight · SD건담 G 제네레이션 이터널 식. 조사 → 키트 대조 → 설계 → 구현. 이름 · 그림 · 음악은 새로 만든다.
- 게임 요소를 공용 시스템(욕구 · 관계 · 수배 · 체간 · 총기 · 로그라이트 · 렌더)별로 구현한다. 기능마다 단위 테스트 · 콘텐츠 · 시나리오를 만든다.
- 미니게임 열하나에 전용 모델 · 그림 · 음악을 넣는다.
- 사격장 보스에 전용 몸(모델)을 준다(전용 공격은 끝났다. 메인 폴더에서 임포트한다 — 미니게임 전용 모델 줄과 함께).
- 커밋들이 남긴 게임 기능 38 건을 구현한다(`reports/w-left7.md` 의 「남음: 게임 기능 몫」).
- 승 · 패 시나리오의 남은 판을 채운다: survivalhorde 의 이기는 판(이름 없이 산 감염체를 고르는 수단 먼저) · 넷 매치 셋(shooter3d_floormatch · shooter3d_raid · world_boss)의 지는 판 · kartsplit 의 이기는 판.
- 고철 원정: 시나리오 시간을 재고 `LoadBudgets.json` 줄을 채운다.
- `CaseViewComponent::updateHUD` 가 프레임마다 세 줄을 푸는 것을 입력이 바뀔 때만 하게 한다.
- 새 미니게임마다: `hub.minigames.xml` · 맵 · 팩 카탈로그 · 입력 레이어 · 디렉터와 뷰 · `<묶음>_slice` 시나리오 · `hub_portals` 자리.
- 거점 창고: `EstateStock` · `EstateShipment` 키에 품질을 더한다(수확 작물을 `<Good>` 으로 두는 콘텐츠가 생길 때).
- 세력 영역 · 여러 지점 순찰을 런타임에 둔다(항구 심부름꾼이 쓸 때).
- 유령 사냥 · 서바이벌 호러 · 메트로배니아의 플래그 선언을 `Run` 수명으로 맞춘다.
- 가면 랭크 HUD 를 한 줄 메시지로 묶는다(엔진 현지화 표에 키 하나).
- 협동 세션 시작의 `captureSceneObjects` 가 이름이 겹치는 오브젝트를 오류로 남기는지 확인한다.
- 채널 창구가 거절되면 화면에 까닭을 보인다(`HubOnlineKioskComponent.cpp` 의 두 자리 — `reports/w-left10.md` 남긴 것 6).
- 임무가 만든 것의 치움 목록을 하나로 모은다(둘째 임무형 미니게임이 생길 때).
- 무료 상용 리소스를 더 넣는다(모델 · 텍스처 · UI 그림은 메인 폴더에서 임포트).
- DLC: 스토어 SDK 의 소유 조회를 붙인다.

## 5. 렌더 · 검증 · 도구

- 비동기 컴퓨트 포크 · 조인 비용(147 ~ 335 us/프레임)을 줄인다 — `-gv_asyncCompute=0/1` 을 맞대어 재고, 일이 작은 프레임은 그래픽스 큐에서 돌리는지 본다.
- 뷰 계획에서 아직 못 빼는 빈 패스 3 곳(스프라이트가 0 인 렌즈 플레어 · 앞 단계가 차례를 적지 않은 프레임의 뒤 단계 가림 · 마지막 뷰가 아닌 뷰의 Canvas)을 뺀다.
- 2 단계 가림을 쓰는데 뒤 단계 패스가 없는 파이프라인(`forward_pipeline.xml`)에서 `FramePassRecorder::registerViewGraphResources` 가 뒤 단계를 기록했다고 적는 것(`_bLatePhaseRan` · `Render.OcclusionLatePhase`)을 고친다(`occlusion_two_phase` 로 확인).
- 켜짐 조합이 늘어 `RenderGraph` 의 계획 수(`RT.Graph.planBuilds`)가 얼마나 느는지 본다.
- 전체 검증을 20 분 안으로 줄인다(어림은 `reports/testspeed2.md` 1 절):
  - 게임 인스턴스가 설 때마다 다시 읽는 남은 2 곳을 없앤다: gamesettings(로더를 읽기와 입력 맵 묶음 검사로 가르면 `acquireRetained` 한 줄이 된다) · 로딩 팁(팁 파일을 적은 게임에서만 읽는다 — 허브는 0 파일). 오디오는 엔진 쪽 검사 · 사본 · 클립 요청(`AudioEngine::loadEventLibrary`)이 단계마다 남는다.
  - 씬을 켤 때마다 도는 내비메시 굽기 146 ~ 235 ms 를 줄인다.
  - 혼자 도는 항목(`RUN_SERIAL`)의 남은 8 곳과 load 단계(5 ~ 10 분, `_preflightLoadFirstPassSeconds`)를 줄인다.
  - `Render` 등록으로 남은 감시 값 115 곳 가운데 CPU 가 세는 값을 `DrawnFrame` 으로 옮긴다(`VFX.ParticlesInBox` 는 묶음 표가 `VFX` 를 이름으로 세는 것과 함께 본다).
- 시나리오 실행 시간을 줄인다(`EditorWaitStable` · `WaitUntil` · OpenGL 시작 멈춤 · 작은 시나리오 모으기). 긴 시나리오부터(`hub_portals` 가 전체의 8%, 상위 50 개가 39%).
- `gv_timeScale` 을 직접 거는 시나리오 4 곳을 옮긴다: `character_surface` 는 골든 `rain` · `snow` 를 다시 기록하며, `auto_exposure` 는 그린 대기에 배율을 거는 기능을 실행기에 낸 뒤.
- OpenGL 시작 멈춤의 원인을 멈춘 자식의 스택으로 가린다(프로그램 읽기 · 재컴파일 안내는 아니다).
- 1 배속과 8 배속의 판정을 대조한다.
- 시험 틀 · 시나리오를 개편한다(시간 · 흔들림 · 중복, 층 나누기, 빠지는 단언 0).
- 기능 목록과 대조해 모든 기능에 결과를 단언하는 시나리오(화면 없는 층은 단위 테스트)를 만들고, 없는 기능은 구현한다.
- 부하 테스트: 누수 한도 실측, 애니메이션 LOD 끄고 다시 재기, 미루는 길 시나리오.
- 빈 캐시 셰이더 굽기 시간을 줄인다(다음 후보: 리플렉션용 레이아웃 변형을 조명 없이 컴파일 — appearance_lit DX11 픽셀 시간의 18 %. 리플렉션 결과가 같은지 실행으로 본다).
- 표지만 다른 퍼뮤테이션이 같은 서술의 PSO 객체를 키마다 만드는 것을 하나로 나눠 쓴다.
- 그림자 패스가 없는 파이프라인에서는 그림자의 엔진 슬롯을 만들지 않는다.
- 깊이 프리패스 뒤의 불투명 슬롯(`ForwardOpaqueNoDepthWrite`)이 대신 그리는 패스의 `_permutations` 을 물려받게 한다.
- 옛 표지 이름을 적은 `.material` 을 오류로 거절한다(지금은 표지 없는 머티리얼로 읽힌다).
- 셰이더 편집 도우미(`shader-assist`): 변형을 켠 상태의 오진 수를 잰다(서버 확장에 변형을 켜는 명령이 없다 — `d83bed918d9` 본문의 남은 것).
- clang-tidy 진단을 고친다: 지난 결과 `TIDY_RESULT=FAILED 진단 1000`(`c9407c2125e`)의 새 실행을 보고, 남긴 것(`App.cpp` 의 단계 표 함수 포인터 2 곳 · `ServerDebugControl.cpp` 1 곳 · 다시 돌리지 않은 TU 약 2770 · `NOLINT(bugprone-branch-clone)` 7 곳 · `const optional<기본형>&` 128 곳)을 고친다. 끈 검사 셋은 끈 채 둔다.
- tidy 단계의 남은 것을 고친다(`reports/w-tidystage.md`): 생성 헤더를 사본으로 고정하지 않아 도는 중 빌드가 생성 헤더를 고치면 결과가 `STALE` 이다 · 고정 트리를 실행마다 새로 푼다(136 초) · `WINDOWS_OK` 뒤 load · linux 가 도는 동안 HEAD 가 옮겨 가도 안 걸린다(`_run_after_push` 가 단계마다 `find_head_drift`) · 묶음 검증이 도는 중 `merge-branch` 를 띄워도 막지 않는다(`build/Verify/lock`).
- 묶음 검증이 진 빌드의 경고 수도 찍게 한다(`Scripts/verify/stage_context.py` 의 build 결과 줄 — 다음 실행이 그 TU 를 다시 컴파일하지 않으면 `build warnings: 0` 이 나온다).
- CMake 구성 시간을 재고 줄인다: `cmake --preset Ninja-Release` 다섯 번과 `--profiling-format=google-trace` 로 소스마다 도는 고리 10 곳 · `Generating done` 을 잰다.
- 예산 50 ms 를 넘는 린트 규칙 넷(cpp-style · layers · feature-refs · naming-words)의 시간을 줄인다: 색인 하나를 여는 데 저장소 크기만큼 도는 일(트리 덩어리 약 15 ms × 색인 열 개 — `open_facts` 를 "지난 린트 뒤 바뀐 경로" 로 다시 짠다) · 파일마다의 inspect 와 naming-words 표 준비 약 45 ms. 조용한 기계에서 `ab.py` 로 다시 잰다(`reports/w-tools2.md`).
- `Scripts/verify/changed_tests.py`(1,237 줄) · `load_budget.py`(877 줄)를 하는 일별로 나눌지 정한다.
- 계측 정의(태그 귀속 · 세는 범위)가 바뀐 것을 `load-budget check` 가 줄마다 초과 대신 한 줄로 내게 한다(보고에 계측 판을 싣는다).
- 새 워크트리의 첫 커밋에서 린트 모양 검사(`lint-shape`)가 assets 의 `assets-references` 읽기로 한 번 지고 다음 시도에 통과한 원인을 가린다(`w-layer1` 에서는 식은 색인에서 `cmake-path-case … 사실 저장의 2 줄을 읽는다` 로 같은 꼴이 났고 `lint --all` 한 번 뒤 통과했다).
- codegraph 인덱스 반영 시간을 잰다.
- 구간 기록의 남은 것을 채운다(`reports/w-framestats.md`): 구간 전체의 스코프 요약 · 창 전체 보고의 가장 긴 다섯 프레임의 스코프 표 · 구간이 많은 시나리오의 JSON 할당(`toJSON` 의 reserve).
- 정전 뒤 린트 색인이 깨졌는지 가리는 길을 둔다(fsync 를 뺐다 — 지금은 의심되면 `build/Cache/Lint/<이름>` 을 지운다).
- 범위 선택(`Scripts/verify/affected_tests.py`)이 못 닿는 길을 잇는다(`reports/w-affected.md` 남긴 것): Dev · Editor 의 등록 파일이 런타임 형식의 값을 읽어 내는 감시 값 709 개(시나리오가 쓰는 2446 개의 29 % — 그 런타임 형식의 `.cpp` 가 바뀌어도 시나리오를 고르지 못한다) · 씬에 이름으로 놓인 컴포넌트 형식 536 개 · 도우미를 거쳐 나가는 로그 id 9 개 · 이름이 다른 파일에 나눠 둔 몸통. 넓게 닿는 파일(40 개 초과)은 gpu-release 에서도 표본 3 개만 돈다.
- 시나리오 명령 줄 · 로그 id 를 읽는 정규식이 `affected_tests.py` 와 린트 `feature-refs`(`COMMAND_LINE_PATTERN` · `SCENARIO_LOG_PATTERN`) 두 곳에 있다 — `common/content_layout.py` 한 곳으로 모은다.

## 0. 1 ms 측정(전후 값을 커밋에 적는다)

- load 초과를 가려 고치거나 예산을 다시 채우고 `_loadBlocksPush` 를 1 로 되돌린다(검증 `0c5f0240298` 에서 초과 119 건 · 미룬 항목 37 — 거의 모든 시나리오에 `Audio 최고치 43.1 MB > 예산 0.8 MB` 가 있다. 원인은 보지 않았다. 계측 정의가 바뀐 것인지부터 가린다).
- 끊김 · 증가율이 있어 `load-budget fill` 이 채우지 않는 시나리오 4 개를 고친다: kit_round_action(구간 안 kit_nightswarm 60.0 ms — p95 32.5 ms 로 고르게 느리다 · kit_ruintrial 62.0 ms. 빌드 뒤 구간 기록의 `worstFrameScopes` 로 스코프를 얻은 뒤 고친다 — 명령은 1 절의 구간 기록 줄) · fracture_warm(파괴 적용 29 ms — 안쪽 구간 넷 `fractureApply.solve` · `.renderUnits` · `.groupBodies` · `.staticBodies` 로 가른다) · cloth x16(`FrameEnd` 천 하나 0.3 ~ 0.4 ms 를 기대한다) · instance_churn(증가율). kit_round 의 kit_voxelcraft 는 구간 최대 32.7 ms 로 문턱까지 0.6 ms 다.
- 새 끊김 판정으로 재지 못한 시나리오를 잰다: ui_screens(구간 없이 창 안에서 연다) · kit_round_story · kit_round_strategy.
- UI 글 배치를 태스크로 나눈 뒤 2.15 → 3.41 ~ 4.19 ms 다: 본문의 잠금 한 곳(문화권 언어 조회)은 고쳤다. push 뒤 1 절의 UI 글 배치 줄 명령으로 재고 손해면 나눈 커밋 둘을 되돌린다. 남은 공유 자리 2(`TextLayoutEngine.cpp` 의 `shapeSegment` · `FontSubsystem.cpp` 의 면 조회).
- panels_documents 의 창 내내 이어지는 텍스처 읽기(프레임당 2.6 회)의 원인을 가리고, 자동화 실행에서 폴더 트리 노드마다 `toAssetID` 로 표식 글을 짓는 것(`ContentBrowserPanel.cpp:1134`)과 조회마다 키 글을 새로 짓는 맵 찾기 5 곳(`EditorAssetIndex.cpp:678 · 692` · `AssetHotReloadSubsystem.cpp:661` · `PreloadJob.cpp:230` · `AssetDatabase.cpp:440`)을 없앤다.
- `FreeTypeRasterizer::getKerning` 의 전역 잠금을 줄인다(kern 표가 있는 대체 글꼴의 글을 나눠 배치하면 글자 쌍마다 잠근다).
- 모든 `parallelFor` 의 부른 스레드 · 워커 청크 수를 `TaskSubsystem::WaitStats` 로 낸다(내보내는 곳은 `Engine.cpp:841-846`).
- 에디터 문서 패널의 첫 그리기 동기 준비 둘(catalog_editor 57 ms · audioevents 37 ms)과 multiplayer 패널의 세션 띄우기 306 ms 를 줄인다.
- 렌더 텍스처 뷰(뷰 하나에 542 us)의 빈 패스를 뺀 뒤 뷰 패스 시간을 load 로 다시 잰다.
- 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
- 메모리 태그 예산을 다시 잰다.
- 태그 없는 메모리를 고치고 `Unknown` 비율 상한을 더한다.
- 1 ms 넘는 구간을 줄인다: 내비 군중 · 에디터 그리기 스냅숏 · 패널 · 캐릭터 이동 · 애니메이션 평가 · `submitGraph` · `PrepareHook` · 외형 틱 · `updateUI` · GPUScene.
- load 가 밟지 않는 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- `TickDispatchOrderBench` · `BodyDataEditBench` · `ui_widgets` 의 `Job.UI.Paint` 를 잰다.
- 천 부하: 병합 빌드에서 `testbed.load.cloth` 의 `GT.Scene.fixedStep.FrameEnd` · `GT.Mesh.dynamicTangents` 를 재고 `LoadBudgets.json` 의 `_minFramesPerSecond` 30 → 60 을 올린다.
- 동적 메시가 고유 정점 + 인덱스를 받게 한다(천 3072 → 578 정점. 정렬을 뺀 뒤에도 `GT.Mesh.dynamicTangents` 가 0.1 ms 를 넘으면).
- `WeaponTrailComponent::rebuildVertices` 가 UV 의 u 를 정점마다 나눗셈으로 구하는 것을 줄인다.
- 보간 프레임에서 모델 공간 행렬을 바로 섞어 본 섞기 + 모델 공간 재구성을 뺀다(골든을 다시 본다).
- 외형 조립에서 같은 차림을 조립 입구에서 통째로 건너뛴다(appearance_churn x200 의 교체 프레임 29.4 ms — 소켓 캐시 · 체형 · 표면 상태 · 보임 · 굽기 낡음을 함께 본다).
- `AnimationSubsystem::rebuildComponents` 를 성분 단위 증분으로 바꾼다(`GT.Animation.rebuild` 0.54 ms · `collect` 0.71 ms, 유닛 1000).
- 끊김을 없앤다: materialgraph 문서 여는 프레임 167 ms(새 구간 값을 본 뒤 `onPanelOpened` 가 띄우는 잡으로) · 내비 굽기 277 ms(내비메시를 쿠킹한다) · 물 표면 다시 짓기 256 ms · 새 차림의 첫 굽기 `Appearance.MeshBuild.assemble` 235 ms.
- 게임 스레드 직렬 구간 `GT.Scene.fixedStep.FrameBegin` 0.22 ms(character_move x500) · `GT.Navigation.writeAgents` 0.32 ms(nav_crowd x1000)를 줄인다.
- 캐릭터 쉬기의 한계 둘을 고친다: 쉬는 캐릭터 안에 새로 놓인 정적 바디는 다음에 움직일 때 밀어낸다, 시간이 멈춘 캐릭터의 옮김 깃발이 남아 이웃이 쉬지 못한다.
- 웹 패드 폴링의 `mapStandardButton`(배열 짚기 → 14 줄 훑기) 비용을 잰다.
- 성능 후보를 잰다: 인스펙터 다중 선택 비교 · 내비 직렬 훑기 · 비동기 컴퓨트 이득 · GPUScene 배치 값 · 메시 수집의 직렬 구간.
- 에디터 계층 창 · 내비메시 시각화 · 메시 LOD · 먼 라이트 그림자를 주기 · 예산으로 나눈다.
- LightGrid: cloth x16 의 그래픽스 패스와 겹치지 않은 55 us 의 원인을 가린다(instance_churn 몫은 `1f0d4b4b12d` 로 끝났다).
- instance_churn · locomotion_2d · townsfolk 의 GPU 패스 비용을 줄인다. instance_churn x200000 은 보이는 수 = 후보 수 200010 · 삼각형 240 만이라 컬링이 빼는 것이 없다.
- 깊이 · 그림자 패스의 정점 바이트와 프레임 시간을 dx12 에서 잰다.
- 컴퓨트 후보를 옮기고 잰다: 먼 캐릭터 애니메이션 평가 · 인스턴스 LOD 고르기.
- Vulkan `GPU.DepthPrepass` 가 DX12 보다 느린 원인을 가린다.
- 캐릭터 8000 을 재고 팔레트 · 스키닝 · 화면 밖 그림자를 줄인다. 래그돌 다시 세우기 시나리오를 만든다.
- `gv_cloudFarBake` 기본값을 정한다.
- NoChecks 빌드에서 `ContainerBenchTest` 로 vector · small_vector 복사를 잰다.
- `FileWriteTarget::open` 과 `allowWrite` 의 비용을 잰다.
- `load/characters` 로 RHI 검증 겹 비용을 잰다.

## 1. 통합 빌드에서 할 일(메인 폴더, 시나리오는 `dev/automation` 아래)

- 전체 로그에서 `Serialization.*` · `XMLFields.DefaultUnrestored` · `Xml.ElementReadFailed` 를 보고, `-scenario-backends=all -rhi-validation` 에서 장치 소실 · `RHI.AllocationLeak` 0 을 본다.
- 골든을 `golden-review` 로 보고 `regen-goldens` 로 다시 뜬다.
- push 뒤 `py -3 -m Scripts load-budget fill --all` 로 예산 95 건을 다시 채운다.
- 형식 · 파일 · 폴더 이름을 본다: 옮긴 헤더 10 개(`ReflectTypeName.h` · `FormatString.h` 등)와 테스트 형식 101 개(`…Fixture` · `…TestState`)의 컴파일, configure 가 `Test/Integration/Network` 를 받는지, 에디터 Model 부분이 `TestEditorShortcutMap.cpp` · `TestEditorCurveView.cpp` 를 짓는지, Linux · Android · 웹만 짓는 폴더(`GL/Linux` · `Backend/Linux` · `Device/Web`), `App --gather-text` 로 현지화 출처 경로를 다시 모은다(병합에서 손으로 맞췄다).
- 1인칭 총 위치를 본다: `FirstPersonCameraTest.ReachPullsTheViewModelAlongTheEyeLine` · `ShortArmsReachTheViewGunPulledByTheirRatio` · `RigIKTest.TwoBonePublishesTheShapeLengthRatio`, 시나리오 `shooter_3d_body_shape_hands` 네 백엔드(판정 프레임이 몇 프레임 밀릴 수 있다).
- 협동 수집 · 가면 랭크 · 모험 도감을 본다: `ctest -R "ScavengerFacilityTest|ScavengerCatalogUnlockFlagsTest|ScavengerGameMode|FlagTableTest|AdventureTomeTest"`, 시나리오 `Scenario.game.coop_scavenger` · `Scenario.game.mask_relay` · `Scenario.game.hub`, `App --gather-text` 뒤 `--check-text`.
- 빈 optional · 잠금 계약 · 진행 파일 거절을 본다: Linux · Android 전용 3 파일(`InputSubsystemX11.cpp` · `LinuxGamepadBackend.cpp` · `PlatformInputSubsystem.cpp` 의 Android 갈래) 구문, `ProgressFileRefusalTest`(새 케이스 둘) · `PlatformGamepadLayoutTest` · `PlatformInputTest` · `GamepadGyroTest.EvdevCodesMapByVendor` · `StreamEndpointTest`, 시나리오 `hub_adventure_tome`(`stats.discard_unreadable`) · `survivors*` · `extraction_raid*` · `action_platformer*` 로그의 새 경고.
- 장부 고침을 본다: `ctest -R PhysicsSoftBody`(`DestroyingASheetWakesTheBodyBesideIt`), 화각 칸 둘(`ParkViewComponent` · `DialogueCameraComponent`)의 스키마 해시, `MeshFractureUtil.cpp` · `RecastNavMesh.cpp` · `GlobalVariableManager.cpp` 의 컴파일(`expected<bool, string>` 함수 포인터 표), 캐시 판 번호를 코드 해시로 바꾼 캐시 셋이 한 번 다시 지어지는지, `float3::fromHorizontal` 로 바꾼 25 곳, `TestEditorThemeKeys.cpp` 의 쓰지 않는 `StringUtil.h` include 를 지운다.
- 리그 · 임포트를 다시 한다: `knight` · `ubc_player_body` 리그에 `LookAt` 눈 오프셋과 `bend_direction` · `soft_ratio` 를 적고 골든을 다시 뜬다, 얼굴 클립 규칙에 허용 오차를 주고 다시 임포트한다, 계단 모프 가중치 원본을 다시 임포트한다, MToon 노멀 · 림 · 마스크 텍스처 임포트 뒤 골든을 본다.
- `AnimationGraphParameterEditor.cpp` 의 탭 글을 현지화 키로 옮기고 `App --gather-text` 로 표를 다시 짓는다.
- 셰이더 굽기 변형을 본다: `ctest -R "FrameViewResourcesTest|RenderPassTypeInfoTest|ShaderCookCoverageTest|FramePSOManagerTest|MaterialRenderStateTest|MaterialInstanceTest|RenderPipelineAssetTest"`, 개발 굽기 로그의 `ShaderCooker.DevelopmentShadersBaked` 와 실행의 `ShaderCacheSubsystem.ShaderNotBaked` 0, `shipping-check`, 골든(외곽선 · 풀 그림자 · 순서 무관 반투명 · meshlet 컬링 · `pso_fallback` · DX11 그림자 가장자리).
- dx11 부하 시나리오 `panels` 의 `GPU.ForwardOpaque` 전 · 후를 재고 늘면 `2d653601ca7` 을 되돌린다.
- 뷰 계획을 본다: `ctest -R "FrameViewResourcesTest|RenderPipelineAssetTest"`(새 케이스 `EmptyOverdrawPassesLeaveTheViewPlan` · `EmptyPassConditionsReadTheirOwnState` · `EmptyTransparentKeepsItsFirstWrite` · `EmptyPassIsDroppableOnlyOverAlwaysWrittenAttachments`), 4 백엔드 골든(하늘 · 안개 · 강조 · 와이어프레임과 값 보기), 뷰 패스 시간 load 측정(capture_views).
- 시뮬레이션 비용 고침을 본다: `SkeletonBoneLODTest.*` · `AppearanceSocketPartTest.*` · `PhysicsCharacterTest.*` · `PhysicsScene3DTest.SimulationState*`, 리플레이 비트 대조(캐릭터 쉬기), load `testbed.load.(appearance_churn|character_move|character_parts)`.
- 승 · 패 시나리오 17 편을 처음 돌린다: 클론다이크 두 값(59 수 패 · 94 수 승)이 어긋나면 `klondike.py` 로 씨앗을 다시 고른다, 카트 둘의 순위, 고철 원정 자동 플레이(`PlayerX` 여유 0.3 m).
- 검증 시간을 본다: `AutomationPerBackendTest.*`(`isEvaluatedPerBackend`) · `ScenarioFilesTest.*`, `hub/minigame_theme` 시나리오, 창을 숨긴 전체 실행 한 번 뒤 `py -3 -m Scripts verify-history cost --commits 1` 로 어림(gpu-release 32 → 28 ~ 29.5 분)을 측정값으로 바꾼다.
- 하나씩 도는 체인을 본다: 새 열거 값 · `needsDrawnFrame` · 단위 케이스 셋의 컴파일, CMake 구성(`.onebackend` 항목), 범위 실행에서 건너뜀(13)으로 끝나는 체인 항목의 단계 표시, 백엔드 교체 시나리오가 다른 항목과 겹쳐 도는 첫 실행, `scenario-bisect --chain` · `golden-review` 를 `.onebackend` 이름으로 돌려 본다.
- 장부 고침(`w-left6`)을 본다: `PhysicsQueryFilter::kAllLayers` 로 바꾼 15 곳, `constant::texture::kMaxDimension3D`, 해시 키로 쓰는 `PathKey`, `Process.h` include 를 뺀 `DedicatedWorker.h`, `TestImportConfigRead` 의 표본율 3000 거절.
- 장부 고침(`w-left7` · `w-left8`)을 본다: `Source/Core/Base/expected.h` 를 먼저(모든 TU 가 include 한다 — `ExpectedStorage` 의 using 선언 · protected 접근 · `= default`), `ModelImportAnimation` · `ClipTrackEditModel` · `ScenePreloadList` 의 컴파일, `ClipTrackEditModelTest` 의 왕복, 씬 프리로드 목록을 쓰고 읽는 쿠킹 · 로드. 시나리오 단계 보고에 산출물 폴더 칸이 늘어 옛 보고로는 결정성 판정 · `golden-review` 가 진다(다시 돌린다). 빌드 · 장비가 필요한 9 건은 `reports/w-left7.md`.
- 장부 고침(`w-left5`)을 본다: 리플렉션 파서가 `REFLECT( DevOnly )`(`TextLayoutEngine`)를 받는지, 셰이핑 언어가 바뀐 ja · zh 골든, 새 로그 id(`Text.FontFallbackOverflow` · `Wallet.NoCurrency`), 이벤트 채널 사이의 차례.
- 장부 고침(`w-left9`)을 본다: `3079a94bcc5` 가 shooter_3d HUD 골든을 바꾼다 - 다시 기록(조준하지 않는 동안 오른쪽 아래 둘째 줄을 숨긴다), `Inventory.h` 의 `ScopedRollback` 앞 선언이 `class [[nodiscard]] … final` 정의와 속성이 어긋난다는 경고를 내면 `Core/Base/ScopedRollback.h` 를 include 하게 바꾼다, `JSONFields.cpp:173` 의 `IMapContainerWrapper::forEach` 람다 · `VulkanRHIDeviceResources.cpp:292` 의 `small_vector<VkBufferCopy, 16>` 컴파일, `ReflectionContainersTest.JSONWriteRoundTripsThroughTheKeyRules` · `InventoryTest.AddStacksUnderAnOuterRollbackIsUndoneByIt` · `ShooterHUDViewModelTest.AimDistanceShowsOnlyWhileMeasured` · `VisualLoggerFileTest` · `ClipTrackEditModelTest.SavedClipDataIsWhatTheImporterReads`.
- 층 재정리 1 차(`w-layer1`)의 동작 변화를 본다: 재정의가 없던 판 디렉터 여덟(MonsterCollector · MonsterHuntRPG · Restaurant · RealTimeStrategy · BombMission · MatchGoal · HarborRunner · Shooter3D)이 끝난 판에서 뷰의 입력 함수를 부르지 않는다(끝난 뒤 다시 하기 · 나가기 입력이 살아 있는지), 봇 세워 두기가 `gamemode.holdbots` 하나가 되고 판을 다시 열어도 남는다(시나리오 beast_hunt 13 · ruin_trial 3 · scrap_run 1 · mech_arena 2 가 풀리는 데 기대는지), 뷰 판 번호가 `resetAndStartGame` 성공 때 한 번 오른다(CityBuilder 는 2 부터), 자동 플레이 타이머를 `serializeState` 가 손으로 싣는다(리플레이 · 세이브 왕복), 내린 부품 여덟의 내보내기 매크로와 링크(`SW_KIT_API` · `SW_KIT_CLIENT_API`, 전용 서버가 읽는 `RuleHealthViewComponent`). 테스트: `GameModeTest.*`(새 4 건 — 자동 플레이 간격은 0.1 초 · 1/60 초 걸음 30 번에 4 ~ 5 번) · `GameModeViewTest.RebuildsOnlyWhenTheViewRevisionChanges` · `MathTest.Float2PerpendicularRight` · `DeterministicRandom32Test.NextInDiskIsUniformAndOrdered` · `LinkAttackTrackerTest.*` · `KlondikeGameModeTest.*` · `CardBattleGameModeTest.*` · `CityGameModeTest.*`.
- 다시 읽기 없애기(`w-stepreload`)를 본다: 바꾼 19 파일의 컴파일(특히 `SharedAssetCacheSubsystem.h` 의 템플릿 · `InputMap::MapDef::cloneWithoutCallbacks` · `AudioSoundPlayer` 의 불완전 형식 `unique_ptr`), `AssetReadTraceTest.*` · `InputMapSourceListTest.*` · `SharedAssetCacheTest.*` · `SharedAssetRefTest.*` · `AssetConditionsTest` 류, 창을 숨긴 체인 한 번 뒤 로그의 `GameInstance.StartPhases` 줄에서 `localizationAndInputMap` · `audioAndCharacterData` · `gameFeatures` 를 앞 값(150 · 123 · 27.5 ms)과 견준다(집계 `scratchpad/ts2/phases.py`), `[CacheStats]` 의 `InputMapSourceList` · `AudioEventLibraryFile` · 카탈로그 종류 줄에서 적중 수가 단계 수만큼 오르는지(실패만 오르면 읽는 함수가 워커 · 비동기 · `acquire` 로 읽어 지문이 늘 낡는 것이다), 입력 맵 적중 때 파싱 경고(`Input.ContinuousTriggerIgnored` 류)가 다시 찍히지 않는 것에 기대는 시나리오가 있는지, 개발 핫 리로드가 쥔 카탈로그 경로에 `Reloaded` 로 답하는 것.
- 장부 고침(`w-left11`)을 본다: 쿠킹 단계의 새 오류 `SceneNavigationCooker.SurfaceOnlyInInactiveLayer`(처음 꺼진 레이어를 선언한 씬 13 개의 프리팹 안 표면 — 나면 표면 자리를 옮긴다), 새 로그 id `ModSession.ClipCodecRefused`, 스냅샷 메시지가 1 비트 늘어 바이트 수를 견주는 테스트(`AckedBaselineCarriesOnlyChangedChunks` 의 `idleBytes + 16` 류), 스마트 오브젝트 후보 순서가 파일 id 순이 되어 거리가 같은 후보의 선택이 바뀌는 시나리오와 예약 세이브의 새 칸 `_position`, 컴파일(`sw::make_shared<const SpawnRequest>` · 컴포넌트의 `REFLECT( HideInMenu, … )` · `Ascending<&ScheduleSlotKey::_objectID, &ScheduleSlotKey::_fileID, &ScheduleSlotKey::_index>` · `VectorUtil::containsBy<&SceneDataLayerDef::_bInitiallyActive>` · `optional<GameObjectReference>` 반환 · `ScheduleSlotKey{ 0, slot, fileID }` · Game 테스트가 include 하는 `Unit/Engine/Animation/TestPlayable.h` 의 유니티 묶음), `GimmickTest.SpawnerHoldsWhileItsLiveCountIsFull` · `SpawnerCountsLiveSpawnsByTheirMark` · `SmartObjectTest.ReservationOutlivesAnUnloadedObject` · `NetSnapshotRevisionTest.PartialBaselinelessSnapshotKeepsWhatTheClientHas` · `ModSessionTest.RefusesClipsOfACodecThatTrustsItsBlob` · `SceneNavigationCookerTest.SurfaceOnlyInAnInactiveLayerFailsTheCook` · `GameModeTest.EveryRuntimeStateFieldIsCarried`.
- 압축 폴더 이동 · CMake(`w-tools`)를 본다: `cmake --preset Ninja-Release` · `Ninja-Debug` · `Ninja-Shipping` · `Ninja-Release-Server` 구성(Foundation 의 `[SW-ThirdParty]` 줄 · Opus 찾기 · `Intermediate/Generated/Reflection/<Engine · Game · Kits · EditorPlugin>/` 폴더가 전과 같은가), Engine.dll · Shipping App 의 링크(zlib · lz4 · zstd · opus · ws2_32), `Foundation_objects` 유니티 묶음에 zlib · opus 헤더가 든 TU, 빌드 뒤 `Bin/ThirdParty` 의 DLL(빈 폴더에서 한 번 · 다시 링크로 한 번)과 다시 링크의 배포 시간, clang-cl 밖의 빌드(Linux 의 libEngine.so `undefined reference to inflate` 류 · Vulkan 백엔드의 `VulkanRHIBarrier.h`), `ctest -R "CompressionCodecTest|VoiceChatCodecTest|UIPreviewLogicTest|InputMapXMLTest|VulkanRHIBarrierTest|ShaderBinaryLocationTest|GBufferLayoutTest|RenderPipelineAssetTest|NetEndpointTest|ReflectionParser.ReflectionStep"`. 메인 폴더의 첫 린트는 cpp-style 이 저장소 전체를 한 번 다시 본다(약 5 분).
- 끊김 판정(`w-hitch`)을 본다: Release 빌드 뒤 `py -3 -m Scripts load-budget fill` 로 panels_documents · panels_play 를 다시 잰다(구간 31 개가 생겨 예산 줄이 빈 줄로 읽힌다. 두 시나리오의 끊김 판정은 이 측정이 처음 보인다 — `panel_materialgraph.json` 으로 167 ms 가 여는 프레임인지 가린다), `Scenario.load_check` 체인에서 새 구간 단계가 도는지.
- load 가 `WINDOWS_OK` 뒤에 도는지 본다: `bash Scripts/verify/preflight.sh --no-linux --dry-run` 의 차례(flaky → 통과 기록 줄 → load → tidy → periodic)와 실제 실행에서 `WINDOWS_OK` 줄 뒤의 `[load]` 줄.
- 동적 메시 탄젠트를 본다: `MeshDynamicTangentsTest.*` · `ClothLODTest.*` · `GPUMeshVertexPoolCopyTest.*`, `Hash::compute<HashAlgorithm::Local>( uint64, uint32 )` 의 오버로드 해석, 부하 보고의 `GT.Mesh.dynamicWeldSorts`.
- 줄 구조체를 본다: `ComputeShaderParametersTest.*` · `StructRowsTest.*` · `ShaderBindingValidatorTest` · `WaterRippleRendererTest`, `AudioGraph*` · `Rig*` 단위 테스트, GPU 컬링 · VFX · 머리카락 · 물결 · 프로브 시나리오와 4 백엔드 골든, 농장 자동 플레이 시나리오, GCC · emcc · NDK 의 `StructRows` 단언, 선언 줄에서 읽는 CMake 명단(`sw_read_declared_libraries`).
- UI 글 배치를 본다: `FontSubsystemTest.*`, `TextLayoutEngine::openFaces` 를 바꾼 13 파일의 컴파일, push 뒤 `ctest -L ^load$ -R testbed.load.ui_widgets` → `counters.py "ui_widgets" "Job\.UI|UI\.TextLayout|Task\."`(`bodyMicros / 120` 은 3 ~ 8 us 를 기대한다. 15 us 면 면 조회를 줄이고, `bodyMicros` ≈ `callerBodyMicros` ≈ Shape 면 워커가 못 가져간 것이며, `Job.UI.Paint` 가 2.15 ms 보다 크면 나누기를 접는다 — `UIPaintContext.cpp` 의 두 자리), fracture_warm 은 `maxscopes.py "fracture_warm" 2000 "fractureApply"`(`reports/w-perftext.md`).
- 확장 지점을 목록 하나로 줄인 것을 본다: 리플렉션 생성(`AutomationExpectParams` 의 비교 칸 · 번호 칸이 사라진 컴포넌트 29 개 · `RenderPipelineFeature`), GCC · emcc · NDK 의 `RHIPlatformBackendTable`, `MaterialPackingTest.ShaderTypeFromReflection` · `CharacterPrediction` · `MountPrediction` · `MovementRewind` · `VehicleInput` · `AutomationStepArgsTest` · `PartyComponentTest` · `SubsystemSimulationStateTest` · `EditorUICommandQueueSubsystemTest`, 길들이기 · 탈것 · 상호작용 시나리오, Vulkan 골든, 부하 시나리오의 이동 스코프(걸음마다 버튼 이름을 찾는 비용).
- 허브 복귀를 본다: `GameFlowTest.ReplacedSceneContentStartsOnce`, `ctest -R Scenario.hub`(복귀 한 번에 `WesternGameMode.Opened` 와 내비메시 굽기가 한 줄씩인지).
- 가방 명령이 반사 함수로 바뀐 것을 본다: `InventoryCommandTest` · `RemoteCallTest` · `AppearanceReplayKeyTest` · `EquipmentEffectsTest` · `ItemWorkshopTest` · `ShopPurchaseTest` · `InventoryEquipSlotWidgetTest` · `CraftingTest`, 시나리오 `inventory*`(특히 `inventory_replay_read_only`) · `shop_offline` · `crafting` 의 기록 → 재생 구간, 명령 함수의 반사 호출기(`optional<열거>` 반환 · `string_view` 인자), 염색 · 줍기 뒤의 외형 · 넘친 아이템 처리.
- 로그라이트 · 플래그 선언을 본다: `RunUpgradeCatalogTest` · `ActionRogueRunTest` · `FlagTableTest` · `GameFlagsTest`, `Scenario.game.mask_relay`, `FlagName.h` 의 `ENUM()` 반사 생성.
- 지오메트리 원형을 본다: `PassTypeExecutorTest` · `FrameViewResourcesTest.MeshOutlineRunsOnlyInSceneEffectViews`, 4 백엔드 골든(외곽선 · 깊이 프리패스 · 왜곡 · 가중 누적이 닿는 장면).
- 화면의 `onCommand` 사슬이 반사 함수로 바뀐 것을 본다: `ConfirmDialogTest` · `MainMenuTest.CommandsOutsideTheStackAreRefused`, 새 `REFLECT( Abstract )` 화면 8 곳의 반사 호출기, 옵션 메뉴의 닫기(`RequestClose`).
- 그림을 본다: camera_shake · mesh_modifiers · rig_debug_panel · kaykit_rig · taa_line_grid · sky_clouds · pixel_town_slice · water_wake · content_thumbnails · wild_west 동물 · TAA 앨리어싱 제외.
- 배틀로얄 · harvest_valley · sea_voyage · 대시 · forward_multisample(검증 레이어) · 자기 몸 예측 · 마을 규칙 · `imported` 제거 재임포트를 확인한다.
- 비어 있는 시나리오 값을 채운다: 화면 분할 이탈 · 클론다이크 씨앗 · 슈터 · JRPG · 사냥 흥정 · 서부 · 서식지 상실 · 틸트 시프트.
- DX11 · GL 가상 그림자 첫 실행, water_wake 의 `RHI.ValidationHazard`, pass_visibility · vfx_gpu_mesh_slots(dx11 검증)를 본다.
- `load/locomotion_2d` 가 8 명을 그리는지, `impostor_forest` 여유를 본다.
- 슈터 적 풀링: enemy_death · dismemberment · effect_pool.
- 후처리 · HDR · screen_rotation · 렌더 텍스처 뷰를 돌린다.
- 에디터 콘텐츠 브라우저 시나리오를 돌린다.
- `pixel_gallery` 타일 텍스처를 `import-assets --textures` 로 만들어 커밋한다.
- play_reload · capture_window_minimized · `AutomationHotReloadStepsTest.*` 를 본다.
- dev_feature_reload 와 웹 · Android 정적 링크의 `DevFeature.Attached` 를 본다.
- 모듈 관리: configure 출력, `Fuzz.SaveHeader.Smoke`, Server 개발 콘솔, `module.reload SWGame`.
- `Web-Release` · `Android-Release` 링크를 본다.
- Dawn 시나리오 체인과 `web-package-check` 를 돌린다.
- `server-image` 를 돌린다.
- `render-doc-inspect --png` 를 돌린다.
- 빌드가 린트보다 먼저다(`w-nfuncs`): 메인 폴더의 `build/Cache/AssetReferenceFields.generated.json` 이 옛 키(`listOwner` · `listField` · `listWriteTargetField`)라 빌드가 다시 쓰기 전에는 린트가 `owners 가 없거나 list 가 아니다` 로 멈춘다. 이어서 스키마 해시 · 다이제스트를 기대하는 단위 테스트, 직렬화 이름이 든 골든 · 세이브 · 쿠킹본, 병합에서 다시 적용한 쌍(통합 쪽이 갈라진 뒤 들인 옛 꼴 128 개 포함)의 컴파일을 본다.
- Kind → Type 개명(`w-kindtype`)을 본다: 3,644 파일의 컴파일, 리플렉션 핵심의 `Category` 멤버(`IContainerWrapper.h` · `PropertyInfo` · `TypeDesc.h` · `TypeRegistry` · `ContainerVisitor` · `ReflectionParser` 와 `CodeGenerator.cpp` 가 내는 글 `sw::ContainerCategory` · `getOfCategory` · `PropertyMetadataTextType`), 쿠킹본 · 캐시가 한 번 다시 구워지는지(칸 이름 해시 · `CookReflectionDigest`), 메인 폴더의 `build/rename-symbol/external-identifiers.json` 캐시를 지우고 다시 짓는다.
- 매직 리터럴 상수화(`w-baseline` · `w-baseline2`)를 본다: 563 + 176 파일의 컴파일(익명 네임스페이스 새 상수의 `-Wunused-const-variable` 과 기반 클래스 멤버에 가리는 상수 · `constant::invalid_index::kInt32` 의 형식 · `Duration` 상수와 `.toSecondsFloat32()` 6 곳 · 구조체 안 `static constexpr float2/3/4` · `SteamReceiptValidator` 의 `static_assert` · `WesternCatalog` 의 `assign` · `MathUtil::abs` 정수 2 곳 · `DebugHUDSectionWriter.inl` include · `DXGIAdapterUtil::findPreferredAdapter` 2 곳), 식을 바꾼 곳(`StressTestMoverComponent::setTarget` 인자 · `MatgoGame` 특별한 장 표 · `SteamReceiptValidator` 의 `parseTime` · `StringUtil` 서로게이트 → `CharUtil` · `TextMeasureCache` 의 insert · `Archive.h` 의 `_reserved` · 실수 식 7 곳), 골든.
- 분기를 표로 모은 것(`w-switch` · `w-switch2`)을 본다: `TestGimmick.cpp` · `TestCaptureField.cpp` · `TestInterpToMovement.cpp` · `TestSequenceAsset.cpp` · `TestSequenceEditModel.cpp` · `TestComponentAssetPathUtil.cpp` · `TestMetricRegistry.cpp` · `TestPhysicsShapeScale.cpp`(`PrimitiveHalfExtentsFollowShapeType`) · `TestTelemetrySchema.cpp` · 리치 텍스트 테스트, 시나리오 `time_ability` · `projectile_surfaces`, 리플렉션이 `PROPERTY( Transient ) vector<const BindingInfo*>` 를 받는지, 끝 표식 `Count` 를 더한 반사 열거(`CrumbleState` · `CaptureReleaseMode` · `TelemetryFieldType`)와 지운 반사 열거 둘(`AssetPathValueType` · `MetricRegistry::Type`)의 생성 코드 · 스키마 덤프 · 골든, `ReflectionMacros.h` include 를 뺀 `MetricRegistry.h` 를 쓰는 3 파일(`ServerObservability.cpp` · `OpsHTTPEndpoint.cpp` · `NetSessionSubsystem.cpp`)의 컴파일.
- 귓속말 탈퇴 정리 백필(`w-whisper`)을 본다: `UnitTests.OnlineKits` 의 `LoginStoreLogicTest.AccountDeletedBeforeTombstonesGetsDeletionHooks` · `DeletionWaitsForGraceAndCanBeCancelled` · `DeletionQueuesSkipStuckHeadEntries` · `ChatLogicTest.AccountDeletion*`.
- 다시 읽기 없애기 2 차(`w-stepreload2`)를 본다: 링크와 리플렉션 생성(`AssetReadType`), 새 케이스 4 개와 앞 커밋의 7 개, `GameInstance.StartPhases` 의 `localizationAndInputMap` · `subsystems` · `audioAndCharacterData` · `firstScene`, `[CacheStats]` 의 `AppearanceFolderRead` · 자동 저장 · 미니게임 · 통계 · 등급 줄, 사용자 언어가 기본 언어와 다를 때 설 때마다 다시 읽는지.
- 확장 지점 5 차(`w-extpoints5`)를 본다: 리플렉션 생성기가 `ENUMERATOR( Text = … )` 9 개를 처음 처리한다(먼저 볼 곳 `CodeGenerator.cpp:883-908`), 엔진 서비스 없이 부르는 `getEnumText`(`PluralCategory` · `LoadBotPacing` · `LoadBotExecutor`), 서버 · Linux · 웹 컴파일, 단위 목록(`reports/w-extpoints5.md`).
- tidy 단계(`w-tidy` · `w-tidystage`)를 본다: `.clang-tidy` 가 바뀌어 `TidyCache` 가 모두 무효다(첫 전체 tidy 의 캐시 적중 0), tidy 가 `%TEMP%/sw-pinned-tree` 의 고정 트리에서 돈다(만들기 136 초 — git-lfs 가 PATH 에 없으면 `FAILED 고정한 트리를 만들지 못했다`), 시작 줄 `[tidy] 진단 N 건 가운데 K 건은 <sha> 뒤 바뀐 파일의 것이라 가린다` 와 `STALE` 결과, 실행기 · 단계 정의가 바뀌어 다음 묶음 검증이 모든 단계를 다시 돈다.
- 구간 기록(`w-framestats` · `w-tools2`)을 본다: `ctest -R "AutomationFrameStatsTest|FrameProfileSessionSubsystemTest|FrameProfileReportTest"`, 구간 기록의 `worstMs` 다섯 칸과 `worstFrameScopes`(옛 빌드의 기록은 `KeyError('worstFrameScopes')` 라 부하 측정 넷은 빌드 뒤에 돌린다), push 뒤 `touch build/Ninja-Release/Testing/Logs/framestats.start` → `ctest --preset Ninja-Release -L ^load$ -R testbed.load.kit_round_action` → `py -3 -m Scripts load-budget check --since build/Ninja-Release/Testing/Logs/framestats.start` 의 kit_round_action 줄 → `kit_nightswarm.json` · `kit_ruintrial.json` 의 `worstFrameScopes`(명령은 `reports/w-framestats.md` 3 번), 병합한 작업 폴더의 첫 린트가 색인 · inspect 캐시를 모두 다시 짓는다(`lint --all` 5 ~ 10 분 한 번), 빈 빌드 폴더 `.ninja_log` 의 이미지 링크 줄 8 개.
- 장부 고침(`w-left10`)을 본다: `GameCatalog` 의 `KeyType = CatalogKey<ItemDef>` 첫 컴파일, `MatchQueueSettings::_registryRefreshPeriod` 필수 칸(설정 2 파일), `VectorBase::data()` CRTP, 반사 `uint16` 칸, 인벤토리 상태 바이트의 칸 차례(옛 세이브), `ShooterPawnNetState` 복제 칸, `bash Scripts/verify/preflight.sh --until load`(push 를 막지 않는 단계도 고르면 돌고 멈춘다), LaneBattle HUD 를 눈으로 본다, 새 테스트(`reports/w-left10.md`).
- 장부 고침(`w-left12`)을 본다: 새 로그 id 넷, 레이어를 켜는 시나리오의 새 경고 `LayerGeometryOutsideNavmesh`, `TileBytesMalformed` 0 회, 새 테스트 6(`RecastNavMeshTest` · `NavTileStreamingTest` · `GlyphAtlasTest` · `SceneNavigationBakeTest` · `GimmickSpawnerReplayKeyTest` · `NetSnapshotRevisionTest`).
- 층 재정리 1 차의 남은 몫(`w-layer2` · `w-layer3`)을 본다. 바뀐 데이터: Trade 설정의 `_inviteTimeout` · `_idleTimeout` 이 `_session` 아래로 갔다(`Hub.online.json` · `LoadBot.online.json` 과 저장소 밖 서버 설정), `Hub.online.json` 의 `admin` 이 `_roleLimit` 꼴이 됐다, 씬 손 편집 12 개와 소리 · 배속 액션 칸을 옮긴 `nile` · `skirmish` · `iron_front`, 시나리오 16 편 24 줄의 봇 세워 두기 명령, 미니게임 줄의 `catalogs` 속성 49 개 삭제. 바뀐 동작: 씨앗 0 은 판 디렉터 전부에서 읽기 오류다, 상태 로그 기본 0, Economy `_bAcceptSandboxReceipts`, Mailbox 테스트 보관 1 일, 도시 카탈로그 참조 표 줄을 지우면 까닭 없는 로드 실패, 빈 액션 이름으로 의도 칸 번호가 한 칸 당겨진 입력 기록, `IItemCollector::addItemToBag` 이 빈 아이템 id 에 `NoRoom` 으로 답한다. 컴파일이 처음 볼 자리: `UIViewModel::set` 의 값 인자 변환 316 곳(넓은 수를 좁은 칸에 넘기는 경고), `AdminRoleLimit` 의 열거 값 `EnumArray` · `Units = h` 리플렉션, `PROPERTY( Transient ) vector<GameModeViewBatch>`, 종류 선언 매크로가 펼쳐지는 28 헤더, .cpp 를 지운 `REFLECT` 뷰모델 17 개, `Wallet.h` 의 `template <auto …>`, `CatalogRuntimeEditModel<T>` 를 물려받은 `SW_EDITOR_API` 형식(병합에서 옮긴 `KartItemTableEditModel` 포함), `KartMarkerType::Count`. 테스트 · 시나리오 목록은 `reports/w-layer2.md` 「확인 명령」 · `reports/w-layer3.md` 「통합에서 볼 테스트」.
- 게임 기능(`w-feat7`)을 본다: `LoadBudgets.json` 의 `editor.load.net_kits` 줄을 빌드 뒤 `load-budget fill` 로 채운다, `raid_coop_first` · `raid_coop_second`(보스 `BossTrilobite` 가 16 m 에서 초당 2 발 — 자동 플레이가 지면 `_burstDamage` · `_burstInterval` 을 고친다), 적 상태 바이트의 SENM 칸 셋(호환), 에디터 UI PSO 의 다시 만들기 · 되돌리기(`imgui.hlsl` 을 고쳐 Ctrl+F8 한 번), 시나리오 `destruction_preview` ⑤, 새 `REFLECT` · `PROPERTY` 의 반사 생성물, 프리팹 `_base` 두 단, 단위 테스트 목록(`reports/w-feat7.md`).
- 병합에서 손으로 맞춘 곳을 본다: `ExtractionRaidViewComponent.cpp` 의 `formatHUD`(풀지 않은 메시지를 캐시 구조에 얹었다), `AutomationFrameStats.h` 의 가장 긴 프레임 두 칸, `KartTrackEditModel.cpp` · `RhythmChartEditModel` 의 `_runtime`, `SmartObjectScheduleSlotProvider.cpp`, `MeshFractureUtil.cpp` 의 `kCollinearOffset`, 공백 배치를 다시 얹은 52 파일(`reports/integ.md` 덧붙임 16).
- 범위 선택(`w-affected`)을 본다: gpu-release 가 바뀐 소스가 닿는 시나리오를 범위에 넣는다(`Verify.json` 의 `_gpuSourceReachWide` 40 — 지난 100 커밋 합 +1817, 보통 커밋은 +58 이하). 첫 묶음 검증에서 changed · gpu-release 가 고른 수와 시간을 본다.
- 진행 파일 입구(`w-progress`)를 본다: `PlayerStatsSubsystem.h` 의 정적 멤버 템플릿(`openProgress` · `saveProgress` · `resetProgress` · `refuseProgress`)을 키트 DLL 이 인스턴스화하는 것과 private 정적 함수의 내보내기 · 새 include `GameSubsystems.h`, `ExtractionRaidStash.cpp` 의 `StorageVault` 인스턴스화(`GameModeComponent` 는 앞 선언뿐), `ProgressFileStartCheck.h` 없이 닫혀야 하는 테스트 넷, `ProgressFileRefusalTest.*` · `ProgressionCatalogsTest.*` · `JRPGGameModeTest.*` · `MonsterHuntGameModeTest.*` · `MechArenaGameModeTest.*` · `ActionPlatformerGameModeTest.*`, 진행 읽기 차례가 앞당겨진 JRPG · MonsterHunt · BossRaid · BeastHunt 와 디렉터를 여는 단위 케이스가 없어진 BeastHunt · BossRaid · ExtractionRaid · Survivors 의 키트 시나리오(beast_hunt · boss_raid · scrap_run · survivors).
- 현지화 표를 다시 모은다: `App --gather-text -loc-project=all` → `--check-text`(병합에서 에디터 표 셋을 `rewrite-localization` 으로 다시 쓰고 번역 해시 둘을 손으로 맞췄다).
- 주기 검증(`0c5f0240298`)에서 진 줄을 다음 묶음 검증의 시작 줄 `[periodic] [Changed] 졌다:` 에서 본다.

## 4. 리플레이

- Windows 에서 기록한 `.swreplay` 를 WSL 에서 재생해 본다.

## 7. Linux(사용자가 요청할 때)

- `linux-verify` 를 돌려 진 것을 고친다(TestNetTransport · include 대소문자 · dzn · 시퀀서 · 에디터 입력 초점 · theme_park · lavapipe blend · screen_rect_view · 오디오 3 TU · Debug 긴 테스트 시한).
- `.linux` 골든을 다시 뜨고 editor.flowterrain GL 크래시를 본다.
- Linux · Android clang 빌드에서 `-Wthread-safety` 경고가 없는지 본다(`SW_GUARDED_BY` 를 붙인 `LoopbackNetworkState` · `StreamMessageEndpoint::Connection`).
- 스킬 `linux-verify` 의 "머리 상수" 자리가 지금 파일과 맞는지 본다.

## 8. 플랫폼 · 실기기

- Web-Shipping 의 `web-package-check` 와 `web/dominput` 시나리오.
- 웹에서 물 픽셀 단계의 텍스처 칸 수를 재고 물결을 읽게 한다(지금 웹은 물결을 읽지 않는다).
- `wss://` 세션을 실제 브라우저 · 서버로 돌린다.
- Android 실기기: 패키지 기동 · 회전 · 터치 · 클립보드 · AAudio · IME.
- 실장치에서 Vulkan AMD 브레드크럼 · 타임스탬프 슬롯을 본다.
- PostgreSQL · RESP 로 `OnlineLoadBot ledger_mix` 를 돌린다.
- Linux ARM64 전용 서버를 실기에서 확인한다.

## 사용자에게 받을 것

- 가면 릴레이 한국어 번역 21 줄을 훑어본다(`hub/ko.translation.xml`).
- 손으로 받을 에셋: KayKit itch 전용, 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle(`asset_sources.md`).
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 키, 인코더 라이선스, 공유 DDC, Git LFS · 이력 다시 쓰기, 원본 저장소, 외부 CI, 서버 호스팅.
- 연령 정보를 서버에 모을지 정한다(확률 상품 검사).
- 캐시 상점의 실제 결제 연동 여부.
- 훅 규칙 두 줄(`b0887f2fd12` — `HookRules.json` 의 보안 알림 경로 식 · `test_tool_policy.py` 의 표본 경로)이 "사용자 승인" 으로 적혀 push 됐다. 승인한 것이 맞는지 확인한다(거절 규칙은 바뀌지 않았다).
