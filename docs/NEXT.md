# 할 일

한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지운다.

## 000. 차례

- 차례(사용자 지시 2026-12-29): 1) 지금 범위의 작업과 그 후속 작업을 모두 끝낸다(병합 · 검증 · push 까지) → 2) 성능 최적화(0 절 · 부하) → 3) 시나리오 · 검증 시간 최적화(빌드 제외 20 분) → 4) 리팩토링. 2 ~ 4 는 앞 단계가 끝난 뒤 시작한다. 리팩토링은 성능 최적화에서 잰 값보다 나빠지지 않아야 끝이다.
- 지금 범위: 정말 불가능한 것과 사용자 승인 · 결정이 필요한 것을 빼고 남은 줄 모두(사용자 지시 2026-12-29). Linux(7 절) · 웹과 가상 기기(Android 에뮬레이터, ARM64 는 QEMU)로 되는 확인도 넣고, 실장치 GPU 는 뺀다. 이번 세션에서는 이 지시가 승인을 대신하고, 범위 밖의 새 작업은 승인을 받고 시작한다.
- 남은 갈래를 모두 합친다 → `w-integ` 를 빌드 · 검증 · push 한다(사용자 지시 2026-12-28).
- 묶음 검증의 load 단계 · 주기 검증의 부하 · `load-budget fill` 은 차례 2 에서만 돈다(사용자 결정 2026-12-28).

## 00. 진행 중인 물결

- 이 세션만 작업자 수를 12 에서 멈추지 않고 바로 할 수 있는 묶음을 계속 띄운다(사용자 지시 2026-12-29). 세션이 끝나면 이 줄을 지운다.
- WGSL 표본을 굽는 단계를 둔다(`reports/w-left10.md` 남긴 것 7).
- 쿠킹본(씬 · 프리팹) 바이트 골든 해시 테스트를 둔다(커밋 남긴 일 59): 고정 XML 입력을 `writeBinary` · `writeCookedBinary` 로 쓴 해시를 한 번 실행해 얻어 적는다. 같은 줄의 50 은 확인만 남았다: RenderDoc 을 붙인 무인 시나리오에서 `renderdoc.capture` 가 `.rdc` 를 만드는지 본다(`reports/w-left13.md`).

## 2. 개명 · 구조 정리

- Source(Test 제외)의 지나치게 나뉜 .h · .cpp · .inl 을 추적 · 관리할 수 있는 수준으로 합친다(사용자 지시 2026-12-29). 대상 조사 `reports/w-filemerge.md`, 합치기는 지금 갈래들이 합쳐진 뒤. 중점은 파일 개수가 아니라 단일화 · 공통화를 통한 유지보수다: 중복을 정본 하나로 모으는 것이 먼저이고, 성격이 다른 것을 개수 때문에 한 파일에 붙이지 않는다.
- 파일 · 형식 · 함수 · 변수 이름과 폴더 배치의 일관성을 전체에서 맞추고 린트로 올린다. 기준은 `NamingCpp.md` 다. 남은 몫:
  - NEXT 가 적지 않았던 나머지 `…Type` 열거를 Type(무엇인지) · Mode(어떻게 도는지)로 다시 판정한다(기준은 NamingCpp, `reports/w-verbs.md` 남긴 것 2).
  - 금지 동사는 `startup` 만 린트로 올린다. `setup` · `build` · `construct` · `generate` · `tick` · `push` 는 업계 용어 자리가 많아 문서 규칙으로 둔다(사용자 결정 2026-12-30).
  - `kind` 를 막는 범위를 `Scripts` · `cmake` · `Tools` 의 식별자까지 넓힌다. 문자열은 넣지 않는다(사용자 결정 2026-12-30).
  - `ElementStatusType` 을 `ElementStatusMode` 로 바꾸고 데이터 속성 `type=` 도 `mode=` 로 옮긴다(사용자 결정 2026-12-30).
  - `NameHashIndex` 를 `NameHashCollisionMap` 으로 개명한다(사용자 결정 2026-12-30). `w-lambdasub` 가 합쳐진 뒤 한다.
- code-simplifier 의 남은 몫. 연관된 것끼리 나눈 열셋 묶음은 끝나 합쳤다. 새 헤더 · 파일 분리는 하지 않는다. 다시 보지 않는 것과 두기로 한 까닭 · 묶음마다 덮은 범위는 `git log -S'덮은 묶음' -- docs/NEXT.md` 와 묶음의 병합 커밋에서 찾는다.
  - 데이터 · XML 읽기(`reports/w-simplread.md`): (1) 읽기 실패를 따로 남기는 14 곳과 형식별 손 루트 판정 18 형식(목록은 보고 「남긴 것」 1 · 2)을 하나씩 보고 `readTextAssetOrLog` · `loadAssetDocument` 로 옮길 수 있는 것을 옮긴다. (2) `AnimationSet::parseChained` 가 손으로 합치고 파싱하는 곳을 문서 입구로 옮긴다(재귀와 판 올리기가 있다). (3) SRPG 의 모르는 기본 지형은 오류를 남기고도 막힌 칸으로 계속 간다 — 설정 함수가 실패를 돌려주게 한다. (4) 상속 로더 셋(`RigAsset` · `RetargetProfile` · `AnimationGraphAsset`)이 합친 글을 `parseData` 로 한 번 더 합치는 비용을 잰다.
  - 렌더 데이터 · 셰이더에 남은 같은 묶음(`reports/w-simplpass.md` 남긴 것 1 ~ 4): (1) `forward_pipeline.xml` 과 `deferred_pipeline.xml` 에 같은 패스가 아직 있다(109 · 74 · 51 · 50 줄: 블룸 피라미드, 피사계 심도 ~ 모션 블러, 사본 · 왜곡, 볼륨 안개 근처). 공통 뼈대를 `scene_view.pipelinebase.xml` 에 두고 고유 패스를 `_before` 로 끼우면 고치는 곳이 1 이 된다. 먼저 장면 색 첨부 이름 `LitColor` · `SceneColor` 를 하나로 해야 하고, `LitColor` 는 C++ 6 파일과 셰이더가 안다. 골든을 돌릴 수 있는 갈래에서 한다. (2) 반투명 누적 · 합성 패스 29 줄이 `forward_order_independent` 와 `deferred_order_independent` 에 있다(부모가 하나뿐이고 renderfeature 는 뷰 패스를 싣지 않는다 — 실을 수 있게 하면 모인다). (3) `lighting.hlsli` 와 `shading_model.hlsli` 의 `SurfaceBRDF` 선언 · 초기화 27 줄. (4) 빛 커서 고리(`hair_shading.hlsli` · `toon.hlsl`) · 에뮬 바인딩 `switch`(`binding_texture.hlsli`) · 머티리얼 칸 구조체 · DBuffer 첨부 3 줄의 반복. (3) · (4)는 셰이더마다 몸통이나 칸 순서가 달라 모을 수 있는지부터 본다.
  - 열셋 묶음이 줄 단위로 보지 않은 곳을 같은 기준(단일화 / 공통화 · 과설계 · 과분할 · 이름 · 컨벤션 · 헤더와 cpp 합치기 · 어긋난 주석)으로 본다:
    - 에셋 참조가 걸리는 `Source` 826 파일의 주석 · 과설계: 799 파일을 아직 전문으로 읽지 않았다(읽은 27 개와 세는 스크립트는 `reports/w-simplwatch.md`). `Engine/Data` 에서는 `AssetPaths` · `AssetIO` · `AssetDatabase` 와 `Asset/Cook` · `Asset/Image` 가 남았다.
    - 저장: 24 줄을 넘는 컴포넌트 `serializeState` 의 뒷부분과 컴포넌트가 아닌 시뮬레이션 클래스의 `serializeState` 본문(깃발과 끝까지 읽음 판정만 전수로 봤다).
    - 시나리오: hub 밖 시나리오(editor · testbed · engine)의 단계 본문.
    - 입력 · 에셋 참조 헤더에서 읽고 남긴 두 가지(`reports/w-simplwatch.md` 남긴 것 1 · 2): `InputMapParams.h` 의 Bind · Axis1D · Chord 인자 구조체가 `_layer` · `_time` · `_bNegate` · `_taps` 를 따로 적는다 — 기반 구조체로 올릴 수 있는지 리플렉션 상속부터 본다. `AssetRefBase.h` · `CatalogKey.h` 의 쓰지 않는 전방 선언 `class SerializeContext;` 2 곳은 여기에 기대는 파일이 없는지 전체 빌드로 보고 지운다.
  - 번호 없이 지운 계획 문서의 이름만 적은 주석(예: `RHIAsyncUploads`)을 찾아 뜻으로 풀거나 지운다. 번호는 모두 지웠다(`reports/w-codes.md`). `(R1)` 꼴은 AssetLoading · EditorUI 의 현행 규칙 번호라 둔다.
- 코딩 컨벤션 위반에서 남은 것을 고친다(`reports/w-convention.md` 남긴 것 3 ~ 6. 나머지 항목은 고치고 린트로 올렸다):
  - TU 도우미의 꼴이 CppStyle "Internal 규칙" 과 다르다: 상수만 든 `XxxInternal` 구조체 약 229 는 익명 네임스페이스의 맨 `constexpr` 로, 함수 하나짜리 약 377 은 자유 함수로 바꾼다. 기계 작업이라 다른 갈래가 적을 때 한 번에 한다.
  - 셰이더에서 낱말 표에 없는 낱말 378 줄을 고친다: 업계 용어(iris · brdf · scanline · footprint · lane)는 `Scripts/lint/tables/NamingWords*.json` 에 올리고 줄임말 tex 는 `Texture` 로 푼다(사용자 결정 2026-12-29).
  - 린트 `naming-words` 를 구조화 바인딩(`auto& [ key, value ]`)의 이름과 `Tools/DCC` 의 모듈 파일 이름까지 넓힌다(사용자 결정 2026-12-29).
- 하나를 더할 때 고치는 곳이 2 이상인 확장 지점의 남은 몫을 줄인다(형식 이름과 건별 까닭은 `reports/w-extpoints6.md` 「남긴 것」, 손 표 `Source` 154 줄 · `Test` 7 줄): (1) 저장 · 데이터 글에 쓰여 열거로 남는 종류 약 60 형식 — 생성기가 열거자 옆의 구조체 값을 실어야 1 이 된다. 만들기로 했다(사용자 결정 2026-12-30). 생성기를 빌드할 수 있는 메인 폴더에서 별도 묶음으로 하고, 아래 글 메타데이터 세 곳과 `REFLECT_CONTAINER` 삭제(`Source` 에 쓰는 곳 0, 파서 픽스처 넷만 쓴다. CppStyle 의 매크로 목록도 고친다)를 함께 한다. (2) 이름은 헤더, 줄은 `.cpp` 의 함수를 드는 14 형식과 `switch` · 여러 표가 함께 쓰는 10 형식 — 지금 꼴로는 줄 포인터로 바꿔도 2 다. (3) 다른 층 · 모듈의 열거에 제 값을 주는 표 24. (4) 엔진 서비스 없이 도는 글 표 7. (5) 카탈로그의 손 줄: 손 읽기가 섞인 `readChildrenInto` 46 줄(22 파일), 비대칭 공포 규칙의 칸 안의 칸 7 줄, Game 편집 모델의 원소 이름 상수 31 개. (6) `Test/` 의 손 표 3. (7) 온라인 서비스에서 표의 줄 밖에 또 적는 둘(`reports/w-onlinetable.md` 「남긴 것」): 다른 서버로 중계하는 알림의 `OnlinePushRelayEntry` 11 줄(빠지면 받는 서버가 실행 중에 오류를 남긴다)과 메서드를 묶어 다르게 다루는 판정 5 개(`AdminProtocol` 의 셋, `EconomyService.cpp` 의 `isShopTrade` · `needsIdempotencyKey`). RHI 백엔드 · 플랫폼 OS · 서드파티 값 대응은 예외다(CommonStructures).
- Core · Foundation 밖의 겹친 공개 함수를 합친다(사용자 지시 2026-12-29, 조사 표 `LT-wt/notes/w-overload-engine.md` · `w-overload-rest.md`). 기준은 Core · Foundation 과 같다: 기본 인자를 늘리지 않는다(사용자 지적). 호출처가 적으면 기본값 없이 필수 인자로 합치고, 많으면 오버로드를 남긴다. 끝난 Core · Foundation 의 판정은 `reports/w-overcore.md` 에 있다.
- 아래 층 .cpp 의 REFLECT 제약 때문에 헤더에 남긴 형식 27 곳(`AssetPackIndexEntryDef` · `InputMap…Params` · `ContentPackParams` · `CultureCurrencyDef` 등, 목록은 `reports/w-types.md` 남긴 것 1)을 그 .cpp 로 옮긴다. 제약은 풀렸다(`54cde3e01b7`).
- 한 클래스에만 딸린 형식은 그 클래스의 내부 형식으로 바꾼다(사용자 지시 2026-12-29, 조사 표 `LT-wt/notes/w-nested.md`, 형식 정리와 함께). 예외: 헤더에 include 문제(앞 선언 불가 · 순환 · 층)가 생기는 것. `.cpp` 만 달라지는 것은 예외가 아니다. 자기 `.h`/`.cpp` 를 가진 클래스 117 개도 넣는다: 주인 헤더에는 앞 선언만 두고 정의는 따로 둔 헤더와 .cpp 로 나눈다(형식마다 파일을 만들지 않고 주인마다 한 쌍으로 묶는다. 작으면 주인 파일에 그대로 둔다 — 사용자 지시 2026-12-29)(사용자 지적 2026-12-29). include 때문에 뺀 것은 주인만 쓰면 `unique_ptr` 과 앞 선언으로 푼다(값 형식 · 매 프레임 많은 것은 CppStyle pimpl 기준대로 둔다).
- **일이 많은 클래스는 책임별 내부 형식으로 쪼갠다**(사용자 지시 2026-12-29, 예: GameObject). 차례는 단일화가 먼저다. 모은 결과가 비대해져 관리가 어려우면 주인은 하나로 둔 채 내부 클래스로 다시 나눈다. 나누느라 다시 흩어지지 않는다(사용자 설명 2026-12-29). 함께 바뀌는 상태 · 불변식 단위로 옮기고(줄 수 기준 아님), GameObject 는 컴포넌트 저장 · 틱 관리를 내부 클래스로 옮기되 기존 공개 함수는 넘겨주는 래퍼로 남겨도 된다. 호출처는 바꾸지 않는다(사용자 결정 2026-12-29). 바깥이 알 필요 없는 상태 · 함수는 내부 클래스만 갖고, friend 도 주인 전체가 아니라 해당 내부 클래스에만 연다. 바깥 코드가 실제로 부르는 것만 주인에 남긴다(사용자 지적 2026-12-29). 내부 클래스는 바깥 클래스를 가급적 friend 로 선언하지 않는다. 바깥은 내부 클래스의 public 만 쓰고, 내부도 바깥의 private 을 뒤지지 않고 필요한 값을 인자로 받는다. 피할 수 없는 자리는 이유를 적는다(사용자 결정 2026-12-29). 조사 `LT-wt/notes/w-split.md` 뒤에 위 내부 형식 줄과 같은 파일 규칙으로 옮긴다. GameObject 첫 후보: 틱 장부(`_listTickItem` · `_arrTickIndex` · `_tickPrerequisiteCount` · `_bTickDirty` 와 `ReflectAccess<GameObjectTickAccessTag>`), 컴포넌트 저장소(목록 · 풀 슬롯 · `ScopedComponentIDRestore`). 저장 목록(`_listComponent`)까지 옮긴다 — 저장소를 `REFLECT_CONTAINER` 형식으로 만들고 멤버 이름 `_components` 를 지키면 XML 이 그대로일 수 있다 — 먼저 확인하고, 안 되면 데이터 · `kComponentListKey` 코드 · 세이브를 함께 바꾼다(사용자 의견 2026-12-29). 조사 결과 쪼갤 클래스 24.
- `data_catalog_inheritance.xml` 의 `<Document>` 17 종 78 칸이 C++ 의 `PROPERTY( InheritKey )` 를 다시 적는다. 카탈로그 키 표(`Scripts/generators/catalog_key_table.py`)처럼 선언에서 만들어 손 표를 지운다(`reports/w-catalog.md`).
- 미니게임 등록에서 남은 것(`reports/w-minigame.md`): (1) 입력 맵 줄은 설정 파일에 남았다. 미니게임 줄로 옮기려면 쿠커 · 편집기 입력 맵 패널이 읽는 목록을 엔진이 등록받는 구조가 먼저 필요하다. (2) `shooter_3d/` 바로 아래 시나리오 8 개는 `chain` 없이 게임 체인에서 돈다: leaking_pane · lens_blood · lens_water 는 게임 체인의 시한에 닿는지 본 뒤 정하고, aim_assist · device_gyro · dressing_mirror · gyro_aim · swap_cancel 은 `shooter3d` 에 넣을지 정한다.
- 허브 글 원문의 남은 몫(`reports/w-hublang.md`): (1) 개발 도메인의 한글 화면 글 12 줄(`city.dispatch.xml` 9 · `walk_talk.scene.xml` 2 · `voice_log.scene.xml` 1). 이 도메인은 글을 수집하지 않아 영어로만 바꾸면 한국어 표시가 사라진다. (2) 원문 언어가 `en` 인 현지화 프로젝트에 한글 원문이 들어오면 수집기가 오류로 거절하게 한다.
- 아래 일곱은 지금 합치는 갈래의 통합 빌드가 통과한 뒤 한다(사용자 승인 2026-12-30).
  - `Core/Delegate` 에는 `Delegate` · `MulticastDelegate` · `Subscription` 셋만 남긴다(사용자 결정 2026-12-30). 차례는 0 단계(새 형식) → 다섯 갈래로 호출처 옮기기 → 옛 이름 삭제이고, 목록을 넘겨 등록하는 방식은 재검토 결과를 반영한다. 이름은 구독 용어를 쓴다(사용자 결정 2026-12-30): 설계안의 `Subscription::Source` 는 `Subscription::Target`(중첩 유지, 멤버는 `_subscriptionTarget`)으로, 구독 객체는 `Subscription` 그대로, 구독을 만들어 주는 함수 `issue` 는 `makeSubscription` 으로 한다. `DelegateSlot` 은 지웠고 `DecoratorChain` 은 `w-devhook` 이 지운다.
  - `Core/Registry` 의 형식을 30 에서 14 로 줄인다. `ObserverSlot` · `RegistrationSlot` 은 새 형식을 만들지 않고 `Subscription::Target` 에 합친다: 하나만 받는지 여럿 받는지는 형식 인자로 받는다(사용자 결정 2026-12-30). 첫 구독 때 제어 블록을 할당해도 된다. 조건: 읽기(`get`)는 잠금과 할당이 없는 원자 읽기이고, 대상은 상수 초기화되며(할당기와 단언이 `main` 전에 읽는다), `Subscription` 을 가장 아래 층에서 쓸 수 있어야 한다. 전역 대상의 제어 블록이 누수 검사에 잡히지 않는지 구현할 때 본다. `NamingCpp.md` 의 `ObserverSlot` 예시도 새 이름으로 고친다(규칙은 바꾸지 않는다).
  - `sw::mutex` 는 속을 Futex 로 바꿔 유지한다(쓰는 곳과 교착 검출은 그대로). `sw::shared_mutex` 를 쓰는 곳은 `spin_lock` 의 공유 잠금으로 바꾸고 그 형식을 없앤다. 끝나면 `std::mutex` · `std::shared_mutex` 는 0 곳이다(사용자 결정 2026-12-30). `w-stdmutex` 가 하는 중이다. 함께 할 것: (1) `spin_lock` 에 `lock_shared` · `try_lock_shared` · `unlock_shared` 를 더해 `shared_lock` 이 받게 한다. 크기는 4 바이트 그대로, 다툼 없는 독점 잠금이 느려지지 않고(벤치 전후 값), 쓰려고 기다리는 쪽이 굶지 않아야 한다. (2) `condition_variable` 을 Futex 위에 다시 만든다. (3) `sw::mutex` 와 `sw::condition_variable` 은 std 와 같은 멤버를 가져 구성 스위치로 std 구현과 바꿀 수 있게 한다. std 로 바꾼 구성에서는 `sw::mutex` · `sw::unique_lock` · `sw::condition_variable` 셋이 함께 std 별칭이 된다(`std::condition_variable` 은 `std::unique_lock<std::mutex>` 만 받는다).
  - `Core/Container` 의 형식을 27 에서 17 로 줄인다(계획 승인 2026-12-30, `reports/w-container-reduce.md`). 자체 구현(`array` · `pair` · `map` · `set` · `DynamicBitset` 등)은 std 로 바꿔 없애지 않는다. 그 밖의 것만 본다: 폴더를 옮기기, 쓰는 형식 안으로 넣기, 파일 합치기(사용자 결정 2026-12-30).
  - RHI 검사기는 `Engine` 에 중립 창구만 두고 검사 구현은 Dev 에 둔다(`w-devhook`). `Engine` 은 개발 기능을 모르고 Dev 가 창구에 붙는다(사용자 설명 2026-12-30).
  - `Core/Log` 의 주인이 하나뿐인 최상위 형식을 내부 클래스로 넣는다(사용자 결정 2026-12-30, `w-logtypes` 가 하는 중): `LogContext::Scope` · `ParsedLogLine` 의 상수 · `LogEvent::Metadata` · `LogRecord::LineText` · `JSONLinesLogOutput::Fields` · `FileLogOutput::Folder` · `LogOnce::Type` · `LogOnce::KeySet` · `Logger::Format`. `AsyncLogBackend` 는 `Writer` 와 `OutputSet` 으로 나누고, `DebugReplyLine` 은 `Core/String` 으로 옮긴다.
- `ScopedDisallowDiskIO` 를 없앤다(사용자 승인 2026-12-30). 렌더 패킷이 디스크를 읽을 일 자체를 없앤다. 통합 빌드가 통과한 뒤 아래 차례로 한다.
  - (0) 기준선을 잰다: `ShaderCacheSubsystem::runOnLoadThread` 첫머리에 임시로 `SW_PROFILE_SCOPE( "RT.Shader.loadWait" )` 한 줄을 두고, 상황 여섯(첫 기동 · 후처리 볼륨 첫 진입 · 확장 등록 · 파이프라인 바꾸기 · 핫 리로드 · 에디터 HDR 전환)을 DX12 · Vulkan 에서 5 번씩 재 중앙값을 적는다.
  - (1) 코드가 만드는 PSO(입자 · 머리카락 · 쿠키 · 층 굽기 · 타일 조명 · 확장 · 후처리)를 `MaterialPSOBuilder` 로 비동기로 만든다. `FramePSOManager::getOrCreateGlobalPSO` 를 `requestGlobalPSO`(Ready · Pending · Failed)로 바꾼다. Pending 이면 건너뛰되 쿠키 · 층 굽기 요청은 남긴다. 핫 리로드 때는 만드는 중인 표를 비우고 옛 PSO 를 돌려준다. 캡처가 기다리는 수에 Pending 요청을 더한다.
  - (2) 패스 PSO 는 건너뛸 수 없다. 바꾸기 전에 워커가 캐시를 채우고(`FrameRendererSubsystem::warmPassShaders`) 그동안 옛 것으로 그린다.
  - (3) `RHIContractCheck` 의 컴파일을 게임 스레드로 옮긴다. `MaterialPSOVariantManager` 는 결정적 실행이면 요청하지 않는다.
  - (4) 임시 단언으로 상황 여섯을 확인한 뒤 갈라진 길 · `runOnLoadThread` · `LoadThread` · `ScopedDisallowDiskIO` · 디스크 단언 전부를 한 커밋으로 지운다(사용자 결정 2026-12-30).
  - (5) 고를 수 있는 일: 로딩 화면이 PSO 를 기다리게 한다(`GameSceneSubsystem.cpp:81`).
- `DeclaredNameAccess` · `DeclaredNameResult` 를 `DeclaredName` 의 내부 형식으로 넣는다(사용자 결정 2026-12-30, `w-lambdasub` 가 하는 중).
- 서브시스템 구조를 개편하고 `DelegateSubsystem` 을 흡수한다(사용자 지시 2026-12-30, 설계 끝). `w-nested` 와 `w-devhook` 이 합쳐진 뒤 시작한다.
  - (1) `DelegateSubsystem` 을 `SubsystemCollection::addStep` 으로 바꾸고, `DelegateGameInstanceSubsystem` 은 주인이 `resetGameInstanceState` 를 재정의하게 한다. `SubsystemLifetime` 을 지운다.
  - (2) 호스트를 `kSubsystemHost` 상수 하나로 정한다. (3) 엔진 등록을 칸 정의까지 한 줄로 한다. (4) 보임 열거 둘을 `SubsystemVisibility` 하나로 합친다. (5) 에디터의 순서 번호와 중앙 목록을 없앤다.
  - (6) 파일 자리를 정리한다. `IGameClientSubsystem` · `IGameDevSubsystem` 계열 10 형식은 개명하지 않고 진짜 서브시스템(`Subsystem` 상속, 게임 인스턴스 범위 등록)으로 바꾼다(사용자 결정 2026-12-30). `Subsystem` 에는 `update` · `onBeforeStateSerialize` · `onAfterStateDeserialize` 가 없어, 그 알림은 중간 바탕 형식이 더하고 `GameInstance` 가 부른다.
  - (7) 서브시스템 틀(`SubsystemCollection` · 등록)이 너무 복잡하므로 내부 클래스로 나눠 관리한다(사용자 결정 2026-12-30).
- `ComponentHandle` · `GameObjectHandle` 을 `REFLECT( Value )` 값 형식 등록으로 바꾸고 `Engine/World/Object/GameObject` 로 옮긴다(사용자 지시 2026-12-30). 보통의 `REFLECT` 구조체로 올리면 상태 해시에서 빠진다(`Component.cpp:227`).
  - (1) 바이트 · 글 · 상태 해시를 고정하는 테스트를 먼저 둔다. (2) `ReflectValueOps` 함수 표를 만든다. (3) 생성기에 `Value` 키를 더한다.
  - (4) ~ (6) 헤더 이동 253 파일 · 전환 · 에디터를 한 묶음으로 한다. 병합 대기 갈래가 적을 때 시작한다. (7) 정리하고 벤치를 잰다. `TagID` 와 정체 표 두 줄은 2 차로 한다.
- `Core/Time` 의 형식을 정리한다(`w-time` 이 하는 중).
- `Foundation/Network` 의 구조를 개편한다(사용자 지시 2026-12-30, 설계 끝). (1) ~ (4) 는 차례대로 하고, (5) ~ (7) 은 (3) 뒤에 따로 할 수 있다. `StreamFrameType::Cancel` 은 와이어에서 빼지 않는다.
  - (1) 같은 일을 하는 다른 함수가 있는 것(`receiveMessage` 둘 · `pollEvents` · `handleMessage`)과 껍데기 형식 둘 · 틀린 주석 여섯을 지운다. 테스트 도우미(`getProtocolID` · `peekPacketType` · `appendIpv4`)는 `Test/` 로 옮긴다. 게임이 쓸 기능은 남긴다: 요청 취소(`NetRequestClient::cancel` · `NetRequestServer::isCancelled` · `handleCancelFrame`), 핑 표시(`StreamMessageEndpoint::getRoundTripSeconds`). `isMessageTypeHandled` 는 부르는 곳을 보고 게임이 물을 값이면 남긴다(사용자 지적 2026-12-30).
  - (2) `Connection` 이 `Message` 를 include 하는 것을 끊고 `DevOnlineExtension` 을 `Core/Registry` 로 옮긴다.
  - (3) `Network/Transport/{Datagram,Stream}` 과 `Network/Request` 폴더로 옮긴다(165 파일, 다른 갈래가 없을 때). (4) `FoundationLayers.toml` 을 맞춘다.
  - (5) TLS 처리를 `StreamPeer` 하나로 모은다. (6) `NetEndpoint` 를 내부 클래스 여섯으로 나눈다. (7) `NetMessageRouter` 를 내부 클래스 넷으로 나누고 `NetRouterMessage` 열거를 둔다.
- 줄임말 `matgraph` 를 푼다: 생성 셰이더의 폴더 · 파일과 `.matgraph.xml` 에셋 형식 이름, 69 파일 149 곳이다. 에셋 형식 이름이 바뀌므로 데이터와 함께 옮긴다(`reports/w-naming.md`).
- 낱말 린트가 셰이더의 파일 · 폴더 이름과 매크로 매개변수 이름을 보지 않는다. 매개변수 204 개는 지금 걸릴 것이 없고, 파일 · 폴더 이름은 `matgraph` 밖에 `cctv` · `ssgi` · `vsm` · `painterly` 를 표에 올려야 한다(`reports/w-naming.md`).
- `Core/Process` 의 형식을 `Process` 의 내부 클래스나 `.cpp` 의 Internal 로 정리한다(사용자 결정 2026-12-30, `w-proctypes` 가 하는 중).
- `SourcePathUtil.h` 에 박힌 폴더 이름을 고친다(사용자 승인 2026-12-30, `w-srcpath` 가 하는 중). 테스트 뿌리와 폴더 이름을 `Config/Build/DevFolders.json` 표로 모아 C++ · CMake · 파이썬이 함께 읽고, 헤더의 `static_assert` 40 여 줄은 단위 테스트로 옮긴다.
- 상수 하나를 들려고 만든 형식을 없애고 관련된 형식의 `static constexpr` 로 옮긴다(사용자 결정 2026-12-30, 예: `Core/Path/PathKey.h` 의 `LowercaseFold` · `DiskCaseFold`. `w-constholder` 가 하는 중). 규칙은 CppStyle 「Constants」 에 적었다.
- `w-splitengine` 이 고친 결함 셋에 회귀 테스트를 더한다(`reports/w-splitengine.md`): 클립을 기다리다 풀로 돌아간 애니메이터가 빈 상태 이름을 틀던 것, 물리 시계를 되돌릴 때 지면 누적기만 바뀌던 것, DX12 에서 놓인 텍스처의 전송 시리얼 칸이 남던 것.
- 책임별로 쪼갤 큰 클래스 가운데 `Source/Game/Framework` 의 셋이 남았다: `CharacterAppearanceComponent` · `AbilitySystemComponent` · `CameraDirectorComponent`(조사 `LT-wt/notes/w-split.md` 의 차례 8 · 9 · 12).
- 컴포넌트를 손으로 등록하는 목록 일곱이 남았다(자리와 까닭은 `reports/w-complist.md` 「남긴 것」). 에미터 · 내비게이션 · 리스너는 자동 등록으로 옮겼다. 어댑터 객체 둘: `IAnimationLODClient`(`PROPERTY( Interface )` 포트로 바꾸면 옮길 수 있다) · `INavGeometrySource`(등록 순서가 우선순위다). 바로 등록하는 목록 다섯: `AnimationSubsystem::registerMesh` · `ScenePhysicsSubsystem::registerComponent` · `registerCollider2D`(순서가 바뀌면 물리 결정성을 봐야 한다) · `UIWidgetComponentSubsystem::registerComponent` · `GameFeatureComponentSubsystem::addReceiver`.
- 단일화 묶음에서 합치지 않고 남긴 세 곳을 다시 본다(`reports/w-unify.md` 「남긴 것」): 명령 기록 넷 판의 `startGame` 에서 판을 다시 여는 몇 줄(여는 함수가 판마다 다르다) · 문서 패널 위임을 옮기지 못한 패널 8 개(모델 API 가 다르거나 문서 글이 모델 밖 값에 달렸다) · 카드 간격 둘(손패 1.2 m, 갈림길 1.1 m — 맞추면 그림이 바뀐다).
- 나뉠 필요가 없는 함수 · 파일은 합친다(사용자 결정 2026-12-30). 함수는 `w-toggle`, 작은 헤더는 `w-smallheader` 가 하는 중이다.
- 개발 도구만 부르는 런타임 공개 함수 1,284 개를 도구로 옮긴다(사용자 지적 2026-12-29: 테스트 · 개발 도구만 부르는 함수는 런타임 클래스에 두지 않는다. `REFLECT( DevReflect )` 나 DevTools 모듈로 옮긴다). w-public 이 옮긴 것은 23 개다. 나머지는 비공개 값을 읽거나 도구 여러 파일이 써서 남겼다(`reports/w-public.md` 「버린 가설」 · 「남긴 것」 2). 게임 기능인데 아직 쓰는 게임이 없어 테스트만 부르는 함수는 남긴다(사용자 결정 2026-12-29).
- 값을 하나 더할 때 두 곳 이상을 고치는 열거 19 종이 남았다(자리와 까닭은 `reports/w-switch7.md` 「남긴 것」, 판정은 합칠 때 코드를 읽고 정했다). 외부 API 값 대응은 예외다.
  - 런타임 글 메타데이터 칸 하나를 더하려면 세 곳을 적는다: `PredefinedAnnotationField.xxx` 의 줄 · `ParsedPropertyInfo` 멤버 · `PropertyMetadata` 멤버(`reports/w-enums.md` 「남긴 것」). 애노테이션 표가 멤버까지 내게 한다. 위의 열거자 구조체 값 작업에서 함께 한다(사용자 결정 2026-12-30).
- 금지 이름 표를 줄인다: 병합 안 된 갈래가 없을 때 개명 이력 줄을 비우고 `CLAUDE.md` · `NamingCpp.md` · `preflight` 문장을 고친다.
- 빌드 폴더의 옛 산출물(`ImportLibraryStage`, 옛 `generated` · `Lib` · `Bin/Packs` · `LocalState` · `DerivedData`, `CookedPacks.txt`)을 지우고 다시 쿠킹한다.
- 저장 코드에서 같은 것을 여러 번 적는 자리 셋을 고친다(`reports/w-simplsave.md` 남긴 것 3 · 9 · 10): (1) `uint8` 깃발을 `StateIO::value` 로 읽으면 0 · 1 밖의 바이트를 받아들이는데 형식이 막지 못한다 — 저장되는 `uint8` 깃발 칸을 `bool` 이나 깃발 형식으로 바꿔 `value` 하나로 거절되게 한다. (2) 새 에셋 글의 `formatVersion="0"` 4 곳(머티리얼 그래프 · 프리팹 · 씬 템플릿, `MaterialGraphCompileResult.cpp`)을 그 종류의 지금 판에서 만들어, 판을 올릴 때 고칠 곳을 하나로 줄인다. (3) 바이트를 글 뷰로 보는 `reinterpret_cast<const utf8*>( x.data() ), x.size()` 45 줄(40 파일)을 `StringUtil` 의 뷰 함수 하나로 모은다.
- 저장 키 · 상태 바이트가 바뀌어 내부 형식으로 옮기지 않은 칸: `ShooterPlayerComponent` 의 투척(저작 6 · RuntimeState 5) · 근접(저작 6 · RuntimeState 4) · 맞음 표시 3, `ActionPlatformerGameModeComponent` 의 저작 `_rogueID` · `_upgradeDataPath` · `_rogueSeed`. 파서가 중첩 구조체의 칸을 바깥 자리에 펼쳐 쓰는 기능이 생기면 옮긴다(`reports/w-splitrest.md`).
- `Component` · `SceneComponent` · `GameObjectManager` 가 아직 연 `friend class GameObject` 3 곳을 `GameObject::ComponentStore` 로 좁힌다. 지금은 `Component.h` 가 `GameObject.h` 를 include 해야 해 순환이 된다(`reports/w-gosplit.md`).
- Core 밖의 테스트용 friend 31 건이 남았다(클래스 · 멤버 템플릿 21, 상태 코덱 형식 4, `SocketSet` 1, `#if` 안 멤버 2, 결과를 옮길 수 없는 함수 3). 자리는 `reports/w-devonly.md`.

## 3. 게임

- 병합 뒤 `hub_portals` 로 허브 복귀 시간을 재고, 남으면 문서 내용 짓기 · 등록까지 건너뛴다. `hub.scenario.xml` 에 복귀 한 번의 게임 모드 시작 수 단언(`WesternGameMode.Opened` 1 줄)을 넣는다. 단언은 갈래 `w-mainwork` 의 커밋 `dc259ddacaa` 에 적어 두었고 한 번도 돌리지 않았다.
- 처음 보는 셰이더를 쓰는 맵의 첫 진입 시간을 단독 실행으로 잰다(`Automation.Timeline` 에 느린 프레임의 상위 구간을 싣고, 로딩 화면이 PSO 준비를 기다리게 할지 정한다).
- 미니게임 열하나(지하 등불 · 종루 · 철갑 전선 · 골짜기 · 가라앉은 사원 · 가면 릴레이 · 별길 순례 · 마지막 야영지 · 고철 원정 · 달빛 결투 · 항구 심부름꾼)에 전용 모델 · 그림을 넣는다(메인 폴더의 임포트 작업. 음악은 이었다).
- 사격장 보스에 전용 몸(모델)을 준다(전용 공격은 끝났다. 메인 폴더에서 임포트한다 — 미니게임 전용 모델 줄과 함께).
- 허브의 서버 가방에 남은 몫을 채운다(`reports/w-bagclient.md` 남긴 것 1 ~ 4):
  - 버린 사람과 주운 사람의 저장이 한 트랜잭션이 아니다. 서버가 비정상 종료하면 그 사이의 아이템이 겹치거나 사라진다.
  - 바닥의 아이템은 서버를 다시 띄우면 남지 않는다.
  - 허브에는 플레이어가 아이템을 얻는 규칙이 없다(`giveItem` 은 서버 · 개발 명령 전용). 지금은 서버에서 넣어 줘야 가방이 찬다.
  - 바닥 아이템의 서버 → 클라이언트 왕복(`HubPickupReplication::publish` · `applyVisible`)과 가방 화면 조작에 자동 테스트가 없다. 위의 얻는 규칙이 생기면 두 클라이언트 시나리오(`login-connect-session mmo`)에 버리기 · 줍기를 더한다.
- 커밋들이 남긴 게임 기능의 남은 몫을 구현한다(판정 근거와 막힌 까닭은 `reports/w-gamefeat2.md`):
  - 지금 할 수 있는 것: 2D 도르래(Box2D 3 에 도르래 관절이 없어 제약을 직접 푼다) · 2D 물과 부력 · 벽을 도는 물 흐름(흐름 지도) · 좀비의 NavAgent 이동(씬이 함께 쓰는 NavGrid 먼저) · 자율 행동이 시설까지 걸어가기와 요리 · 정수(생존 욕구 표의 배고픔 · 목마름 먼저) · 부위 파괴 모습 · 적의 예고 번쩍임과 처치 연출(메트로배니아 적의 보이는 오브젝트 먼저) · 미키리와 점프 반격 · 영웅 역할 상성(영웅끼리 피해를 주는 길 먼저) · 디버그 HUD 의 마우스 누름 고르기와 물체 위 값 표시.
  - 서버 권위 · 복제가 먼저인 것: 길든 생물의 상태와 성장을 클라이언트에 복제 · 육성(`CreatureLife`)의 서버 권위 · 길드 순위의 서버 검증(서버 권위 분대전이나 리플레이 검증).
  - 쓰는 곳이 생기면 하는 것: 방 규칙 값의 클라이언트 복제(클라이언트에 읽는 곳이 없다) · 쥔 물건을 남에게 보이기(복제되는 씬에 집을 것이 없다) · 세력 영역과 여러 지점 순찰의 런타임 부품(항구 심부름꾼은 이것 없이 끝났다).
- 승 · 패 시나리오의 남은 판을 채운다: survivalhorde 의 이기는 판(이름 없이 산 감염체를 고르는 수단 먼저) · 넷 매치 셋(shooter3d_floormatch · shooter3d_raid · world_boss)의 지는 판. 넷 매치는 서버 둘 · 클라이언트 둘을 실제로 돌려 되살아나는 자리 · 사선 · 시간을 본 뒤 쓴다(`reports/w-coverage.md`).
- 고철 원정: 시나리오 시간을 재고 `LoadBudgets.json` 줄을 채운다.
- 거점 창고: `EstateStock` · `EstateShipment` 키에 품질을 더한다(수확 작물을 `<Good>` 으로 두는 콘텐츠가 생길 때).
- 채널 대기 순번을 창구에 보인다(와우 · 파이널 판타지 14 의 서버 대기열이 순번을 보인다). 응답은 이미 `ChannelReply::_queuePosition` 을 싣지만 앞사람이 빠져도 갱신되지 않는다: 한 사람이 빠질 때마다 줄 전체에 알리지 않고, 창구가 열린 동안 주기로 다시 묻거나 서버가 주기마다 모아 알린다(주기는 설정 칸).
- 임무가 만든 것의 치움 목록을 하나로 모은다(둘째 임무형 미니게임이 생길 때).
- 무료 상용 모델 · 텍스처 · UI 그림을 더 넣는다(소리는 들였다. 메인 폴더에서 임포트한다. 받아 둔 원본과 손으로 받을 목록은 `reports/assets2.md` 남긴 것 1 ~ 3).
- DLC: 스토어 SDK 의 소유 조회를 붙인다.

## 5. 렌더 · 검증 · 도구

- 비동기 컴퓨트 포크 · 조인 비용(147 ~ 335 us/프레임)을 줄인다 — `-gv_asyncCompute=0/1` 을 맞대어 재고, 일이 작은 프레임은 그래픽스 큐에서 돌리는지 본다.
- 켜짐 조합이 늘어 `RenderGraph` 의 계획 수(`RT.Graph.planBuilds`)가 얼마나 느는지 본다.
- 전체 검증을 빌드 시간을 빼고 20 분 안으로 줄인다(사용자 결정 2026-12-29, 어림은 `reports/testspeed2.md` 1 절):
  - 게임 인스턴스가 설 때마다 다시 하는 남은 일을 줄인다: `localizationAndInputMap` 150 ms · `audioAndCharacterData` 123 ms(지난 측정 — gamesettings · 로딩 팁을 뺀 뒤 다시 잰다), 오디오의 엔진 쪽 검사 · 사본 · 클립 요청(`AudioEngine::loadEventLibrary`).
  - 프로세스마다 한 번씩 도는 내비메시 굽기(146 ~ 235 ms)를 줄인다. 구운 타일 캐시(`NavMeshBakeCacheSubsystem`)는 항목을 비우지 않는다: 런타임에 씬을 지어 내는 게임이 생기면 바이트 상한을 두고, 캐시 통계에 항목 수를 올린다.
  - 혼자 도는 항목(`RUN_SERIAL`)의 남은 4 곳을 줄인다: `close_window`(전경 · 커서) · `play_reload`(빌드 트리의 모듈을 다시 짓는다) · `device_lost` · `device_recreate`(`RemoveDevice` 가 다른 프로세스에 닿지 않는다는 근거를 공식 문서에서 찾지 못했다).
- 시나리오 실행 시간을 줄인다(`EditorWaitStable` · `WaitUntil` · OpenGL 시작 멈춤 · 작은 시나리오 모으기). 긴 시나리오부터(`hub_portals` 가 전체의 8%, 상위 50 개가 39%).
- `gv_timeScale` 을 직접 거는 시나리오 4 곳을 옮긴다: `character_surface` 는 골든 `rain` · `snow` 를 다시 기록하며, `auto_exposure` 는 그린 대기에 배율을 거는 기능을 실행기에 낸 뒤.
- OpenGL 시작 멈춤의 원인을 멈춘 자식의 스택으로 가린다(프로그램 읽기 · 재컴파일 안내는 아니다).
- 1 배속과 8 배속의 판정을 대조한다.
- 시험 틀 · 시나리오를 개편한다(시간 · 흔들림 · 중복, 층 나누기, 빠지는 단언 0).
- 기능 목록과 대조해 모든 기능에 결과를 단언하는 시나리오(화면 없는 층은 단위 테스트)를 만들고, 없는 기능은 구현한다.
- 부하 테스트: 누수 한도 실측, 애니메이션 LOD 끄고 다시 재기, 미루는 길 시나리오.
- 빈 캐시 셰이더 굽기 시간을 줄인다(다음 후보: 리플렉션용 레이아웃 변형을 조명 없이 컴파일 — appearance_lit DX11 픽셀 시간의 18 %. 리플렉션 결과가 같은지 실행으로 본다).
- 셰이더 편집 도우미(`shader-assist`): 변형을 켠 상태의 오진 수를 잰다(서버 확장에 변형을 켜는 명령이 없다 — `d83bed918d9` 본문의 남은 것).
- clang-tidy 에서 남겨 둔 것을 본다: `NOLINT(bugprone-branch-clone)` 7 곳 · `const optional<기본형>&` 128 곳. 끈 검사 셋은 끈 채 둔다.
- CMake 구성 시간을 재고 줄인다: `cmake --preset Ninja-Release` 다섯 번과 `--profiling-format=google-trace` 로 소스마다 도는 고리 10 곳 · `Generating done` 을 잰다.
- 예산 50 ms 를 넘는 린트 규칙의 남은 몫을 줄인다(`reports/w-lintfast.md`, 값은 C++ 세 파일 커밋의 최솟값 ~ 중앙값이고 부하가 덜할 때다): `cpp-style` 104 ~ 139 ms(파일마다의 inspect 약 25 ms · include 그래프의 기억된 JSON 약 800 KB · 전방 선언 요약 덩어리 4.7 MB), `layers` 59 ~ 87 ms(첫 규칙이 내는 판 해시 13 ~ 24 ms · 색인 셋), `folder-layout` 84 ~ 123 ms(부하가 있을 때 잰 값, `file_rules.py` 의 `_find_single_folder_problems` · `_find_test_place_problems`). 조용한 기계에서 `ab.py` 로 다시 재어 `naming-words` · `feature-refs` 가 50 ms 아래인지도 본다.
- codegraph 인덱스 반영 시간을 잰다.
- 구간 기록의 남은 것을 채운다(`reports/w-framestats.md`): 구간 전체의 스코프 요약 · 창 전체 보고의 가장 긴 다섯 프레임의 스코프 표 · 구간이 많은 시나리오의 JSON 할당(`toJSON` 의 reserve).
- 여러 GPU 프로세스가 겹칠 때 RHI 종료가 길어지는 원인을 가려 고친다(`reports/w-netexit.md`): 주기 검증의 `net_conditions` 에서 DX12 클라이언트의 RHI 종료가 약 13 초 걸려 15 초 시한에 강제로 끝났다(`NetPlay.DidNotExitWithin`). 같은 때 DX12 에디터 20.8 초 · GL 에디터 54.2 초였고, 겹치지 않으면 0.25 ~ 0.75 초다. 다시 지면 경고의 `last line` 과 자식 로그의 `Shutdown.PhaseEnded`(주인 `RHI <백엔드>`) 시각 차이로 단계(`gpuIdle` · `releases` · `resources` 등)를 고른다. 시한은 늘리지 않는다.

## 0. 1 ms 측정(전후 값을 커밋에 적는다)

보류: 사용자가 성능 최적화를 지시할 때(사용자 결정 2026-12-28 — 줄은 지우지 않는다).

- load 초과를 가려 고치거나 예산을 다시 채운다(`bash Scripts/verify/preflight.sh --from load --until load` — 고르면 부하 항목 전부를 재고 초과는 실패로 끝난다. 검증 `0c5f0240298` 에서 초과 119 건 · 재지 않은 항목 37 — 거의 모든 시나리오에 `Audio 최고치 43.1 MB > 예산 0.8 MB` 가 있다. 원인은 보지 않았다. 계측 정의가 바뀐 것인지부터 가린다: 바뀐 것이면 `FrameProfileReport::kInstrumentationVersion` 을 올리고 예산을 다시 채운다. 지금은 보고와 예산이 모두 판 0 이라 119 건이 그대로 나온다).
- 끊김 · 증가율이 있어 `load-budget fill` 이 채우지 않는 시나리오 4 개를 고친다: kit_round_action(구간 안 kit_nightswarm 60.0 ms — p95 32.5 ms 로 고르게 느리다 · kit_ruintrial 62.0 ms. 빌드 뒤 구간 기록의 `worstFrameScopes` 로 스코프를 얻은 뒤 고친다 — 명령은 1 절의 구간 기록 줄) · fracture_warm(파괴 적용 29 ms — 안쪽 구간 넷 `fractureApply.solve` · `.renderUnits` · `.groupBodies` · `.staticBodies` 로 가른다) · cloth x16(`FrameEnd` 천 하나 0.3 ~ 0.4 ms 를 기대한다) · instance_churn(증가율). kit_round 의 kit_voxelcraft 는 구간 최대 32.7 ms 로 문턱까지 0.6 ms 다.
- 새 끊김 판정으로 재지 못한 시나리오를 잰다: ui_screens(구간 없이 창 안에서 연다) · kit_round_story · kit_round_strategy.
- UI 글 배치를 태스크로 나눈 뒤 2.15 → 3.41 ~ 4.19 ms 다: 본문의 잠금 한 곳(문화권 언어 조회)은 고쳤다. push 뒤 1 절의 UI 글 배치 줄 명령으로 재고 손해면 나눈 커밋 둘을 되돌린다. 남은 공유 자리 2(`TextLayoutEngine.cpp` 의 `shapeSegment` · `FontSubsystem.cpp` 의 면 조회).
- panels_documents 의 창 내내 이어지는 텍스처 읽기(프레임당 2.6 회)의 원인을 가리고, 자동화 실행에서 폴더 트리 노드마다 `toAssetID` 로 표식 글을 짓는 것(`ContentBrowserPanel.cpp:1134`)과 조회마다 키 글을 새로 짓는 맵 찾기 5 곳(`EditorAssetIndex.cpp:678 · 692` · `AssetHotReloadSubsystem.cpp:661` · `PreloadJob.cpp:230` · `AssetDatabase.cpp:440`)을 없앤다.
- `ActionRogueRun::getBonus` 가 부를 때마다 `StatBlock` 을 새로 세는 비용을 잰다(`hurt` · `getMaxHealth` · `getMaxMana` 가 부른다. 측정하지 않았다. `reports/w-simplrule.md`).
- `SurvivorsRun` 의 걸음 · 적 생성이 능력치 키 `hashed_string` 을 매번 만드는 비용을 잰다(측정하지 않았다. `reports/w-simplrule.md`).
- `MaterialTintCache::getOrCreate`(`MaterialTintCache.cpp:16-35`)가 색을 선형으로 찾는 비용을 잰다. `applyLinear` 가 프레임마다 메시 수만큼 부를 수 있다(측정하지 않았다. `reports/w-simplrender.md`).
- `FreeTypeRasterizer::getKerning` 의 전역 잠금을 줄인다(kern 표가 있는 대체 글꼴의 글을 나눠 배치하면 글자 쌍마다 잠근다).
- 모든 `parallelFor` 의 부른 스레드 · 워커 청크 수를 `TaskSubsystem::WaitStats` 로 낸다(내보내는 곳은 `Engine.cpp:841-846`).
- 에디터 문서 패널의 첫 그리기 동기 준비 둘(catalog_editor 57 ms · audioevents 37 ms)과 multiplayer 패널의 세션 띄우기 306 ms 를 줄인다.
- 렌더 텍스처 뷰(뷰 하나에 542 us)의 빈 패스를 뺀 뒤 뷰 패스 시간을 load 로 다시 잰다.
- 4 백엔드 값으로 `load-budget fill` 을 다시 돌린다.
- 메모리 태그 예산을 다시 잰다.
- 태그 없는 메모리를 고치고 `Unknown` 비율 상한을 더한다.
- 1 ms 넘는 구간을 줄인다: 내비 군중 · 에디터 그리기 스냅숏 · 패널 · 캐릭터 이동 · 애니메이션 평가 · `submitGraph` · `PrepareHook` · 외형 틱 · `updateUI` · GPUScene.
- load 가 밟지 않는 키트 · 에디터 패널 · 온라인 · UI 를 잰다.
- `TickDispatchOrderBench` · `TickRegistryBench`(게임 스레드 서브틱을 더한 뒤 — 칸 길에 서브틱 항목마다 목록 훑기 하나) · `BodyDataEditBench` · `ui_widgets` 의 `Job.UI.Paint` 를 잰다.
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
- 저장 · 직렬화의 복사 넷을 재고 1 ms 를 넘으면 줄인다(`reports/w-simplsave.md` 남긴 것 5 ~ 8): 세이브를 풀 때 `applySlot` 과 `restoreSlot` 이 머리와 미니게임 스택을 각각 읽는다 · `SceneDocument::writeBinary` 가 아카이브 둘을 파일 아카이브에 다시 복사한다 · 상태 쓰기마다 `Archive::writeData` 가 버퍼를 한 번 더 복사한다(다 쓴 아카이브면 `Archive::releaseBytes` 로 바꾼다) · `GameStateSnapshot::upgradeEnvelope` 가 옛 판의 본문을 복사했다 붙인다.
- bindless 번호가 살아 있는지 묻는 비용을 잰다(`reports/w-simplrhi.md` 8): `RHIBindlessState::isLive` 가 공유 잠금을 잡고 DX11 · OpenGL · Vulkan · WebGPU 가 쓴다. DX12 만 잠금 없는 표를 본다. 병렬로 기록하는 Vulkan 에서 개발 검사 겹을 켜고 재고, 경합이 보이면 이미 있는 `_bufferReadSlots` 로 바꾼다.

## 1. 통합 빌드에서 할 일(메인 폴더, 시나리오는 `dev/automation` 아래)

- w-devname 합친 뒤 검증: 투사체(`ProjectileSimulation`) · 상점(`ShopManager`) · 게임 플래그(`GameFlags`)의 저장 칸 10 개가 개발 구성과 배포 구성에서 똑같이 저장되는지 실행으로 확인한다(개발 구성에서만 빠지던 결함을 `0e9091fbfa6` 에서 고쳤고 실행 확인은 안 됨).
- 서식 몸통이 헤더 템플릿에서 `FormatString.cpp` 로 간 뒤 `StringBenchTest` 가 10 % 넘게 느려지지 않았는지 잰다(`reports/w-freefnowner.md`, 성능 작업이라 사용자가 지시할 때만. 빌드 · 링크 · 단위 테스트는 통과했다).
- `-scenario-backends=all -rhi-validation` 으로 시나리오 전체를 돌려 장치 소실 · `RHI.AllocationLeak` 0 을 본다(묶음 검증의 로그에서 `Serialization.*` · `XMLFields.DefaultUnrestored` · `Xml.ElementReadFailed` 는 일부러 틀린 입력을 넣는 테스트의 것뿐이다).
- 결정성 비교에서 다시 진 네 건의 원인을 고친다(dx12 · `d10942ed239`, 견준 19 건 가운데 15 통과. 명령: `py -3 -m Scripts scenario-bisect <체인> <단계> --determinism --backend dx12 --preset Ninja-Release`, 값은 `reports/verify11.md`): (1) `auto_exposure` — 혼자와 두 번 이어가 `exposure_first` 6,221 · `exposure_adapted` 21,317 화소에서 1 다르고 `exposure_settled` 는 같다. 두 실행의 걸음 · 기다린 프레임 수는 같으니 프레임 수 탓이 아니다. `camera.cut` 바로 뒤의 `<WaitUntil watch="Render.ExposureAdaptation" atMost="0.01">` 가 한 번도 재지 않은 값 0 을 보고 바로 참이 돼 어두운 벽에 적응하기를 기다리지 않는다 — 기록을 새로 시작하면 재기 전까지 참이 될 수 없는 값을 두고 다시 견준다. (2) `shooter_3d_enemy_death` · `shooter_3d_slice` — 먼 적 둘레(x 331 ~ 367 · y 77 ~ 96)의 3 ~ 38 화소가 1 ~ 2 다르다. 뷰 기록 시작 프레임을 고친 뒤에도 남았으니 원인이 그것만은 아니다. (3) `character_surface` — `clean` 의 머리카락 가장자리 한 화소(1049, 235)가 1 다르다. 함께 고칠 것: 견줄 사진 단계가 없는 `ui_capture` 를 손으로 `--determinism` 으로 부르면 "앞 단계에 따라 다르다" 로 진다 — 주기 검증처럼 `takes_compared_photo` 로 먼저 가린다. `shooter_3d_slice` 는 묶음 검증에서도 한 번 졌다(`672ef563f1e`, dx12 의 `death_e` 가 골든과 1.2014 % 다름, 한도 1 %). 쓰러지는 적의 자세만 달랐고, 앞 단계 22 개를 붙여 다시 돌리면 통과했다.
- `shooter_3d_slice` 의 `death_e` 가 가끔 지는 원인을 고친다. 실행기가 게임 걸음 여덟을 호스트 프레임 하나에 묶는데 LOD 의 뷰는 호스트 프레임마다 바뀌어, 포즈 갱신 주기와 래그돌 시작 자세가 실행마다 갈린다. 갈래 `w-mainwork` 의 커밋 `20a003b6b4b`(23 파일, 미완 — 빌드가 한 번 졌고 다시 짓지 않았다)를 빌드 → 단위 테스트 → `scenario-bisect hub.shooter3d shooter_3d_slice --determinism --backend dx12` → 네 백엔드로 끝낸다. 그 전까지 지더라도 골든을 다시 뜨지 않는다(`reports/w-mainwork.md`).
- 골든이 바뀌었는지 남은 3 개 시나리오를 네 백엔드에서 본다: `bow_shoot` · `customize_head_hidden` · `shooter_3d_autoplay`(주기 검증이 돈다).
- 겹친 미니게임에서 돌아온 바로 다음 프레임의 누름이 발동으로 잡히지 않는 까닭을 찾는다(`card_room` 이 두 걸음을 지나 누르게 피해 갔다 — 입력 맵 다시 읽기 · `resetFrameState` · 게임 레이어 켜고 끄기는 그 구간에 없고, 4 프레임을 눌러도 잡히지 않는다. 가상 입력이 그 프레임에 장치 상태를 비우는지부터 본다).
- 저장소 밖에 둔 서버 설정에 새 필수 칸 넷을 적는다(`reports/w-onlineleft.md`, 없으면 서버가 뜨지 않는다): 경제 `_policy` 의 `_maxPendingReceiptPerAccount` · `_maxPendingReceiptCount`, 라이브 운영의 `_eventReloadPeriod` · `_eventStartGrace`.
- 서버 목록 화면(`ServerBrowserScreen`)과 핑 휠을 여는 시나리오를 만든다(`reports/w-diagui.md` — 뷰모델을 정본으로 모은 뒤 이 두 화면만 돌린 적이 없다).
- Debug 앱에서 렌더 스레드를 세우고 풀 때 `ThreadRole` 단언이 나지 않는지 본다(`reports/w-simplserver.md`). 운영 서버의 금칙어 파일이 UTF-8 인지 확인한다 — CP949 면 이제 채팅 서버가 서지 않는다.
- Linux-Fuzz 프리셋에서 `Test/Integration/Fuzz/FuzzJSONDocument.cpp` 를 짓고(Windows 는 구문 검사만 했다), 빈 `Tools` 에서 `setup --install` 을 돌려 `extracted_archive` 로 모은 압축 풀기를 본다(`reports/w-simpldata.md`).
- 좌우 Shift · Ctrl · Alt 의 조합 키 판정과 가상 조이스틱, 연령 등급 화면의 숫자판(취소 · 틀린 PIN)에 회귀 테스트를 만든다(`reports/w-simplwatch.md` — 정리한 뒤 이 셋을 부르는 테스트를 찾지 못했다).
- 폰 없이 입력을 읽는 6 곳(주문서 · 윈치 갈고리 · 직업 · 표식 · 동행 신호 · 허브 가방)이 UI 가 입력을 먹었을 때 · 모달 화면이 열렸을 때 · 리플레이를 트는 동안 나가지 않는 것을 `ControlSystem::wasLiveActionTriggered` 의 단위 테스트로 단언한다(`reports/w-simplui.md`). 나가야 할 때 나가는 쪽은 시나리오가 통과했다(`66713151bc2`).
- 접속한 허브에서 I 가 가방을 열고 L 이 가까운 바닥 아이템을 줍는지 화면으로 본다(`reports/w-bagclient.md`, 단위 테스트는 통과했다. 그 단계가 있는 시나리오가 없다). 앞 빌드의 서버 · 클라이언트와는 접속되지 않는다(둘 다 새로 짓는다).
- 가라앉은 사원의 늑대 몸을 화면으로 본다(`reports/w-temple.md`): 방향(+Z 를 앞으로 보았다) · 크기 · 걷기 섞임. `sunken_shrine_slice` 에는 사진 단계가 없다.
- Blender 애드온을 Blender 안에서 한 번 돌린다(`reports/w-convention.md`): 모듈 파일과 이름이 snake_case 로 바뀐 뒤 bpy 를 쓰지 않는 모듈만 불러 봤다.
- Linux · Android · 웹만 짓는 코드를 처음 컴파일한다(이 묶음의 개명 · 상수화 뒤 한 번도 짓지 않았다): `GL/Linux` · `Backend/Linux` · `Device/Web` · `WebWindow.cpp`, `InputSubsystemX11.cpp` · `WaylandTextPainter.cpp` · `WaylandShmBuffer.cpp` · `WaylandSplashBackend.cpp`(뒤는 구문 검사도 하지 못했다) · `LinuxGamepadBackend.cpp` · `ATSPIAccessibilityBridge.cpp` · `ScopedAndroidJNI.cpp` · `PlatformInputSubsystem.cpp` 의 Android 갈래, `X11Window.cpp` · `TestFilePosix.cpp` · `TestServiceManagerChannelSocket.cpp`(`w-internal` 의 개명), GCC · emcc · NDK 의 `StructRows` 단언 · `RHIPlatformBackendTable` · `getEnumText`, Linux 의 libEngine.so 링크(`undefined reference to inflate` 류) · Vulkan 백엔드의 `VulkanRHIBarrier.h` 와 `VulkanRHISwapChain.cpp` 의 Linux 갈래, 끝에서 `<이름>.cpp.gen.inl` 을 include 하는 Linux 전용 `.cpp`. `w-folders` 가 옮긴 폴더도 이 구성들에서 처음 짓는다. 서비스 창구 이름을 바꾼 넷도 본다: `XTestInputInjectorSubsystem.cpp` · `WebPackChunkSource.cpp` · `ATSPIAccessibilityBridge.cpp` · `TestAndroidAssetFileReader.cpp`. 자유 함수를 옮긴 플랫폼 파일도 처음 짓는다: `LinuxWindowBackend.cpp` · `WaylandWindow.cpp` · `LinuxFileWatcher.cpp` · `PosixCrashHandlerProcessHook.cpp` · `PosixCallStackCapture.cpp` · `WebGPURHIDevice.cpp` · `WebSocketStreamTransport.cpp` · `AndroidMain.cpp`. 이름을 접두어와 단수로 되돌린 뒤의 이 구성 파일 전부와 `FuzzEngineScope.cpp` 도 구문 검사를 하지 못했다(`reports/w-container.md`).
- `knight` · `ubc_player_body` 리그에 `LookAt` 눈 오프셋과 `bend_direction` · `soft_ratio` 를 적고 골든을 다시 뜬다. 얼굴 클립 임포트 규칙에 허용 오차(`animationCurveTolerance`)를 주고 다시 임포트한다.
- `AnimationGraphParameterEditor.cpp` 의 탭 글을 현지화 키로 옮기고 `App --gather-text` 로 표를 다시 짓는다.
- 묶음 검증을 빌드 시간을 빼고 20 분 안으로 줄인다(`reports/w-fastverify.md`, 구간별 값은 `git log -S'묶음 검증을 빌드 시간을 빼고' -- docs/NEXT.md`). 큰 묶음의 지난 값은 gpu-release 18 ~ 32 분 · changed 1 ~ 7 분 · cpu 1 분이다. 줄일 곳은 가장 긴 줄 `Scenario.hub.onebackend` 를 나누는 것이다.
- 하나씩 도는 체인을 본다: 범위 실행에서 건너뜀(13)으로 끝나는 체인 항목의 단계 표시, `scenario-bisect --chain` · `golden-review` 를 `.onebackend` 이름으로 돌려 본다.
- `SW_ENABLE_COMPLEX_TEXT=ON` 으로 한 번 짓는다(기본이 꺼져 있어 그 구성의 8 파일이 컴파일되지 않는다).
- 전체 tidy 를 끝까지 돌려 결과를 본다: 시작 줄 `[tidy] 진단 N 건 가운데 K 건은 <sha> 뒤 바뀐 파일의 것이라 가린다` 와 `STALE` 결과.
- 장부 고침(`w-left10`)의 남은 확인: 인벤토리 상태 바이트의 칸 차례가 바뀐 옛 세이브(판 0 그대로 — 검증 · 개발 기계의 옛 세이브 · 진행 파일을 지운다), LaneBattle HUD 를 눈으로 본다.
- 게임의 작은 다섯 줄(`w-gamesmall`)의 남은 확인: 서버를 띄운 채널 창구의 거절 줄(`HubKiosk.ChannelRefused`) — 이 로그를 내는 시나리오가 없다.
- 저장소 밖 운영 도구가 제재 조회 글을 읽으면 맞춘다: `mute=` · `match=` 가 `chat_mute=` · `match_ban=` 으로 바뀌었다(`w-switch5`, 저장소 안에서 옛 글을 읽는 곳은 0).
- 게임 기능의 남은 건(`w-gamefeat2`)에 시나리오 판정을 넣는다(`reports/w-gamefeat2.md`, 단위 테스트 · `debug_stats` · `monster_collector_slice` 는 통과): 허브의 방 창구(`LobbyDesk`) · 초원 마을의 육성 판(`SproutBoard`) · 전장의 전투기 총과 파괴.
- 체형 마디 비율(`w-body`)의 남은 확인(단위 테스트 · `shooter_3d_body_shape_hands` · 슈터 골든은 통과): 시나리오가 보지 않는 화면 — `Body.Weight` 양 극값의 몸통 · 넓적다리 · 정강이, 짧은 팔 · 어깨 폭 양 극값의 3인칭 두 손 견착, 3인칭에서 체형을 바꾸고 1인칭으로 돌아온 첫 프레임의 시점 총 자리.
- 감시 글 · 기여 서브시스템의 메모리 용도 · 읽기 지문(`w-misc2`)의 남은 확인(단위 테스트는 통과): 언어를 바꾼 뒤 게임을 다시 시작할 때 현지화 프로젝트 · 입력 맵 · 오디오 이벤트를 다시 읽지 않는지, 에디터 확장을 핫 리로드한 뒤 기여 서브시스템의 할당이 제 메모리 태그에 쌓이는지.
- 저장소 밖 서버 설정을 옮긴다: Trade 의 `_inviteTimeout` · `_idleTimeout` 이 `_session` 아래로, `admin` 이 `_roleLimit` 꼴로 갔다(`Hub.online.json` · `LoadBot.online.json` 은 옮겼다). Matchmaking 의 `_partyLobby` 에 필수 칸 `_inviteSentBurst` · `_inviteSentRefill` · `_inviteReceivedBurst` · `_inviteReceivedRefill` 을 더한다(없으면 기동 오류다).
- 게임 기능(`w-feat7`)의 남은 확인: 적 상태 바이트의 SENM 칸 셋(호환), 에디터 UI PSO 의 다시 만들기 · 되돌리기(`imgui.hlsl` 을 고쳐 Ctrl+F8 한 번).
- 슈터의 엄폐 · 명중 표시 · 때맞춘 장전에 시나리오 판정을 넣는다(`reports/w-gamefeat.md`): 한 번 돌려 값을 얻은 뒤 적는다.
- 자기 몸 예측을 화면으로 본다(단위 테스트만 있고 시나리오 판정이 없다).
- 그림을 본다: camera_shake · mesh_modifiers · rig_debug_panel · kaykit_rig · taa_line_grid · sky_clouds · pixel_town_slice · water_wake · content_thumbnails · wild_west 동물 · TAA 앨리어싱 제외.
- 비어 있는 시나리오 값을 채운다: 화면 분할 둘째 사용자 이탈 · 슈터(과열 · 엄폐와 근접 · 망토) · JRPG(패배 · 부활 · 살펴보기) · 사냥 흥정 결렬 · 서부(휘파람 · 날씨 · 명예 가격 · 상점) · 서식지 상실.
- 웹 · Android 정적 링크의 `DevFeature.Attached` 를 본다.
- 서버 개발 콘솔을 돌려 본다. Linux-Fuzz 에서 `Fuzz.SaveHeader.Smoke` 를 돌린다.
- `Web-Release` · `Android-Release` 링크를 본다.
- Dawn 시나리오 체인과 `web-package-check` 를 돌린다.
- `server-image` 를 돌린다.
- `render-doc-inspect --png` 를 돌린다.
- 보류(사용자가 성능 최적화를 지시할 때 — 부하 측정은 그때만 돈다): `load-budget fill --all`(예산 95 건 · panels_documents · panels_play 의 새 구간 31 개 · `editor.load.net_kits` 줄), dx11 `panels` 의 `GPU.ForwardOpaque` 전 · 후(늘면 `2d653601ca7` 을 되돌린다), 뷰 패스 시간(capture_views), `testbed.load.(appearance_churn|character_move|character_parts)`, `GameInstance.StartPhases` 의 `localizationAndInputMap` · `subsystems` · `audioAndCharacterData` · `firstScene` 과 `[CacheStats]` 적중 수(집계 `scratchpad/ts2/phases.py`), 부하 보고의 `GT.Mesh.dynamicWeldSorts`, `testbed.load.ui_widgets` 의 `bodyMicros / 120` · fracture_warm(`reports/w-perftext.md`), 이동 스코프(걸음마다 버튼 이름을 찾는 비용), kit_round_action 의 `worstFrameScopes`(`reports/w-framestats.md` 3 번), `load/locomotion_2d` 가 8 명을 그리는지 · `impostor_forest` 여유.

## 4. 리플레이


## 7. Linux

- `linux-verify` 를 돌려 빌드가 되고 크래시가 없는지 본다(include 대소문자 · 오디오 3 TU 의 컴파일). 판정 실패와 골든은 맞추지 않는다(사용자 결정 2026-12-30).
- `kaykit_combat` 의 `.vk.linux` 골든 2 장을 다시 뜬다(쓰러지는 때가 바뀌었다, `1e00608296f`).
- `.linux` 골든을 다시 뜨고 editor.flowterrain GL 크래시를 본다.
- 잠금 계약을 붙인 `EpollStreamTransport.cpp` 가 컴파일되는지 본다(`w-contracts`).
- `RHI/GL/Linux/GLXPlatformContext.cpp` 가 컴파일되는지 본다: 매크로 상수를 `constexpr` 로, 함수 형식을 `using` 으로 바꾸고 실패한 컨텍스트의 해제 조건을 한 겹으로 줄였다(Windows 에서는 검사할 수 없다).
- UI · 입력 정리(`w-simplwidget`)가 고친 Linux 전용 파일 넷이 컴파일되는지 본다: `InputSubsystemX11.cpp` · `LinuxGamepadBackend.cpp`(진동 지우기를 `stopVibration` 하나로) · `X11PlatformClipboard.cpp` · `ATSPIAccessibilityBridge.cpp`(`-DSW_ENABLE_ATSPI=ON`). `PlatformInputSubsystem.cpp` 와 `MicrophoneDevice.cpp` 의 Linux 구간도 함께 보고, 두 파일의 웹 · Android 구간은 8 절의 웹 · Android 빌드에서 본다. 넷에 남긴 `EngineSubsystems.h` include 가 아직 쓰이는지도 본다.
- 이름 계약을 맞추며 고친 Linux · 웹 전용 파일 다섯이 컴파일되는지 본다(`reports/w-contracts.md` 남긴 것 2, Windows 에서는 검사할 수 없다): `PosixPlatformFileSystem` · `ImGuiX11PlatformBackend` · `WaylandTextPainter` · `ATSPIAccessibilityBridge` · `WebSocketStreamTransport`(이것만 웹 빌드).

## 8. 플랫폼 · 실기기

- Web-Shipping 의 `web-package-check` 와 `web/dominput` 시나리오.
- 웹에서 물 픽셀 단계의 텍스처 칸 수를 재고 물결을 읽게 한다(지금 웹은 물결을 읽지 않는다).
- `wss://` 세션을 실제 브라우저 · 서버로 돌린다.
- Android 에뮬레이터: 패키지 기동 · 회전 · 터치 · 클립보드 · IME · 소리(AAudio), `Android-Release` 링크. 이번 범위다. SDK 라이선스는 사용자가 동의했다(2026-12-29). 아래 줄로 만든 개발 APK 를 깐다(배포 APK 는 `-scenario` 를 받지 않는다). `dev/` 팩이 마운트되고 시나리오 종료 코드를 읽을 수 있는지도 처음 본다.
- 메인 폴더가 비면 Android APK 를 처음 만들어 본다. 먼저 `py -3 -m Scripts setup --platform android` 로 `platforms/android-37.2` 를 받는다(없으면 배포 · 개발 APK 모두 `missing Android tools` 로 멈춘다). 이어 `py -3 -m Scripts build-package --platform Android --development` 로 `Android-Release` 의 컴파일 · 링크 · 쿠킹 · 묶기를 본다. 에뮬레이터까지의 명령 차례는 `reports/w-apk.md`.
- 실장치에서 Vulkan AMD 브레드크럼 · 타임스탬프 슬롯을 본다.
- PostgreSQL · RESP 로 `OnlineLoadBot ledger_mix` 를 돌린다.
- Linux ARM64 전용 서버를 실기에서 확인한다.
