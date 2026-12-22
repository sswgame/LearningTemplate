# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결

- 이 물결은 작업자를 병합 · 검증 담당 포함 9 명까지 띄운다(사용자 결정 2026-12-20, 이번 세션만).
- 순서(사용자 지시 2026-12-20): ① preflight 통과분을 push 한다 → ② 이 파일의 끝난 줄을 정리한다 → ③ `Source` 전체를 성능(1 ms 넘는 비용) · 과설계 최소화 · 과분할 최소화 · 단일화 / 공통화 기준으로 다시 리팩토링한다(작업자 갈래로 나눠 띄우고, 폴더별 `code-simplifier` 를 돌린다).
- ③ 은 cpp 합치기 · 미독 파일 읽기로 갈음하지 않는다. 성능은 1 ms 넘는 비용을 측정해 고치고, 단일화 · 과설계 최소화는 같은 일을 하는 형식 · 함수 · 검사를 `Source` 전체에서 찾아 합친다(사용자 지적 2026-12-22).
- 남은 고침은 폴더마다 갈래 하나가 성능 후보 · 단일화 후보 · 감사에서만 읽은 파일 · `code-simplifier` 기준을 한 번에 처리한다(같은 파일을 두 번 열지 않는다).
- 1 ms 넘는 비용은 측정표(항목 · ms · 전후)를 만들어 큰 순서로 20 개를 먼저, 이어서 전부 고친다(사용자 지시 2026-12-19).
- clang-tidy 진단 362 건(`615899a010` 기준)을 고친다.
- 1 ms 측정표(Release · D3D12, `615899a010`, load 시나리오. 고친 뒤 값을 옆에 적는다). 먼저 측정 결함을 고친다: p95 가 99.95 ms 에서 잘림(`FrameProfileSessionSubsystem.h:49`), 패널 · 애니메이션 · `submitGraph` 안 스코프 없음, hierarchy8000 의 Load 창이 준비 구간을 덮음.
  - `GT.Editor.step.panels` 146 ms(8000 선택. 혼합 값 판정 · 하이어라키)
  - `GT.GPUScene.build` 17.5 ms(인스턴스 20 만. `patchBatchMembership` 13.1 · `publishInstances` 4.3 을 바뀐 배치만)
  - `GT.Animation.evaluate` 14.6 ms(외형 교체 50 명)
  - `GT.Editor.commandEnabledState` 8.1 ms(명령 켜짐 결과를 선택 리비전으로 캐시)
  - `CharacterAppearanceComponent` 틱 6.7 ms CPU 합(400 명, 리로드 폴링 제거)
  - `GT.Navigation.writeAgents` 3.0 ms · `GT.Physics.moveCharacters` 2.35 ms(개수 비례, 감시)
  - `RT.Packet.submitGraph` 1.3 ~ 2.2 ms · `RT.PrepareHook` 1.9 ms(스코프부터)
  - `RT.Deform.preparePool` 1.1 ms(스킨 팔레트가 없으면 `collectSkinInstances` 를 건너뜀)
  - `GT.TextureStreaming.recordScreenSize` 1.1 ms(여러 프레임에 나눔)
  - load 시나리오가 밟지 않는 게임플레이 키트 · 에디터 패널 · 온라인 · UI 는 따로 잰다.
- 단일화(`e12595caf2` 조사): 열거 옆 이름 · 행 표를 키 표로(24 곳), XML 자식 손 루프를 `XMLNode::children` 으로(18 곳), 글자 범위 판정을 `CharUtil` 로(19 파일), 정렬 벡터 키 찾기 도우미(37 곳), 시선 방향, 컬링 통계, Hub 세션, 승패 표시, 등록 이름 목록, 에셋 저장, 테스트만 구현하는 확장점, BOM 제거 읽기.
- 참조 없는 함수 후보 461 개(1674 줄): 연결이 빠진 기능(`resetCircuit` 등)은 연결하고 나머지는 지운다. 하나씩 원문과 호출처를 확인한다.
- 리플렉션 옵션은 매크로를 늘리지 않고 지정자로 쓴다(사용자 지시 2026-12-22).
- friend TestAccess 는 Core 6 파일만 남긴다(사용자 결정 2026-12-20).
- 소스 트리의 `DerivedData` · `LocalState` 는 최상위가 아니라 `build/` 아래(구성 공용)에 둔다. 옛 `DerivedData` 는 지우고 `LocalState` 는 옮긴다(사용자 지시 2026-12-22).
- 헤더 하나를 cpp 둘 이상이 나눠 구현하는 곳을 `Source` 전체에서 하나로 합친다. 라이브러리 래퍼 · 플랫폼 종속 구현은 뺀다. 헤더의 구현을 cpp 로 내리는 일은 하지 않는다(사용자 지시 2026-12-22).
- 파일을 나누지 않고 새 헤더를 만들지 않는다. 작은 파일을 합치는 것만 한다(사용자 지시 2026-12-22).
- 보류(사용자 지시 2026-12-22): `REFLECT_CONTAINER` 삭제 여부(제품 사용 0 곳).
- 과분할 후보를 모두 고친다(사용자 결정 2026-12-18): 남은 것은 c20(Vulkan · DX12 의 bindless 표와 잠금)이다.
- 갈래 `w-r2`(`b12c0defc7`, 리뷰 승인)에서 헤더 함수 17 개를 cpp 로 옮긴 커밋은 버리고 나머지 커밋만 main 에 가져온다. 미독 파일은 폴더 갈래(60 파일 안팎)로 계속 읽는다.
- `Source/Engine` 에서 아무도 안 읽은 나머지 341 / 2140 파일(Input · Visual · Text · Window · Presentation · Network · Localization 등)을 읽고 고친다.
- `Source/Game/Framework/Kits/Genre` 에서 아무도 안 읽은 102 / 442 파일을 읽고 고친다.
- `Source/Core` 20 · `Source/Foundation` 8 · `Source/Editor` 3 파일(아무도 안 읽음)을 읽고 고친다.
- 12-15~16 감사에서만 읽은 1089 파일(Engine 353 · Editor 283 · Core 276 · Foundation 139 외 38)을 ③ 갈래에서 다시 읽는다.
- 폴더별 `code-simplifier` 를 `Source` 전체에 다시 돌린다(폴더가 겹치지 않게, 하위 폴더 60 파일 안팎).
- 참조 없는 에셋 약 2600 개 중 이름 · 폴더로 읽는 것을 가르고 나머지를 지운다.
- Content 배치 ④: 옮긴 원본 149 개의 산출물을 원본 장부와 대조하고 빠진 것을 다시 임포트한다.

## 0. 감사에서 남은 것

- 보안: 감사 033-9 `LiveLinkFaceComponent.cpp`: 첫 유효 송신자 고정, 유한 값만 [-1,2] 로 자르기, 포트 0..65535 밖은 오류.
- 보안: 감사 040-5 `FractureNetworkSync.cpp`: `kMaxDriveTargets` 초과와 비오름차순 groupID 를 Invalid.
- 감사 104-11 `ReflectionMacroScan.cmake`: cmake/Modules/Build/ReflectionMacroScan.cmake:16-24, ReflectionCodeGen.cmake:24-71 — configure 마다 리플렉션 입력 파일 전부를 읽는다(mtime 캐시 없음). "측정 후" 항목인데 cmake 실행 금지라 측정하지 못해 고치지 않았다.
- 감사 015-7 `ReflectedDevEntrySubsystem.cpp`: 이름→Subsystem 캐시(스코프가 바뀌면 비움) 또는 스코프에 이름 조회 함수.
- 감사 016-7 `AutomationUserDataRoot.cpp`: 전역 변수 등록에 "상태 경로" 표지.
- 감사 016-8 `AutomationPerBackend.cpp`: 감시 값 등록에 "백엔드 의존" 칸.
- 감사 016-15 `AutomationUserDataRoot.cpp:74-80`: 최소 간격(예: 1 초) 안에서는 지난 값을 돌려준다.
- 감사 018-8 `SceneNavigationCooker.cpp`: 런타임의 레이어별 내비 기대를 확인하고, 표면 타입 수집만 전 레이어로 하거나 지금 동작을 주석으로 못박는다.
- 감사 020-9 `AssetImportDigestUtil.cpp`: -gv_profileFrames 대신 전체 임포트 시간을 재고 묶음 트랜잭션 검토.
- 감사 020-12 `EditorContentScan.cpp`: static 제거(호출마다 join) 또는 호출자가 폴더를 한 번 만들어 넘긴다.
- 감사 021-7 `ModelImportMaterial.cpp`: 모델당 한 번 읽어 넘긴다.
- 감사 023-11 `EditorIconGlyphTable.cpp`: 글리프는 `unordered_map<hashed_string, uint32>`.
- 감사 023-13 `EditorPanelRegistrySubsystem.cpp`: 원본 수정 시각이 같으면 지난 해시를 쓴다.
- 감사 025-4 `PropertyDrawerSubsystem.cpp`: `EditorVirtualList`.
- 감사 027-16 `AnimationGraphPanel.cpp`: 위젯이 고친 때만 복사.
- 감사 028-3 `DataTableViewModel.cpp`: `DataInheritanceAssetSource` 를 주거나 상속 단추를 숨긴다.
- 감사 028-5 `ContentBrowserPanel.cpp`: `selectFolder` 가 빈 경로를 거절.
- 감사 028-6 `ContentBrowserCollectionStore.cpp`: 입구에서 한 번 정리.
- 감사 028-8 `AudioMixerViewModel.cpp`: 그 자리에서 `editWatchValues() = AudioMixerWatchValues{}`.
- 감사 028-9 `CatalogInheritanceView.cpp`: 부모 파일 결과를 에셋 id 로 캐시.
- 감사 029-7 `MaterialPanel.cpp`: `parseInt` 실패면 `drawUnreadableValue`.
- 감사 029-9 `MaterialGraphViewModel.cpp`: 바뀐 노드만, 하위 그래프는 에셋 세대 캐시.
- 감사 029-11 `InputMapPanel.cpp`: 바인딩 판 · 장치 종류가 같으면 캐시.
- 감사 029-15 `InspectorViewModel.cpp`: `requestSceneEdit` 한 길.
- 감사 030-16 `CollisionResponseEditModel.cpp`: 줄이 있으면 값이 같아도 지운다.
- 감사 030-19 `PackagingViewModel.h`: 삭제.
- 감사 030-20 `PackagingPanel.cpp`: 주석 갱신.
- 감사 031-6 `TileMapPanel.cpp`: 칸이 작으면 테두리 생략, 놓을 때 히스토그램.
- 감사 032-11 `TerrainBrushViewModel.cpp`: 지형 AABB 로 광선을 자르고(DDA) 같은 광선은 결과 재사용.
- 감사 032-12 `EditorViewportRayPick.cpp`: 본 팔레트 월드 상자를 프레임 안에서 재사용.
- 감사 032-13 `UIPreviewPanel.cpp`: 감시가 켜졌을 때만 부른다.
- 감사 033-2 `BillboardVisualizer.cpp`: 오브젝트 ID 집합으로 검사.
- 감사 033-3 `FacialAnimationComponent.cpp`: 디코드 결과(진폭 포락선) 캐시 또는 비동기 디코드.
- 감사 033-4 `SpriteAnimatorComponent.cpp`: 틱 첫머리에 한 번 찾아 `updateSpriteFrame`·`applyTransformKeys` 에 넘긴다.
- 감사 033-5 `SkeletalAnimatorComponent.cpp`: `_mapClip` 값을 바꿀 때 `_mapTrackToBone.clear()` 하거나 키를 클립 내용 ID 로.
- 감사 033-6 `PoseAfterimageComponent.cpp`: nullptr 이면 `_bVisible = false`.
- 감사 033-7 `AnimationBoneMaskDef.cpp`: `StagedRead::into` 로 읽는다.
- 감사 033-8 `AnimationClip.cpp`: 비감소가 아니면 malformed 로 거절.
- 감사 035-4 `AssetLoadTable.h`: 삭제자 / `forEachLive` 에서 지운다.
- 감사 035-6 `DDSLoader.cpp`: 읽을 때 알파를 255 로 채운다.
- 감사 036-1 `AudioEngine.cpp`: 지속 0 이면 `_fadeGain = target`, 회귀 테스트.
- 감사 036-2 `AudioEngine.cpp:228`: 실사용 용량과 비교.
- 감사 036-3 `AudioClipData.cpp:237-241`: 재시도 간격 또는 세대.
- 감사 036-4 `AudioEngine.cpp:1704-1733`: 가중치 0 제외.
- 감사 036-5 `AudioEffect.cpp`: 스냅샷 대상에서 거절하거나 최대 창 선할당.
- 감사 036-6 `AudioSubsystem.cpp:822-833`: 호출자 계약 확인 뒤 removeEmitter + 무효 id.
- 감사 036-7 `AudioVorbisDecoder.cpp:163-171`: 탐침이 성공한 크기를 기억.
- 감사 036-8 `AudioStreamSource.cpp:135-160`: `kChunkFrames` 안이면 앞으로 디코드.
- 감사 036-9 `AudioEffect.cpp:686`: 켤레 대칭으로 257 칸.
- 감사 037-1 `XAudio2AudioBackend.cpp`: 둘 다 검사해 실패 반환.
- 감사 037-2 `DeterministicRunSubsystem.cpp`: 해시에 넣는다.
- 감사 037-3 `AlsaAudioBackend.cpp`: 시작 때 0.
- 감사 037-4 `ConditionExpr.cpp`: 세대 저장.
- 감사 037-6 `ModuleSubsystemRegistrar.h`: 전부 게시한 뒤 reportFatalError.
- 감사 037-7 `SceneAudioSubsystem.cpp`: 주석 삭제, 한쪽 증가 제거.
- 감사 038-1 `RagdollComponent.cpp`: 바디 없으면 버린다.
- 감사 038-2 `RagdollComponent.cpp:212-220`: 강화 검사.
- 감사 038-3 `FitPartDef.cpp`: 이름 확인.
- 감사 038-4 `PairedAnimationComponent.cpp:67`: 초기화.
- 감사 038-5 `PairedAnimationSystem.cpp:150-151`: 0xFFFFFFFF 를 InvalidSnapshot 으로 거절.
- 감사 038-6 `CharacterPoseUtil.cpp:27`: 전체 이름/부모 비교 또는 스켈레톤 id.
- 감사 038-8 `AppearanceGeometryCut.cpp:79,166`: SW_ENSURE.
- 감사 038-9 `CharacterSurfaceState.cpp:75-80,130-142,260-284`: 지연 할당 · 더티 영역.
- 감사 038-10 `IFitOperator.cpp:48-90`: 공간 해시.
- 감사 038-11 `MeleeSweepHistory.cpp:64,74-84`: 링 버퍼.
- 감사 038-12 `PoseModifierComponent.cpp:703`: 캐시.
- 감사 038-13 `CharacterDataReader.h`: private + 팩터리.
- 감사 039-5 `DebugOverlaySubsystem.cpp`: `assignFormatTruncated`.
- 감사 039-6 `ClothComponent.cpp`: 오류별 깃발, 풀리면 해제.
- 감사 039-7 `AssetPath.h`: 삭제하거나 `AssetPaths` 가 쓰게 합친다. 문서 쪽(AssetLoading.md:23 의 `DomainTable::split`)은 이 갈래에서 고쳤다.
- 감사 039-8 `CompressionCodecInfo.cpp`: 스레드별 재사용.
- 감사 039-9 `AssetPaths.cpp`: 도메인 수 원자값으로 먼저 탈출.
- 감사 039-10 `AssetPaths.cpp:283-295`: 상한 또는 LRU.
- 감사 039-11 `ClothComponent.cpp:440-465`: 멤버 재사용.
- 감사 040-1 `F:852-857`: `getEventCount()` 가 오른 사건만 기록.
- 감사 040-2 `F:852-857`: 확인된 번호까지 자르기, 권한 없으면 안 쌓기.
- 감사 040-3 `F:887-893`: bool 로 바꿔 미적용.
- 감사 040-4 `DestructionState.cpp`: `DestructionDamageEvent::isFinite()` 한 곳.
- 감사 040-6 `PolygonFractureUtil.cpp`: 점 유한 검사 + `!( area > 0 )`.
- 감사 040-7 `F:978`: 도우미 하나.
- 감사 040-8 `F:661-702`: 재시작 때 초기화.
- 감사 040-10 `PackManager.cpp`: 도메인 목록 캐시.
- 감사 040-11 `DestructionState.cpp:296-309`: 삭제 또는 `severLeaf` 로 합치기.
- 감사 041-2 `BuoyancyComponent.cpp:97-99,`: 질량×|상대속도| 로 자른다.
- 감사 041-3 `TerrainColliderComponent.cpp:180,196-199`: 속찬 청크 실패는 오류 + 세대 0.
- 감사 041-4 `FoliageComponent.cpp:314-332,608-609`: 배치 무관 칸은 값만 싣기.
- 감사 041-5 `TerrainComponent.cpp:229-246`: 기하에 닿는 칸만.
- 감사 041-6 `FoliageComponent.cpp:893-934`: 만료 구 둘레 셀만.
- 감사 041-7 `SurfaceDeformGrid.h:90-92`: 타일 비트맵.
- 감사 041-8 `PlacementRule.cpp:264-267`: 후보 수로 생략 · 제한.
- 감사 041-9 `SkyLightCache.cpp:118`: 실패 열쇠 기억.
- 감사 041-10 `WaterBodyComponent.cpp:453-460,530-536`: 함께 반환.
- 감사 041-12 `BoatComponent.cpp:111,132`: 등록 때 핸들 캐시, 순서 보장.
- 감사 041-13 `DialogueGraphAsset.cpp`: id 맵.
- 감사 072-16 `NetEmulationTransport.cpp`: `(_deliverTime, _order)` 최소 힙(`std::push_heap`/`pop_heap`). 개발용 에뮬레이션이라 우선순위는 낮다.
- 감사 072-17 `NetPrioritizer.cpp`: 측정한 뒤, 예산이 앞쪽 일부만 쓰면 힙에서 필요한 만큼만 꺼낸다.
- 감사 073-6 `EnumInfo.h`: `EnumInfo` 를 지을 때 이름 해시 → 값 `unordered_map<uint32, int64>`(지금 이름 먼저, 리다이렉트 다음)를 만든다.
- 감사 074-11 `DestructionReplicationServer.cpp`: netID → 칸 `unordered_map`, 요청 · 보낸 기록은 `(connectionID << 32 | netID)` 키.
- 감사 074-14 `RemotePawnTable.h`: id 정렬 목록 + `lower_bound`(폰 수가 작으면 그대로 둬도 된다).
- 감사 074-16 `GimmickSnapshotCodec.cpp`: 회로 상태의 갱신 번호가 그대로면 지난 조각 바이트를 다시 쓴다.

## 0.5 지시 대조에서 빠졌던 것(2026-12-22)

- `shared_ptr` · `unique_ptr` · `weak_ptr` 를 자체 구현한다(`Core/Memory/Memory.h` 의 `std::` 별칭, 지시 2026-12-05).
- 주석을 전부 지우고 전수조사해 다시 단다(지시 2026-12-05).
- `collectMinigameResult` 가 `GameModeComponent` 에 되돌아온 것을 다시 뺀다(`7ed5c2bba5` 가 `ff7719f670` 을 되돌림).
- Engine DLL: 런타임 분리와 유지를 상용 엔진과 견줘 정하고 처리한다(지시 2026-12-11).
- CMake configure 시간을 재고 리플렉션 입력 전체 읽기(감사 104-11)를 고친다.
- `subtick` 활용처를 넓히고 `TickRegistry` 의 구조체 9 개를 정리한다.
- 컴포넌트 공통화 후보를 조사해 합친다(`*Component.h` 256 개).
- 캐시 · 메모리 레이아웃 최적화를 1 ms 표와 함께 잰다.
- Content 의 빈 폴더 `common/models/_retargeted` · `_shared` · `_skeletons` 와 `scratch` 특례(`EditorContentScan.cpp:23`, `ModelImporter.cpp:1312`)를 지운다.
- 개발 구성 `Bin/Modules` 로 복사하는 `*.module.json` 을 없앤다(`ModuleManifest.cmake:35`).
- ASan 을 `preflight` 판정에서 뺀다(지시 2026-12-13).
- 헤더에 남은 `…Internal` 5 곳을 cpp 안으로 넣거나 없앤다.
- `__FILE__` · `__LINE__` 를 `SourceLocation` 으로 바꾸고, `.xxx` 11 개를 리플렉션으로 바꿀 수 있는지 확인해 바꾼다.

## 1. 통합 빌드에서 할 일(메인 폴더)

시나리오는 `App -scenario=<Content 기준 경로> -unattended -scenario-keep-going`(`engine/automation/editor/` 는 `-EnableEditor`)로 돌리고, 아래 짧은 이름은 `game/testbed/automation/<이름>.scenario.xml` 이다.

- 생성물 · 골든을 다시 뜨는 큰 통합을 `preflight` 차례로 한다. sky · skyclouds · 톤 곡선 · 볼륨 안개 · LOD · 임포스터 골든은 `py -3 -m Scripts golden-review` 로 보고 `regen-goldens <체인>` 으로 함께 다시 뜬다. `engine/automation/editor/flowterrain` 의 카메라가 바뀌었는지 본다.
- 처음 확인할 것: `preflight` 의 TestNetTransport(IOCP). `linux-verify` 의 TestNetTransport(epoll) · 응답 형식 복사 불가(Linux 전용 TU) · 대소문자만 다른 include · dzn 체인 `RHI.PipelineFeatureMissing`. `cmake --build --preset Android-Release` 의 Android 전용 TU. `passvisibility` · `vfxgpumeshslots` 를 `-scenario-backends=dx11 -rhi-validation` 으로 돌려 RAW → BUFFER_STRUCTURED 되읽기 복사. `load/locomotion2d` 가 8 명을 그리는지.
- 그림을 본다: `camerashake`, 메시 모디파이어 노이즈(`engine/automation/editor/meshmodifiers`), RigIK 방향 -q(`engine/automation/editor/rigdebugpanel` · `kaykitrig`), TAA(`taalinegrid`) · 구름 기록 칸(`skyclouds`), 픽셀 마을 `walk_Down`(`pixeltown_slice`). `-gv_transientAliasing=0` 을 붙여 비교해 TAA 출력의 앨리어싱 제외를 지울지 정한다.
- 웹 · Android 링크를 `cmake --preset Web-Release`(`Android-Release`) 뒤 `cmake --build --preset` 으로 본다.
- 네 백엔드 체인을 `-scenario-backends=all -rhi-validation` 으로 돌리고 장치 소실 · 창 크기 · 되읽기, 종료 로그 `RHI.AllocationLeak` 0 을 본다.
- 데스크톱 WebGPU(Dawn) 로 시나리오 체인과 `py -3 -m Scripts web-package-check` 를 돌려 PSO 생성 오류(`WebGPU.ShaderBindingUnreadable` · `WebGPU.StorageTexelFormatUnknown` · `WebGPU.StageBindingMismatch`)와 바인드 그룹 · 동적 오프셋 검증 오류가 0 인지 본다. 그룹 0 을 명시 레이아웃 · 동적 오프셋으로 바꿨다.
- vector 복사를 잰다: `Ninja-Release-NoChecks` 빌드에서 `App --test --test-run-disabled --test-filter=ContainerBenchTest.*` 를 5 번 돌려 줄마다 중앙값을 본다(잡음 10 %). `VectorCopyCost` 의 vector<uint32> 65536 복사가 STL 보다 느리면(지난 값 8.5M 대 6.1M ns/1000) 환경 변수 `MIMALLOC_PURGE_DELAY=-1`(되돌림 끔, mimalloc 3.5.3 기본 1000 ms)을 주고 다시 잰다. 그래서 빨라지면 해제 뒤 새 블록의 첫 쓰기 페이지 폴트가 원인이니 되돌림 지연을 기동 설정으로 둔다. `SmallVectorCopyCost` 가 STL 보다 느리면 small_vector size · capacity 를 4 바이트로 좁힌다(좁히는 변환 약 50 곳, 빌드하며).
- 쓰기 입구 비용을 잰다: `App -scenario=engine/automation/editor/saveroundtripcatalog.scenario.xml -EnableEditor -unattended` 를 Tracy(또는 VS 성능 프로파일러 샘플링)로 떠서 `FileWriteTarget::open`(쓰기마다 폴더 핸들 열기 + 실제 경로 읽기)과 `AutomationScratchWorkspace` 의 `allowWrite`(`canReach` · `isUnder` 의 `resolveRealPath` 최대 4 번) 몫을 본다. 걸리면 지킬 뿌리의 실제 경로를 쓰기 문을 세울 때 한 번 잡는다(쓰기 문 서명을 상태를 쥐는 델리게이트로).
- `ctest --test-dir build/Ninja-Release -R Pack.CookedContent` 를 돌리고 모든 쿠킹에서 `PackCookNoIdentity` 0 을 본다.
- `py -3 -m Scripts server-image` 를 돌린다.
- `App -renderdoc` 로 뜬 dx12 · vk 캡처(`<DevCommand line="renderdoc.capture"/>`, `-unattended` 없이)에 `py -3 -m Scripts render-doc-inspect --png` 를 돌려 패스 트리 · 마지막 드로우 그림이 나오는지 본다(처음 띄울 때 qrenderdoc 분석 동의 창에 한 번 답한다).
- 임포트 산출물을 Content 로 옮긴 뒤(커밋 05a813673e) 남은 확인: 쿠킹(`Pack.CookedContent`)과 에디터 콘텐츠 브라우저 시나리오(`contentbrowser` · `savedsearch` · `placement` · `flowedit` · `selectionsync` — `content.open game/testbed/models`)를 돌린다. 이어서 `App --gather-text` 결과를 커밋한다.
- 슈터 적 풀링: `shooter3d_enemydeath` · `shooter3d_dismemberment` · `shooter3d_effectpool` 로 다시 꺼낸 적이 래그돌 · 절단 · 무기 · 빙의 없이 서는지 본다.
- `impostorforest` 여유(9.1 %/10 %)가 `-scenario-backends=all` 에서 남는지 보고, 판 자기 그림자 PDO 를 머티리얼 훅으로 넣는다(`impostor.hlsl` 은 깊이를 내지 않는다).
- 모듈 관리를 본다: `cmake --preset Ninja-Release` 의 `[Module] N of M modules active` · `Bin/Modules` · configure 시간. `Linux-Fuzz` 빌드 뒤 `ctest --test-dir build/Linux-Fuzz -R Fuzz.SaveHeader.Smoke`. `Ninja-Release-Server` 의 Server 를 `-gv_serverStartPaused=1` 로 띄워 개발 콘솔. `module.reload SWGame` 뒤 로그 `GameHostLoop.SceneObjectStateRestored`.
- 리로드 · 캡처 음성 테스트를 돌린다: `ctest --test-dir build/Ninja-Release -R "Scenario.hub.desktop.editor.playreload|Scenario.engine.negative.capturewindowminimized"` 와 단위 테스트 `-test-filter=AutomationHotReloadStepsTest.*`. playreload 는 판 probe-foreign 이 리로드 준비에서 지고(`ModuleTypeRegistry.GlobalVariableBelongsModule` 2 번) 판 101 로 계속 도는지, 캡처는 이유 글 `the window is not in front` 로 통과하는지 본다.
- 병합한 트리에서 `py -3 -m Scripts tidy --out <파일>.json` 을 다시 돌려 곱셈 결과 넓히기 · 잘못 둔 넓히기 캐스트 · `clang-analyzer-core.*` 가 0 인지 본다(w-tidy 는 메인 컴파일 DB 와 폴더 배치가 달라 TU 2929 개 가운데 1664 개를 열지 못했다).
- 개발 기능 DLL 리로드: `App -scenario=engine/automation/devfeaturereload.scenario.xml -unattended` 가 지나는지(`DevFeature_RHIValidation` 을 다시 올린 뒤 `RHI.BindlessValidatorLayers` 1) 보고, 웹 · Android 개발(정적 링크)에서 같은 기능이 엔진이 선 뒤에 붙는지(`DevFeature.Attached` 1, 오류 `DevToolsHostSubsystem.DevFeatureRegistryMissing` 없음) 본다.
- RHI 검증 겹 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 네 판으로 견준다. (1) 이 묶음 앞 커밋, (2) 이 묶음(검증 겹이 붙고 수준 Off), (3) (2) 에 `-gv_validateBindlessIndex=DeadIndex`, (4) `Source/Dev/Features/RHIValidation/DevFeature_RHIValidation.module.json` 의 `_bEnabledByDefault` 를 false 로 두고 다시 configure 한 판(겹 없음). (2) 와 (4) 의 차이가 잡음(약 10 %)을 넘으면 `BindlessIndexCheckSite::isEnabled` 를 바인드 묶음 밖으로 올린다.
- 캡처 창구 비용: Release 에서 `App -scenario=game/testbed/automation/load/characters.scenario.xml -unattended -rhi-validation=0 -gv_stressTestCharacters=200 -gv_stressTestCharacterColumns=20` 의 `<Load>` 창 프레임 시간을 `d2f561d38f`(캡처가 렌더러 멤버 `FrameCapture`)와 `96f96408e6`(캡처가 `IFrameCapture` 창구 뒤, 개발 도구가 건다)에서 견준다. 사진이 없는 프레임은 뷰의 Present · Canvas 패스마다 가상 호출 `isPresentActive` 가 늘 뿐이라 잡음 안이어야 한다. 넘으면 `FrameRecorder::resolvePresentTarget` 이 프레임 앞에 한 번 읽어 둔 값을 쓰게 한다.

## 3. 단일화

- 통합 빌드 뒤 감시 값 `Editor.CharacterEditorBodyDataSerializeMicros` 로 몸 데이터 편집 한 번의 직렬화 시간을 잰다.

## 4. 리플레이

- 다른 CRT(MSVC · glibc) 수학 확인: Windows 에서 기록한 `.swreplay` 를 Linux(WSL) 에서 재생해 끝까지 갈라지지 않는지 본다(같은 기계의 워커 수 · 키 복원은 `IntentRewindTest.PhysicsSceneReplaysWithTheSameHashes` 가 본다). ARM 기기 대조는 8 절 실기기 몫이다.

## 7. Linux

- `.linux` 골든을 다시 뜬다(빈 장면까지 거의 모두 100 % 차이, 기록 없는 골든 30 개 남짓). WSL D3D12 드라이버가 바뀐 뒤 GL 체인 editor.flowterrain 이 `libd3d12core.so` 안에서 죽는 것도 본다.
- `linux-verify` 를 돌리고 진 것을 고친다: sequencercuts · sequencerkeys `SequencerUnboundCount`(`--gpu software chain editor`), netresourcedigest, 에디터 체인 약 18 단계(입력 초점), themepark 체인 멈춤, lavapipe `blendEnable` + `R16G16_SNORM`(재현 안 되면 지운다), `editor.screenrectview`(사진 앞 대기를 정착 조건으로). `scenario_bisect.py --golden-coverage` 로 빈 골든을 채운다. Android · Linux · Web 오디오 백엔드 3 TU 의 include, ATSPI, PlatformFileUtil, autoplay cctv `.vk.linux` 골든을 본다.
- 흔들리는 게임 골든은 다시 지면 단계 · 백엔드 · 직전 `Assets.Pending` 을 커밋 본문에 적고 원인을 고친다.

## 8. 플랫폼 · 실기기

- Web-Shipping → `py -3 -m Scripts web-package-check`(WebGPU · 오류 0 · IDBFS · `[WebAudio] output started` · 프리패스 포워드 팩 파이프라인), 입력 시나리오 `game/testbed/automation/web/dominput`, 링 컨테이너.
- `wss://` · WebSocket 게임 세션을 실제 브라우저 · 서버로 한 번 돌린다.
- Android 실기기: `CookAssets` → `py -3 -m Scripts build-package --platform Android --skip-build` → 기동 · 회전 · APK 팩 읽기 · 터치 · 클립보드 · AAudio 다시 열기 · IME 조합(P-4 [14]). `adb reverse` + `-fileserve` 기동.
- 실장치에서 Vulkan AMD 브레드크럼 · 128 타임스탬프 슬롯을 본다.
- 원장 경로 부하(O-12 [30]): PostgreSQL · RESP 로 `OnlineLoadBot` `ledger_mix`(`--store-config=Config/Server/Online/Hub.external.json`)를 돌려 재시도 · busy · 버린 도착 수를 본다(종료 코드 5 는 재화 보존 깨짐).

## 9. 리소스

- Sprite Fusion 타일셋(CC0, `https://www.spritefusion.com/downloads/tilesets/<이름>.zip`), 1Bit Platformer(Kenney 원본), VFX 25 종(MIT, 시트로 굽기)을 받는다.
- 플레이스홀더 · 원시 도형 자리를 `-gv_screenshot` 으로 모아 CC0 팩으로 바꾼다.
- 사격장 소총 자세: CC0 poly.pizza "SWAT"(`https://static.poly.pizza/713f6535-f4f3-4367-a4c6-ced126ae0936.glb`)를 `Content_Raw/common/models/quaternius` 에 넣고 UBC 리타깃 상체 층을 만든다.

## 10. 에이전트 도구

- 새 에이전트 정의(scout · mechanical · implementer)가 합쳐진 뒤 `scout` 를 한 번 띄워 hand-back 이 오는지 본다.

## 사용자에게 받을 것

- 에셋(받으면 쓰는 파일만 `Content_Raw/common/<종류>/<출처>/<묶음>/` 에 넣고 `credits.md` 에 올린다. 목록은 `Content/common/asset_sources.md`): KayKit itch 전용(Character Animations 등), 3dmodelscc0 City · Guns · Melee, Avramania, GGBotNet PSX Cars, cgbookcase, 3DTextures.me, TextureCan, 0x72 Dungeon I · II, Ninja Adventure, SunnyLand, LuizMelo, Urizen 1Bit, PlayPug UI, BigSoundBank, Abstraction Music Loop Bundle.
- 계정 · 비용: 영수증 · 푸시 · 외부 로그인 계정 · 키, 인코더 라이선스, 공유 DDC 머신, 원본 Git LFS(S1)와 이력 다시 쓰기, 원본 별도 저장소, 외부 CI 러너, 온라인 서버 호스팅.
