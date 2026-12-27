# CommonStructures

같은 일을 하는 형식은 하나만 둔다. 새 형식 · 함수 · 열거를 만들기 전에 아래 영역 절(`## …` 제목을 검색해 그 절만 연다)에서 그 일을 찾는다. 있으면 정본을 쓰고, 정본이 받지 못하면 정본을 넓힌다(옆에 새로 만들지 않는다). 따로 둘 근거는 CppStyle 의 둘뿐이다: 합치면 성능이 숫자로 떨어짐, 형식이 막던 결함을 옮길 수 없음.

공용 형식(Core · Foundation 의 새 형식, 여러 폴더가 쓸 결과 형식 · 열거 · 도움 함수)은 공용 형식 갈래(작업 종류 `restructure`)만 만든다. 결함 수정 · 기능 작업자(`implement`)는 표에 없는 공용 형식이 필요하면 만들지 않고 자기 폴더 안에서 끝내거나, 필요한 형식을 보고에 적는다. 통합 담당이 그 보고를 모아 공용 형식 갈래를 띄우고, 갈래끼리 따로 들인 같은 일 형식은 합칠 때 정본으로 모은다(에이전트 `integrator`).

## 기본 · 컨테이너 · 수학

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 열거자 수 · 열거자 순회 | 끝 표식 `Count` + `kEnumCount<E>` · `EnumRange<E>`, 이름이 필요하면 `EnumNameCache::findEnumInfo<E>()` · `tryParseEnum<E>` | Core/Container/EnumArray.h · Foundation/Reflection/EnumNameCache.h | 마지막 열거자 + 1, `<= X::Last` 순회, 정수로 돌며 이름 견주기, `getEnumName` 견주기 |
| 종류마다 한 줄인 표인데 종류가 그 표의 줄을 고르는 데만 쓰인다(데이터 글 · 저장 값 · `switch` 에 나오지 않는다) | 서수 열거를 두지 않고 줄을 이름 있는 멤버로 선언한 구조체 하나(`StructRows<구조체, 줄>`): 멤버 한 줄이 이름과 값을 함께 낸다. 줄 하나는 멤버로 읽고(`shader._instances`), 모두 도는 것은 `view`, 줄마다의 값 배열 자리는 `getIndex( rows, &T::_member )`. 줄 형식은 하나이고 종류마다 갈라야 하면 멤버를 더하지 않은 파생 형식(`ComputeShaderBuffer` · `ComputeShaderUAV`). 줄을 더할 때 고치는 곳은 그 멤버 한 줄이다. 쓰는 곳: 컴퓨트 셰이더 매개변수(GPUCullShader.h) · 소리 그래프 값(AudioGraph.cpp) · 리그 노드 출력 핀(RigIKNodes.cpp). 멤버 기본값을 든 구조체를 `constexpr` 상수로 둘 때는 감싼 클래스 밖에 선언한다 | Core/Container/StructRows.h | 서수 열거(`enum Parameter { A, B, Count }`) + 그 열거를 열쇠로 든 `EnumArray::makeKeyed` 표, 끝 열거자로 센 배열 크기 |
| 열거로 남아야 하는 종류(데이터 글 · 저장 값 · `switch` 에 쓰인다)에 딸린 값(성질 · 크기 · 칸 구조체)을 열거와 함께 선언. 먼저 위 줄(`StructRows`)과 열거자 이름(`getEnumName` · `tryParseEnum`)으로 되는지 본다 | 열거 옆의 목록 매크로 `SW_<이름>_LIST( X )` 하나에서 열거자와 표의 줄을 함께 낸다(`SW_MEMORY_TAG_LIST` · `SW_TILE_FLAG_LAYER_LIST` · `SW_USER_SETTING_KIND_LIST`). 다른 파일의 표도 같은 목록에서 줄을 낸다(`SW_REFLECT_BUILTIN_KIND_LIST` → `UIBindingValue.cpp`). 크기만 따라가는 배열은 표에서 센다(`SW_COUNT_OF( 표 )`) | Core/Memory/MemoryTag.h · Engine/World/TileMap/TileMapData.h | 열거와 손 표를 따로 적고 `static_assert( SW_COUNT_OF( 표 ) == Count )` 로 맞추기, 수를 글자로 적은 배열(`[3]`) |
| 외부 API(RHI 백엔드 · 플랫폼 OS)의 값에 대응시키는 표 | 외부 API(RHI 백엔드 · 플랫폼 OS)의 값에 대응시키는 표는 하나를 더할 때 고치는 곳 1 의 예외다(사용자 결정 2026-12-28). 빠진 줄은 컴파일이 잡게 둔다 | Core/Container/EnumArray.h | 열쇠 없이 값만 나열한 배열(빠진 줄을 컴파일이 못 잡는다) |
| 열거자와 그 값을 든 반사 칸(`PROPERTY`)을 함께 선언 | 같은 목록 매크로의 줄이 칸도 낸다(`PROPERTY propertyArguments Type _##name{};` — `SW_AUTOMATION_WATCH_RULE_LIST`). 리플렉션 파서는 펼친 선언의 annotate 를 읽고, 데이터 이름 검사 · 개명은 `serialized_rename.py` 의 `_expand_member_macros` 가 편다(목록 · 줄 매크로는 같은 파일) | Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h · Scripts/source_edit/serialized_rename.py | 목록 줄과 `PROPERTY` 칸을 따로 적기, 칸 이름과 속성 이름을 목록의 두 열로 적기 |
| 열거 값의 "없음" | `optional<E>`(멤버 · 반환값. 이름 조회는 `tryParseEnum` 의 결과 그대로 — `findGamepadButtonByName` · `findMouseButtonByName`). `sw::optional` 은 값 복사 · 리터럴 형식이 아니라 잠금 없는 큐에 싣는 값은 `None` 열거자를 둔다(`EditorUICommandKind::None`). 늘 채워지는 칸의 자리 표시 초기값은 값 초기화 `{}` | Core/Base/expected.h · Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h | 끝 표식 `Count` 를 "없음" · "아직 안 정함" 으로 두기, 조회가 `Count` 를 돌려주기 |
| 헤더가 이름만 쓰는 공용 값 형식의 앞 선언 | `Core/CoreFwd.h`(`AbsolutePath` · `Duration`), `Engine/Base/EngineFwd.h`(`AssetID` · `StateIO`), include 상한에 세지 않는다 | Core/CoreFwd.h · Engine/Base/EngineFwd.h | 헤더마다 손 `class X;` |
| 형식에 `serializeState( StateIO& )` 가 있나(물려받은 것 포함) | `HasSerializeState<T>`(생성 코드의 `kOverridesSerializeState` 와 함께 본다) | Engine/Base/EngineFwd.h | `void_t` · `declval` 판정 사본 |
| 유한한 실수인가 | `MathUtil::isFinite` | Core/Math/MathUtil.h | `x - x == 0` · 지수 비트 손 판정 |
| 크기를 믿을 수 없는 실수(데이터 · 피해 · 통계)를 정수로 | `MathUtil::roundToIntClamped<TInt>`(버림은 `floor` · `ceil` 뒤에). 믿는 값만 `roundToInt`. `Duration` 단위 생성은 자기 끝값을 둔다 | Core/Math/MathUtil.h | `static_cast<int>( x )` · `x + 0.5`, `clamp` 뒤 캐스트 |
| 스케일 없는 자세(자리 + 회전: 바퀴 · 뼈 자세), 로컬 점 옮기기 · 상대 자세 · 과거 자세의 광선 | `RigidTransform`(`transformPosition` · `makeRelative` · `compose`, `Math.h` 가 들어 pch 안), 광선은 `Ray::moveWithBody` | Core/Math/RigidTransform.h · Ray.h | `{ float3 _position; quaternion _rotation; }` 사본 · 손 변환 |
| 부른 쪽이 깬 전제(필수 값 없음 · 중복 등록): 모든 구성에서 멈춤. 열기 전에 부르면 결함인 `optional` 멤버는 `requireX()` 몸통을 `return _run.value( SW_FUNCTION_SIGNATURE );` 한 줄로 | `internal::LowLevelReportUtil::reportContractViolation`, `optional` 은 `expected::value`, 포인터는 `internal::LowLevelReportUtil::requireNonNull( p, SW_FUNCTION_SIGNATURE )`, 보고 종류 `ContractViolation` | Core/Base/Macros.h · expected.h | Release 에서 사라지는 `SW_ASSERT` 뒤 역참조, 손 검사 + 보고 사본, `tryCaptureAssert` · `reportFatal` 손 조합 |
| 열린 판이 있을 때만 읽는 감시 값 `find…`(값 없음이 정상) | getter 하나는 `_run.transform( &Run::getX )`, 식은 짧은 람다(CppStyle 람다 제한의 예외), 같은 컴포넌트의 getter 는 `_run.transformWith( *this, &Comp::getX )` | Core/Base/expected.h | `has_value() ? optional<T>( getX() ) : nullopt`, getter 식 다시 적기 |
| `optional` · `expected` 값을 함수에 잇기 · 값의 주소를 포인터로 | `x.and_then( 함수 이름 )`(식 · 인자 둘 이상 · 멤버는 삼항 그대로), `x.findValue()` | Core/Base/expected.h | `has_value() ? f( *x ) : nullopt`, `has_value() ? &*x : nullptr` |
| 같은 경고 한 번만 | `LogOnce`(`SW_LOG_ERROR_ONCE_ID` · `SW_LOG_WARNING_ONCE_ID`) | Core/Log/LogOnce.h | 손 `static bool` |
| 컴파일 타임 형식 키(서비스 칸 조회 · 형식 지운 값 확인 · 처리기 열쇠) | `Hash::computeTypeKey<T>()`(`T` 와 `const T` 는 다른 키, 같은 빌드 안에서만 같다) | Core/Hash/Hash.h | `SW_FUNCTION_SIGNATURE` · `__FUNCSIG__` 해시, 함수 정적 주소(DLL 마다 다르다), 정적 캐시 |
| 빌드 타깃(Game · Client · Server: 읽지 않는 에셋 묶음 · 팩 쿠킹 · 패키징 `--target`) | `BuildTarget`(X-macro `SW_BUILD_TARGET_TABLE`), 철자는 `BuildTargetInfo::getName`, 모듈은 매니페스트 비트 `ModuleTarget`, `build::kTargetName` 은 CMake 경계 | Core/Base/BuildTarget.h | `"Server"` · `"Client"` 글자 상수 · 이름 견주기 |
| 열쇠 순 · 겹침 없는 목록 | `sw::map` · `sw::set`(정렬 벡터). 열쇠가 원소 안이면 비교자 `Ascending<&T::_열쇠>`. 겹침은 `insert().second` 가 거절, 글 열쇠는 `find( string_view )`(예 `PackChunkManifest::ChunkSet`) | Core/Container/map.h · set.h · Core/Algorithm/CompareUtil.h | 손 `lower_bound` 삽입 벡터, 손 비교자 구조체 |
| 쓰임마다 다른 정수 번호(섞으면 컴파일 오류) | `TypedID<TTag, TValue, kNoneValue>` | Core/Base/PassKey.h | 맨 `uint32` · `uint64` |
| 주인 형식만 만드는 열쇠 | `using CreateKey = OwnerKey<Mesh>;`(`create` 만 생성자를 부른다) | Core/Base/PassKey.h | 손 `class Key : public PassKey`(`friend class Owner` · `NOLINT`) |
| 여러 단계로 고치다 실패하면 되돌리는 "전부 아니면 없음" | `ScopedRollback<T>`, 끝나면 `commit()` | Core/Base/ScopedRollback.h | 실패 길마다 `값 = before;` |
| 범위 동안만 값 바꾸기 · 여는 문장의 짝을 범위 끝에 | `ScopedRollback guard{ 값, 새 값 };` · `ScopeExit`(취소 `release()`) | Core/Base/ScopedRollback.h | 소멸자만 있는 지역 구조체 |
| 번호로 칸을 고르는 컨테이너(고리 버퍼 · 슬롯 표)의 반복자 | `internal::IndexIterator<Owner, Value>`, 해시 표는 `DenseHashTable::Iterator<kConst>`. 주인은 private `getIteratorSlot` 에서 범위를 보고 자리는 `getIndex()` | Core/Container/IndexIterator.h · DenseHashTable.h | 손 반복자 const · 비 const 두 벌 |
| 선분 위 최근접 비율 · 점 | `VectorBase::getClosestRatioOnSegment` · `getClosestPointOnSegment` | Core/Math/VectorMath.h | 손 `dot / lengthSquared` |
| 마디가 링크를 품는 이중 연결 목록(등록 · 구독 사슬, 할당 없음) | `IntrusiveList<T>` + `IntrusiveListLink<T> _link{ this }`, 잠금은 주인. 옮기기 `replace`, 그 밖 `contains` · `forEach` · `findIf` | Core/Container/IntrusiveList.h | 손 앞 · 뒤 포인터, "올라 있나" 비트 |
| 2D 값을 Z 0 인 3D 로 | `float3::fromPlanar( xy )`(3D 값은 그대로). Z 가 0 이 아니면 `float3( xy, z )` | Core/Math/VectorMath.h | `float3( xy, 0.0f )` |
| 컨테이너의 조건 삭제 | `ContainerUtil::removeIf`(벡터는 `VectorUtil::removeIf`). 지우기 전에 값 옮김 · 구독 해제가 있는 반복은 그대로 | Core/Algorithm/ContainerUtil.h | 손 `it = c.erase( it )` |
| 방향 · 회전 · 월드 행렬에서 요 | `OrientationUtil::computeYaw` · `computeYawFromRotation` · `computeYawFromWorld` | Core/Math/OrientationUtil.h | 손 `atan2( x, z )` |
| 소문자 16 진 글 검사 | `CharUtil::isLowerHexText` | Core/Base/CharUtil.h | 손 글자 반복 |
| 비지 않고 상한 안이며 허용 글자만 든 글(id · 키 · 토큰) | `CharUtil::isBoundedText( 글, 상한, 판정 )` | Core/Base/CharUtil.h | 형식마다 검사 사본 |
| 최근 N 개만 두는 목록 | `VectorUtil::pushKeepingLast`, 자르기만은 `keepLast` | Core/Algorithm/VectorUtil.h | `erase( begin() )` 뒤 `push_back` |
| 가중치 목록에서 원소의 몫(확률 표시) | `DeterministicRandom32::computeWeightedChance`(합 `sumWeights`, 뽑기 `findWeightedIndex`, 음수는 0) | Core/Math/DeterministicRandom32.h | 손 합 · 몫 루프 |
| int64 더하기를 끝값에서 멈추기 | `MathUtil::addSaturated` | Core/Math/MathUtil.h | 손 넘침 판정 |
| 목표로 한 걸음 · 벡터 길이 제한 | 값 `MathUtil::moveToward`, 점 `VectorBase::moveToward`, 길이 `clampedToLength` | Core/Math/MathUtil.h · VectorMath.h | 손 거리 · 방향 셈 |
| 평면 방향의 오른쪽 수직(몸의 "옆") | `float2::perpendicularRight`((y, -x)) | Core/Math/VectorMath.h | 키트마다 `computeRight`, 손 `float2{ v._y, -v._x }` |
| 원판 안에서 넓이에 고르게 고른 점 | `DeterministicRandom32::nextInDisk( 반지름 )`(중심 기준 변위, 난수는 거리 → 각 차례) | Core/Math/DeterministicRandom32.h | 손 제곱근 · 각 셈, 난수 둘을 인자 자리에서 부르기(차례가 컴파일러마다 갈린다) |
| 두 편으로 싸우는 판의 팀 번호 | `kPlayerTeam`(0) · `kEnemyTeam`(1), 팀 없음 `kNoTeam`, 태도 `TeamAttitudeInfo::isHostileTeam` | Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h | 키트 클래스마다 같은 수의 팀 상수 |
| 값 목록(통화와 양의 줄들)을 한 번에 보고 치르기 | `Wallet::canAffordAll` · `trySpendAll<&줄::_통화, &줄::_양>( 목록 )`(모두 빼거나 하나도 빼지 않는다, 같은 통화의 줄은 합으로 본다) | Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h | 줄마다 `canAfford` 뒤 줄마다 `trySpend`(같은 통화가 두 줄이면 앞 줄만 빠진다) |
| 가방에 모두 들어갈 때만 넣기 | `Inventory::tryAddItem`(여러 조각은 `addStacks`). 자리 보기와 넣기 사이에 되돌릴 수 없는 일(값 치르기 · 꺼내기 · 상태 바꾸기)이 있을 때만 `hasRoomFor` 를 먼저 부른다 | Game/Framework/Runtime/Gameplay/Inventory/Inventory.h | `hasRoomFor` 뒤 `(void)addItem` 두 줄 |
| 재료 묶음을 모두 있을 때만 모두 빼기 | `ItemStackList::tryRemoveAll`(가방 `Inventory` 의 제작은 `Crafter::craft` + `ScopedRollback`) | Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h | 있나 보는 반복문 뒤 빼는 반복문 |
| id 마다 한 줄인 목록에서 줄을 찾고 없으면 더하기 | `VectorUtil::getOrCreateBy<&T::_id>`(수 하나짜리 줄은 `NamedCount::edit`, 덮어쓰기는 `upsertBy`) | Core/Algorithm/VectorUtil.h | `findBy` 뒤 `push_back` · `back()` |
| 최대 체력만 든 체력 설정 | `HealthRules::fromMaxHealth` | Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h | `HealthRules r; r._maxHealth = …;` 두 줄, 키트 안 `makeHealthRules` |
| 시간축 구간의 시작 · 끝 · 통째 끌기(편집 모델) | `CatalogDomainEditModel::dragSpan`(`EditorTimelineDragTarget` 을 그대로 받는다), 값 하나는 `clampDrag` | Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h | 모델마다 `Start` · `End` · `Span` 열거와 같은 switch |
| 카탈로그 편집 모델의 런타임 사본과 읽기 | `CatalogRuntimeEditModel<런타임 형식>`(사본 `_runtime`, `loadRuntime` 을 닫는다) | Editor/Panels/Asset/Catalog/Model/CatalogDomainEditModel.h | 모델마다 사본 멤버 · `loadRuntime` 선언 · 한 줄 정의 |
| 후보를 하나씩 받아 가장 가까운 하나 · 몇 개 | 하나 `NearestTracker<값, NearestTie>`, 몇 개 `NearestList<값, 상한>`(같은 키는 먼저 받은 쪽). `offer` · `getBest` | Core/Algorithm/NearestTracker.h | 손 `nearest` 변수, 모아 정렬 |
| 다시 쓰지 않는 id · 빈 번호를 다시 쓰는 색인 | `IDAllocator<TID, IDPolicy>`(`Monotonic` · `AtomicMonotonic` · `Reuse`) | Core/Container/IDAllocator.h | 손 `_nextID++`, 손 빈 번호 목록 |
| 낡은 핸들을 가리는 칸 표(번호 + 세대) | `SlotHandleTable<T, SlotTableSync>` + `SlotHandle`(종류별 핸들은 `fromSlot` · `getSlot`, 바깥 키로 고르면 `SlotKeyedBy`) | Core/Container/SlotHandleTable.h · SlotHandle.h | 손 세대 칸 · 빈 칸 목록 |
| 넣은 차례 링(최근 N 개 · 스레드 사이) / 틱 · 시퀀스로 칸을 찾는 링 | `RingBuffer<T, 용량, RingThreading>` / `KeyedRingBuffer`(감기는 키는 `NetSequence` 정책) | Core/Container/RingBuffer.h · KeyedRingBuffer.h | 손 머리 · 꼬리 번호, 칸의 키를 안 보는 `틱 % N` |
| 쓴 순서로 내보내는 캐시 | `LRUCache<Key, T>`(`find` · `touch` · `insertOrAssign`, 남길 양은 주인이 정한다) | Core/Container/LRUCache.h | 맵 + 손 순서 목록 |
| 위상 정렬 · 순환 찾기 | `DependencyGraph`(`addDependency` → `sortInDataOrder` · `sortByName` · `sortDepthFirst` · `findCycle`, 실패는 `DependencyOrder::_listCycle`), 손 탐색의 색은 `DepthFirstMark` | Core/Container/DependencyGraph.h | 형식마다 Kahn · 깊이 우선 정렬 |
| 서로소 집합 | `UnionFind`(`unite` · `findRoot`, 작은 번호가 루트라 결정적) | Core/Container/UnionFind.h | 손 부모 배열 |
| 넣은 차례 + 겹침 없음 | `UniqueList<T, TKey>`(`add` · `contains`) | Core/Container/UniqueList.h | 차례 `vector` + 검사 집합 두 칸 |
| 실행 중 크기가 정해지는 비트 집합 | `DynamicBitset` | Core/Container/DynamicBitset.h | 손 `uint64` 블록(`vector<bool>` 은 컴파일이 막는다) |
| 원소 주소가 안 바뀌는 청크 배열 | `PagedArray`(번호로 쓰면 `PagedArrayIndexed`, 끝에 붙이면 `PagedArraySequence`) | Core/Container/PagedArray.h | 손 청크 표 |
| 버퍼 안 연속 구간 내주기 · 기준값(펜스 · 프레임)에 닿으면 놓기 | `SpanAllocator`(`allocate` · `free` · `freeDeferred`), `RetireList<TItem>`(`push` · `takeReady`) | Core/Container/SpanAllocator.h · RetireList.h | 손 빈 구간 목록, `(프레임, 항목)` 목록 훑기 |
| 주소 재사용에 속지 않는 객체 정체성 | `IdentityToken`(`make`, 원본이 사는 동안만 쓰는 키는 `getKey`) | Core/Container/IdentityToken.h | 정적 원자 번호 발급기, 맨 포인터 키 |
| 대상이 먼저 사라질 수 있는 빌림 | `WeakRef<T>` + 대상의 `WeakRefSource`(`get` 이 널이면 사라졌다) | Core/Delegate/WeakRef.h | 맨 포인터 + "살아 있나" 깃발 |
| 비트플래그 열거 | `ENUM( Flags )` + `EnumUtil::hasFlag` · `hasAnyFlag` · `setFlag` · `clearFlag` | Core/Base/EnumUtil.h | 정수로 캐스트한 `&` · `\|`, 열거마다 연산자 |
| 비트 · 바이트 만들기, 실수 ↔ 비트 | `BitUtil`(`bit` · `packBytes` · `getByte` · `floatToBits`) | Core/Math/BitUtil.h | 손 시프트 · 마스크 |
| 각 칸의 단위 | `Radians`(`fromDegrees` · `fromRadians`, 꺼낼 때 `radians()` · `degrees()`, 데이터 · 인스펙터는 도) | Core/Math/Radians.h | `float32` 각을 읽은 뒤 `* kDegreeToRadian` |
| 색 값 · 8 비트 패킹 · 16 진 글 · sRGB | `Color`(`fromHex` · `toRGBA` · `toArgb` · `toLinear` · `toSRGB`) | Core/Math/Color.h | `float4` 색 칸 + 손 `uint32` 패킹 |
| GPU 형식과 같은 비트의 압축 값 | `half` · `unorm` · `snorm` · `OctahedralNormal` | Core/Math/PackedValues.h | 손 양자화 |
| 씨앗 · 좌표 섞기, 시드 고정 노이즈 | `RandomMix`(`mix64` · `mix32` · `hashCoord` · `deriveSeed` · `kGoldenRatio64`), `Noise`(`sampleValue` · `sampleFractal`) | Core/Hash/RandomMix.h · Core/Math/Noise.h | 섞기 상수 16 진 리터럴 사본, 키트마다 노이즈 |
| 미리 알 수 없어야 하는 난수(토큰 · 세션 id · 솔트) | `SecureRandom::fill` · `nextUint64`(되풀이할 수열은 `DeterministicRandom32`) | Core/Math/SecureRandom.h | `std::random_device` |
| 비밀 값 비교 · 짧은 입력의 키 있는 해시 | `SecureUtil::equalsConstantTime` · `sipHash24` | Core/Hash/SecureUtil.h | 토큰 · 다이제스트를 `==` · `memcmp` 로 |
| 쓰임마다 다른 128 비트 id 와 글 표기 | `ID128<TTag>`(`create` · `tryParse` · `writeText`, 예 `LogTraceID` · `NetIdempotencyKey`) | Core/Hash/ID128.h | 앞 · 뒤 64 비트 구조체 사본, 하이픈 · 대문자 표기 |
| 표본 백분위(p50 · p99) | `SampleStats::findNearestRankPercentile` · `getNearestRank` | Core/Algorithm/SampleStats.h | 손 `size * 0.99` 번호(빈 표본 · 올림이 갈린다) |
| 2D 셀 격자의 번호 · 이웃 · 너비 우선 표시 | `GridTopology`(`toIndex` · `findIndex` · `getNeighbor` · `forEachCellInRect`) · `GridSearchScratch` | Core/Spatial/GridTopology.h | 손 `y * width + x` · 경계 검사 |
| 엔진 층 밑의 공간 색인 · 절두체 판정 | `SpatialHashGrid2D`(`queryAABB` · `queryCircle` · `queryRay`) · `BVHTree3D` · `Frustum` | Core/Spatial · Core/Math/Frustum.h | 키트마다 셀 맵 |
| 오차 안 위치 합치기 · 다각형 삼각 분할 | `PositionWelder::weld`(결정적), `PolygonTriangulationUtil::triangulate` | Core/Spatial/PositionWelder.h · PolygonTriangulationUtil.h | 정렬 뒤 손 합치기, 손 귀 자르기 |

## 시간

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 지역 시각을 글로(파일 이름 · 로그 · 보고) | `LocalCalendarTime::writeFileNameText` · `writeDisplayText` | Core/Time/WallClock.h | 손 서식, 0 을 안 채우는 서식(글자 차례가 시간 차례와 어긋난다) |
| 게임 시간 쿨다운 · 지속 · 반복 간격 · 진행률 | `Countdown`(= `CountdownT<GameClockTag>`), 진행률 `getProgress( 전체 길이 )` | Core/Time/Countdown.h | `x -= dt` 손 루프, 전체 길이를 상태에 다시 적기, `getRemaining() / total` |
| 조건이 맞는 동안 간격마다 한 번(자동 발사 · 회복) | `Countdown::updateRepeat`(늦은 만큼 다음 간격에 잇는다). 간격을 끝난 뒤 뽑거나 성공 때만 다시 걸면 `update` · `restart` | Core/Time/Countdown.h | `update` → `isFinished` → `start`(늦음을 버려 빈도가 프레임률에 매인다) |
| 고정 스텝 시뮬레이션 돌기 | `for ( const StepSeconds stepTime : _timer.consume( frameTime ) )`(`FixedStepRange`), 수만 쓰면 `getCount()` | Core/Time/FixedStepTimer.h | 스텝 수를 받는 번호 `for` |
| 판 경과 · "N 걸음 전" · 마지막으로 받은 걸음 | `StepCount<TTag>`(`getElapsed` · `getElapsedSince`), "아직 없음" 은 `optional<StepCount<TTag>>` | Core/Time/StepCount.h | `float32 _time += dt`, `-1e9` 마법값, `rebase` |
| 실제 시간 간격(입력 · UI) | `RealCountdown`(= `CountdownT<RealClockTag>`) | Core/Time/Countdown.h | `Countdown` 에 실제 시간 |
| 프레임 훅이 받는 이번 프레임 시간 | `EngineFrameContext::_deltaTime`(`GameSeconds`) · `_unscaledDeltaTime`(`RealSeconds`) | Engine/Base/Frame/EngineFrameHooks.h | 맨 `float32`, 훅에서 `GameTimeScaleSubsystem` 다시 읽기 |
| "이번 프레임에 N 까지" 나눠 하는 일의 예산(결정적 실행이면 무제한) | `FrameTimeBudget`(`fromDuration` · `fromMicroseconds`), 개수는 `FrameCountLimit::fromCount`. 나눌 수 없는 일(목록 다시 짓기 · 다시 모으기)을 창마다 예산까지만 하려면 `WindowedTimeBudget::refill`(창의 첫 일은 늘 한다), 에디터의 한 박자 늦어도 되는 갱신은 그 창 · 예산을 전역 변수로 묶은 `EditorRefreshBudget` | Engine/Base/Frame/FrameTimeBudget.h · Editor/Base/EditorRefreshBudget.h | 결정적 실행 깃발을 직접 읽어 예산 끄기, `(창 시작, 예산)` 손 묶음, "N 프레임마다" 손 카운터 |
| 열쇠마다 벽시계 기한(거래 · 재접속 · 티켓 · 재시도)을 들고 된 것만 처리 | `DeadlineQueue<TKey>`(`set` · `setDeadline` · `takeDue`). 결과가 다른 기한은 큐를 나눈다. 기한을 저장소가 판정하는 줄은 `setDeadline` 으로 적는다(`set` 은 시계가 되돌아가면 다시 센다). 예 `MatchQueueLogic` | Core/Container/DeadlineQueue.h | 맵을 틱마다 훑기, `_nextDeadline` 칸 · 손 `deque`, 되돌아간 시계 손 판정. `UnixMilliseconds` 맵. 기한이 저장소에 있는 줄은 일찍 꺼내도 처리되지 않으므로 `setDeadline` 으로 적어 당기지 않는다 |
| 읽을 시계를 받아 든다(테스트 `ManualClock`, 운영 단조 시계) | `ClockReference`(`ClockReference::realTime()`), 시한 `Deadline::after` | Core/Time/IClock.h | 운영 시계 정적 접근자, `const IClock*` + nullptr 갈래 |
| 초당 분수 비율 → 정수 발생, 단위 길이로 센 걸음 | `RateAccumulator`(`add` · `takeWhole`) | Core/Time/Countdown.h | 손 누적기, `while ( x >= 단위 )` |
| 경과 시간 재기 · 단조 시각 | `Stopwatch`(`getElapsed` · `lap` · `restart`) · `MonotonicClock::now`(게임 코드는 주입받은 `IClock`). 끝에 로그 한 줄은 `ScopedTimer`, 한 번 도는 단계표는 `PhaseTimings` · `ScopedPhaseTiming` | Core/Time/MonotonicClock.h · Core/Diagnostics/ScopedTimer.h · PhaseTimings.h | `std::chrono::steady_clock::now()`, 손 시작 시각 빼기 |
| 재시도 · 재접속 간격 | `ExponentialBackoff`(`takeDelay`, 성공하면 `reset`. 지터 포함) | Core/Time/ExponentialBackoff.h | 손 두 배 늘리기(지터가 없어 한꺼번에 몰린다) |
| 날짜 ↔ 유닉스 일 수 | `CalendarDate::toUnixDays` · `fromUnixDays` | Core/Time/CalendarDate.h | 손 윤년 셈 |
| 재생 커서가 이번 갱신에 문턱을 지났나 | `PlaybackSegment<T>::hasCrossed` | Core/Time/PlaybackSegment.h | 손 범위 비교(역재생 · 끝점 열림이 갈린다) |
| 겹쳐 도는 일이 진행 중이던 벽시계 시간 | `BusyTimeAccumulator` · `ScopedBusyTime` | Core/Time/BusyTimeAccumulator.h | 일마다 잰 시간의 합(병렬이면 부푼다) |

## 글

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 길이를 아는 글(인자가 수 · 열거 · 글자 상수뿐, 한도가 정해진 상수 글) | `formatstring( fixed, … )`(자유 함수. 서식 함수는 `fixed_string` 멤버가 아니다, 사용자 결정 2026-12-05 · 12-22. 용량을 넘으면 멈춤), 서식 없으면 대입 · 이어 붙이기. 인자 판정은 `FormatString::isKnownLengthArgument` | Core/String/fixed_string.h | `formatInto( x.data(), x.capacity() + 1, … )`, 래퍼, 길이를 아는데 `StringBuilder` |
| 길이를 모르는 표시 · 로그 · 보고 글을 고정 버퍼에(힙 불가 · 로그 백엔드) | `formatTruncated`, 서식 없으면 `assignTruncated` · `appendTruncated`(`kEllipsis` 로 자른다). 잘림 표시는 `FormatString::kEllipsis` | Core/String/fixed_string.h · FormatString.h | 넘치면 멈추는 `formatstring` · 대입에 데이터 글, 잘리는 함수를 경로 · 키 · 와이어 글에 |
| 길이를 모르는데 잘리면 안 되는 글(키 · 경로 · 와이어)을 고정 버퍼에 | `formatInto`(`[[nodiscard]] FormatResult`, fixed 는 넘치면 빈 글, 맨 버퍼는 앞부분이 남는다), 서식 없으면 `try_assign` · `try_append`. 넘치면 실패로 다룬다 | Core/String/fixed_string.h · FormatString.h | 결과 버리기, `strlen` 재기, 잘린 앞부분을 키로 |
| 오류(`Error`)를 글로 쓰기 · 감싸기 | `%#` 에 `Error` 그대로, 글은 `toString( const Error& )`, 감싸기 `Error( kind, "문장", 안쪽 )`, 맥락 `prependDetail` | Core/String/FormatString.h · Core/Base/expected.h | `message()` · `detail()` 펼치기(린트 `_errorText`), `describe…` 도우미, `message()` 만 넘겨 대상 버리기 |
| UTF-8 글자 경계에서 자르기 | `StringUtil::floorToUTF8Boundary` | Core/String/StringUtil.h | 손 10xxxxxx 루프 |
| 길이를 모르는 글 · 정체성 글(키 · 이름 · 경로 API 의 인자 · 결과) | `StringBuilder` · `string`, `string` 뒤에 서식은 `StringBuilder<>::appendFormatTo` | Core/String/StringBuilder.h | 고정 버퍼 이어 붙이기, `fixed_string` 키 API, `text += builder.view()` |
| 글 나누기 · 잇기 | `StringUtil`(`forEachToken` · `forEachLine`, 목록이 필요할 때만 `split`, `trySplitOnce` · `trySplitKeyValue` · `join` · `appendJoined`), 경로는 `PathRules::forEachComponent` · `forEachAncestorFolder`. 몸통 `takeToken` | Core/String/StringUtil.h · Core/Path/PathRules.h | 손 파서 · `find` 루프 |
| 프레임마다 같은 입력으로 현지화 글 포맷(`SW_LOCKEYFORMAT`) · 글 판 | `LocalizedFormatCache<Key>`, 판은 `EditorDataLocalization::getRevision` 하나(엔진 `LocalizationSubsystem::getTextRevision` 을 읽는다) | Editor/Base/Localization/EditorDataLocalization.h | 프레임마다 `SW_LOCKEYFORMAT`, 에디터 전용 함수를 Engine 에 |
| 글자 종류(영문자 · 숫자 · 문장 부호) | `CharUtil`(`isAlphaNumeric` · `isAnyOf`) | Core/Base/CharUtil.h | `'a' <= ch && ch <= 'z'` |
| 코드 상수 이름 키(블랙보드 키 · 애니메이션 파라미터) | `HashedNameLiteral` 을 상속하고 생성자를 `using`, 해시 형식은 `NameHash` | Core/String/Name/hashed_string.h | `_pName` · `_hash` 칸 사본, 별도 해시 별칭 |
| 손 파서의 글자 커서와 오류의 줄 · 열 | `TextCursor`(`peek` · `consume` · `skipSpace` · `readIdentifier` · `readNumber` · `makeError`) | Core/String/TextCursor.h | 파서마다 위치 칸 · 줄 세기 |
| BBCode 꼴 태그(`[b]` · `[color=…]`) 읽기 | `MarkupToken::read` · `collectTagSequence` | Core/String/MarkupToken.h | 손 `[` 찾기 |
| 이름 → 값 상수 표 | `NamedValue` 표 + `NamedValue::find`(열거자마다 한 줄이면 `EnumArray::makeKeyed`) | Core/String/NamedValue.h | 이름 비교 `if` 사슬, 대소문자 무시 비교 |
| 해시가 열쇠인 표의 이름 충돌 검사 | `NameHashIndex`(`assign` · `find`) | Core/String/Name/NameHashIndex.h | 해시만 견주는 맵 |
| 16 진 · Base64 · URL 퍼센트 글 | `HexUtil`(`encodeBytes` · `decodeBytes` · `encodeUint64`) · `Base64Util`(`Base64Alphabet`) · `PercentUtil`(`encode` · `decode`) | Core/Encoding | `"0123456789abcdef"` 표 · 손 니블, 손 알파벳 표 |
| 개발 명령이 로그 한 줄로 내는 답의 길이 상한 · `key=value` 칸 | `DebugReplyLine`(`makeCapped` · `makeFixed` · `appendKeyValues` · `tryParseKeyValues`) | Core/Log/DebugReplyLine.h | 보고마다 상한 상수 |

## 경로 · 파일 · 프로세스

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 절대 경로 글인가(드라이브 · UNC · `/`) | `AbsolutePath::isStrictAbsolute`, 드라이브는 `PathRules::hasDrivePrefix` | Core/Path/AbsolutePath.h · PathRules.h | `folder[1] == ':'` |
| 같은 파일 · 폴더인가(디스크) · 같은 에셋인가(id) | 형식 짝 `DiskPath::isSamePath`(Windows 만 대소문자 접음), 글 `PathUtil::isSameDiskPath`(반복문은 `makeComparableDiskPath` 로 한 번 접기), id `PathUtil::isSameAssetID`(OS 무관 접기) | Core/Path/AbsolutePath.h · Core/File/PathUtil.h | `.str()` 글 비교, id 를 디스크 규칙으로(Linux 만 갈린다), `operator==`(정렬용 바이트 비교) |
| 데이터 경로 | `DataPath` | Engine/Data/Serialization/Reference/DataPath.h | 경로 `string` |
| `CloseHandle` 로 닫는 Windows 핸들(스레드별은 `thread_local`) | `ScopedWindowsHandle` | Core/Base/Windows/ScopedWindowsHandle.h | 지역 RAII 형식 |
| 파이프에 쓰는 동안 SIGPIPE 막기(POSIX) | `ScopedPipeSignalBlock`(EPIPE 뒤 `consumeBrokenPipeSignal`), 소켓은 `MSG_NOSIGNAL` | Core/Process/Posix/ScopedPipeSignalBlock.h | 전역 `signal( SIGPIPE, SIG_IGN )`(자식에 상속), 손 `pthread_sigmask` · `sigtimedwait` |
| UDP 포트 하나를 소켓 여럿에 나눌 수 있나 | `PlatformSocketUtil::kbCanShareUDPPort`(플랫폼 판정 `SW_PLATFORM_LINUX` 를 파일마다 쓰지 않는다) | Foundation/Network/Transport/PlatformSocketUtil.h | 파일마다 플랫폼 상수 |
| 읽기 결과(없음 · 읽기 실패 · 읽음) | `ReadResult`, 선택 글 파일은 `readOptionalTextFile` | Core/Base/ReadResult.h · Core/File/FileUtil.h | 읽기 실패를 "없음" 으로 접기 |
| 오래 쥐는 큰 읽기 전용 파일(시스템 글꼴) | `MappedFile`(OS 파일 캐시를 비춘다, 힙에 잡히지 않는다). 프로그램이 다시 쓰는 파일에는 쓰지 않는다 | Core/File/MappedFile.h | 파일 전체를 `vector<uint8>` 로 읽어 실행 내내 쥐기 |
| 리눅스 의사 파일(`/proc` · `/sys`) 읽기 | `Process::readKernelFile` | Core/Process/Process.h | `FileUtil` 의 크기 재는 읽기(빈 글 · 짧은 읽기), 손 `read` 한 번 |
| 컨테이너 · 프로세스 자원 한도(cgroup · Job Object) | 입구 `Process::readMemoryLimit` · `Process::getUsableProcessorCount`, 플랫폼별 `ControlGroup` · `JobObjectLimit`(`readMemoryLimit` · `readProcessorLimit`, 판정 `findMemoryLimit` · `findProcessorLimit`) | Core/Process/Process.h · Core/Process/ControlGroup.h · Core/Process/JobObjectLimit.h | 층마다 한도 파서, `hardware_concurrency` 를 바로 워커 수로, 빈 구현, 층마다 `QueryInformationJobObject` |
| 폴더 안 실제 경로(읽어 올리기 가두기) | `FileUtil::isPathUnderFolder`(링크까지 푼다), 글 판정만은 `PathUtil::isPathUnderRoot` | Core/File/FileUtil.h · PathUtil.h | `makeRelativePath` + `..` 검사 |
| 파일 · 폴더 여럿 지우기(개수가 늘 수 있는 곳) | `engine::PathRemovalUtil::removePaths`(병렬, 없는 경로는 지운 것). 파일 하나 · 앞 단계에 매인 단계는 그대로. `Core/File` 은 `engine::` 을 못 쓴다(종류 `PathRemovalKind`, 안에서 `parallelFor`) | Engine/Base/PathRemovalKind.h | `for` 안의 `removeFile` · `removeFolder`(직렬 대기) |
| 쓰기 · 지우기 · 옮기기 가두기(판정 뒤 링크 교체 막기) | `FileWriteTarget`(부모 폴더 핸들을 쥔다. `isUnder` · `canReach`, 반복은 `ResolvedFolder::resolve`, 바꾸기와 `FileWritePolicy::registerWriteFilter` 도 이 값). 바꾸기는 `FileUtil::removeFile` · `removeFolder` 나 `PlatformFileSystem::*Child*` 에 넘긴다. 부모는 `open` 이 쥔다 | Core/File/FileWriteTarget.h | `isPathUnderFolder` 판정 뒤 같은 경로 글로 쓰기 · 지우기(그 틈에 링크를 바꾸면 밖을 바꾼다) |
| 원자적 쓰기 임시 · 끊긴 잔재 · 복구 기록(저널 · 자동 저장)의 주인 판정 | `FileSession`(세션 폴더 + OS 배타 잠금, `beginTemp` · `endTemp`, `recoverAbandoned`) | Core/File/FileSession.h | 손 `.tmp`, 이름 패턴으로 골라 지우기, pid 로 주인 판정, 잠금 없이 넘겨받기 |
| 비교용으로 접은 경로 글(에셋 id 키 · 디스크) | `PathKey` · `ComparableDiskPath`(= `FoldedPath<TFold>`. `PathUtil` 만 만들고 꺼낼 때 `str()` · `view()`) | Core/Path/PathKey.h | 소문자로 바꾼 `string` 키(디스크 판정에 섞인다) |
| 사용자 데이터 · 설정 폴더 | `UserDataPath::getDataFolder` · `getConfigFolder`, 로컬 저장 자리는 `LocalStoreLocation` | Core/File/UserDataPath.h | `LOCALAPPDATA` · `HOME` 직접 읽기, 작업 폴더로 대신 |
| 파일 안 바이트 구간(전체 포함) | `ByteRange`(`whole`) | Core/File/ByteRange.h | 오프셋 · 크기 인자 쌍 |
| 프로세스 밖에서 온 정상 종료 요청(신호 · 콘솔 · 서비스) | `ShutdownSignal`(`install` · `isRequested`) | Foundation/Process/ShutdownSignal.h | 손 신호 처리기 |

## 직렬화 · XML · 비밀

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 비밀 값(비밀번호 · 토큰 · 키) | 글 `SecretText`, 바이트 `SecretBytes`, 쓰개 `BitWriter::makeSecret()` · `Archive::makeSecret()`, 전역 `GlobalSecret::reveal()`, 칸 판정 `SecretTypeUtil::hasSecret` | Engine/Data/Serialization/Serializer/SecretText.h · Core/GlobalVariable/GlobalVariableManager.h | 평문 `string` · `vector<uint8>`, 사본 getter, 손 지우기 |
| 비밀 바이트(`SecretText` 를 모르는 Core · Foundation) | `SecretBuffer`(예 `TLSContextDesc`) | Core/Container/SecretBuffer.h | `string` 에 키를 들고 손 지우기 |
| 바깥 바이트의 개수 · 바이트 · 깊이 상한, 길이 접두 좁히기 | `ReadLimits` · `WriteLimits`(`narrowLength`) | Core/Serialization/ReadLimits.h | 손 개수 검사, `static_cast<uint32>( size )` |
| 압축 방식 ↔ 디스크 · 와이어 바이트 | `CompressionCodecKindInfo::toByte` · `tryFromByte`(열거 `CompressionCodecKind`) | Foundation/Compression/CompressionCodecKind.h | 읽은 바이트를 열거로 바로 `static_cast` |
| 팩 암호화 방식 ↔ 헤더 바이트 | `PackEncryptionKindInfo::toByte` · `tryFromByte`(열거 `PackEncryptionKind`) | Engine/Data/Content/Pack/PackHeader.h | 바이트를 열거로 바로 `static_cast` |
| 칸 사이 불변식(정렬 · 유일)이 있는 구조체를 읽은 뒤 세우기 | `SW_SERIALIZE_POST_READ( 형식, id, 함수 )`(예 TagContainer.cpp). 부르는 곳은 `ObjectReadSession::finish` · `applyPostReadHandler` | Engine/Data/Serialization/Serializer/SerializePostReadEntry.h · ObjectReadSession.h | 가진 쪽마다 `onPostLoad` 에서 `normalize` |
| XML 파일의 문서 · 루트 읽기와 실패 알림 | `XMLReadUtil::loadAssetDocument` · `loadDetachedDocument` + 루트 읽기 람다, 쓰던 값을 두려면 `StagedRead::into`. 문서를 이미 든 자리만 `loadRootOrWarn` · `parseRootOrWarn`. 루트만 보면 `( owner, &T::readRoot )` 판(`report` 는 입구가 한 번) | Engine/Data/Serialization/XML/XMLReadUtil.h | 손 `readTextAsset` → `parseAssetText` 와 실패 로그, 손 `ValidationContext`, `XMLRootStatus` 를 읽기 함수에 넘기기, `getRoot` 손 읽기 |
| 상태 바이트 쓰기 · 읽기(한 함수가 두 방향) | `StateIO`(`value` · `list` · `section`, 제 끝을 아는 바깥 스트림은 마지막 칸 `remainingBytes`). 바깥 스트림 예 Jolt `StateRecorder` | Engine/Data/Serialization/Serializer/StateIO.h | 쓰기 · 읽기 함수 둘, `ByteOrderCodec` · `ByteReader` 손 맞추기(린트 `statePair`), 바깥 스트림 손 자르기 |
| 글 하나로 읽고 쓰는 값 형식(에셋 참조 · 데이터 경로 · 카탈로그 키)의 글 처리기 · 상태 코덱 | 형식에 `kTypeName` · `toText` · `assign`, `SerializeContext::registerTextValue<T>()`, `io.textValue( *this )`. 대입을 막는 형식은 두 함수를 private 에 두고 `SerializeContext` · `StateIO` 를 friend 로. 상태 코덱은 `serializeState( TStateIO& )` 한 줄, 글 읽기는 `assign( string_view )` | Engine/Data/Serialization/Serializer/SerializeContext.h · StateIO.h | `registerTextHandler` 람다 둘, `toText` → `assign` 다시 적기, `registerSerializeHandler` |
| 리플렉트 형식의 가상 `getTypeInfo` | `REFLECT_BODY( Override )`(`StaticType()` 을 돌려준다) | Foundation/Reflection/ReflectionMacros.h | 손 `getTypeInfo` 정의 |
| 코드가 가리키는 속성 이름(`onPropertyChanged` · 바인딩 · 편집 경로) | `SW_PROPERTY_NAME( 형식, 멤버 )` · `SW_PROPERTY_NAME_TEXT`, 데이터 이름만 `PropertyName::fromData`, 반사 칸에서는 `PropertyInfo::getPropertyName` | Foundation/Reflection/ReflectionMacros.h | `hashed_string( "_member" )`, 숨길 이름 목록(대신 칸에 `PROPERTY( InspectorExtension )` · `HideInInspector`) |
| 이름을 데이터가 정하는 이름 · 글 쌍 | `PROPERTY( ExtraAttributes ) vector<NamedText>` → `XMLFields::readNamedValues<TDef>`. 값이 글이 아니면 제 구조체 | Engine/Data/Serialization/XML/NamedText.h | `{ _name; _value; }` 구조체 사본, 원문 값은 `RawJSON` |
| XML 원문에서 태그를 닫는 `>` 찾기 | `XMLDocument::findTagEnd`(따옴표 안 `>` 건너뜀) | Engine/Data/Serialization/XML/XMLDocument.h | 손 따옴표 루프 |
| XML 원문에서 선언 · 주석 · `<!…>` 건너뛰기 | `XMLDocument::findMarkupEnd`(파이썬 `asset_reference_scan._find_markup_end`) | Engine/Data/Serialization/XML/XMLDocument.h | 첫 `>` 까지 건너뛰기 |
| XML 자식 돌기(이름 거르기 포함) | `XMLNode::children( 이름 )` → `XMLChildRange` | Engine/Data/Serialization/XML/XMLDocument.h | `findChild` · `findNextSibling` 루프 |
| 프로퍼티 컨테이너 단계(바깥 → 안) 돌기 | `prop._container.getLevels()` → `NestedContainerLevelRange` | Foundation/Reflection/PropertyInfo.h | `_pElementNested` 손 루프 |
| 가변 길이 정수(LEB128) · ZigZag | `VarIntUtil`(`encodeVarUint64` · `decodeVarUint64` · `encodeZigZag`) | Core/Serialization/VarIntUtil.h | 손 7 비트 루프 |
| JSON 을 앞에서부터 쓰기(트리 없음) | `JSONWriter`(`beginObject` · `key` · `valueString` · `finish`). 고쳐 가며 만들면 `JSONDocument` | Core/Serialization/JSONWriter.h | 서식으로 JSON 글 잇기 · 손 이스케이프 |
| 프레임을 넘겨 드는 프로퍼티 참조 | `PropertyHandle`(`of` · `find`) | Foundation/Reflection/PropertyHandle.h | `const PropertyInfo*` 멤버(다시 등록되면 낡는다) |
| 리플렉션이 만든 형식 지운 인스턴스의 소유 | `ReflectedInstance::create` | Foundation/Reflection/ReflectedInstance.h | 손 생성 · `_destroyInstance` 호출 |
| 검증 문제 모으기 · 알리기 | `ValidationContext`(`addError` · `addWarning` · `report` · `toExpected`) | Foundation/Reflection/ReflectionValidation.h | 읽기 안의 로그, 오류 글 목록 |
| 리플렉트 형식의 칸을 안쪽까지 돌기 | `ReflectPropertyVisitor::visitProperties`(거르기 `PropertyRoleMask`) | Foundation/Reflection/ReflectPropertyVisitor.h | `_listProperty` 손 재귀 |

## 에셋 · 콘텐츠

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 팩 데이터(카탈로그 · 게임 설정 · 미니게임 · 다른 팩 의존) 찾기와 종류 판정 | 팩 매니페스트 `<팩>.pack.xml` 의 `<Data>` · `<Depends>`. 팩 목록 `ContentPackList`(파이썬 `pack_files.read_pack_list`), 찾기 `ContentPackManifest::resolveType`(미니게임 정의는 `resolveTypeInEveryPack`), 팩 루트 `collectPackRoots`, 자동화 전용 팩은 머리 `automationOnly`, 게임 쪽 `GamePackDataUtil` · `GamePack::makeRequiredDataPath`, 종류 정의 `AssetTypeDesc::makePackData`, 판정 `IAssetTypeSource`. 팩 루트는 `ContentPackManifest::collectContentPackRoots` · `collectGameOwnedPackRoots`, 쿠커는 `ContentPackList::loadWith` · `findKind` + `makeEntryID`. 게임 쪽 `tryMakeKindPath` · `tryMakeOwnedKindPath` · `tryMakeSiblingKindPath`. 종류는 `withPackDeclaration`(접미사 `.<kind>.xml` 로도 가르는 카탈로그는 `SW_PACK_CATALOG_KIND( kind )` 한 줄), 판정은 `AssetTypeRegistry::collectPathMatches` · `isDeclaredAs`. 미니게임이 읽는 종류는 기능의 `registerCatalog` 한 곳 | Engine/Data/Serialization/Pack/ContentPackManifest.h · Engine/Data/Content/IAssetTypeSource.h · Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h | 팩 루트에 접미를 붙여 경로 짓기, `AssetPathRule` 로 카탈로그 종류 적기, 폴더 훑어 모으기, 선언 없으면 경로로 대신, 게임 팩 하나만 읽기, 폴더 · 팩 이름으로 가르기, `getPacks()` 를 돌며 루트 손 모으기, 종류 이름과 접미사 글을 따로 적기, 미니게임 정의에 읽을 종류 목록을 되적기 |
| 콘텐츠 종류(배포 · 원본 · 개발) · 도메인 · 디스크 자리, 임포트 산출물인가 | 표는 `Config/Build/ContentFolders.json` 하나(생성 `ContentRoots.gen.h` · `ContentLayout`). `AssetPaths::findRootKind` · `joinContentPath`, `AssetIdentityRules::isImportOutput` · `makeOutputID` · `makeImportDigestID`, 검사 `py -3 -m Scripts import-outputs`. `ContentRootKind` · `findContentRoot` · `hasOwnIdentity` · `collectImportedSources`(파이썬 `common.content_layout`, `make_output_id` · `iterate_imported_sources`), CMake `sw_list_content_folders` | Engine/Data/Content/AssetPaths.h · Engine/Data/Serialization/Reference/AssetDatabase.h | 폴더 이름 · glob 으로 산출물 가르기, 산출물 전용 뿌리, `resource` · `raw` 글자로 경로 잇기, 원본 폴더에 장부 |
| 디스크 경로 → 에셋 id, 도메인 훑기 | `AssetPaths::toContentAssetID` · `collectContentFiles` · `collectContentDomains`, 에디터 `EditorContentScan::collectTreeFiles`, 우선순위 `AssetSearchOrder` | Engine/Data/Content/AssetPaths.h · Engine/Data/Content/AssetSearchOrder.h | 콘텐츠 루트 상대 경로로 id 짓기(산출물 id 가 틀린다), 콘텐츠 루트만 훑기(`tryMakePathUnderRoot`) |
| 에셋 정체성 한 줄(GUID + 전체 id) | `AssetIndexEntry`. 팩 안 경로는 `AssetPackIndexEntry`(`AssetGUID`) | Engine/Data/Content/AssetIndex.h | `{ _guid; _assetID; }` 지역 구조체 |
| 글로 받은 참조(`guid:` · 경로)를 경로로 풀기(`AssetRef<T>` · `DataPath` 밖) | `AssetIndex::readReferenceText` · `expandReferenceTexts` · `AssetRefBase::readTarget`, 전역 변수 `GlobalAssetPath`(`getPath` · `readPath`), 개발 명령 `readAssetArgument` · `readSourceFileArgument`, 기믹 `GimmickParamKind::Asset`. `DevCommandRegistrySubsystem` · `EditorAssetFileCommands`, 기믹 `Gimmick::getParamAsset`, 글 속 참조는 시나리오 `ExpectLog` · `EditorText` | Engine/Data/Content/AssetIndex.h · GlobalAssetPath.h · Dev/Engine/System/Console/DevCommandRegistrySubsystem.h | 에셋 전역 변수를 `GlobalString` 으로, 인자를 `AssetID{ … }` 로 바로(`guid:` 를 못 받는다), 손 `parseReferenceText` → `resolve`, 32 자만 자르기(`takeReferenceToken`) |
| 실행 · 도구가 붙이는 id 도메인 이름(작업 사본 · 녹화 · 자동 저장 · 픽스처) | `AssetDomainRole` · `AssetPaths::getDomainName`(파이썬 `load_domain_roles`), 이름은 `_domainRoles`(`common.content_layout`) | Engine/Data/Content/AssetPaths.h | `"scratch/…"` 리터럴 |
| 쿠킹 작업의 쿠커 · 코드 지문 | `CookerID` · `CookCodeDigest`, 작업은 `CookJobDesc::make` · `makeShader` | Engine/Data/Content/CookCodeDigest.h · Engine/Data/Content/CookJob.h | 쿠커 이름 글 상수, `CookJobDesc` 손 채우기 |
| 쿠킹 축 태그(`platform.*` · `target.*`)가 작업 키에 드는 조건 | `CookCache::cookFile` 의 끝 인자 `CookTagUse`. 기본 `Always`(오브젝트를 짓는 쿠커 · 팩), 입력 글을 옮기기만 하는 쿠커(번역 표)만 `InputCondition` | Dev/Tools/Cook/CookCache.h | 쿠커마다 대상별 재사용 판정, 덮어쓰기 층 · 큰 바이너리를 읽는 쿠커에 `InputCondition` |
| 다시 읽힌 카탈로그를 따라가는 상태(항목 포인터를 쥔 일지 · 가방) | `SharedAssetBinding<T>`(`bind` · `findBound` · `isStale` · `relink`) | Engine/Data/Asset/Cache/SharedAssetRef.h | `SharedAssetRef<T>` + `_pBound` 두 칸과 손 비교 |
| 없을 수 있는 에셋 매니저(바인딩 전 · 종료 뒤)의 캐시 | `AssetManager::findAssetCache<TCache>( 부르는 층의 findSubsystem )` | Engine/Data/Asset/AssetManager.h | 손 널 삼항, `isEveryEngineSubsystemBound`, 파일마다 `findTextureCache()`, `getAssetCache<T>()` 손 삼항 |

## 등록 · 구독 · 동시성

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 이름으로 찾는 등록 표 | `NamedEntryRegistry` | Core/Registry/NamedEntryRegistry.h | 손 `map<string, …>` |
| 본 목록 + 거절 목록(막은 쪽이 내려가면 다시 올림) | `LockedRegistrationListWithRejected`, 올리기는 `subscribe` 하나(정의 `SW_DEFINE_LOCKED_REGISTRATION_LIST_WITH_REJECTED`) | Core/Registry/RegistrationList.h | 두 함수 정적 목록(소멸 차례를 맞춰야 한다) |
| 기능의 정적 등록 줄 | `SW_DEFINE_STATIC_AUTO_REGISTER` · `SW_STATIC_REGISTRATION` | Core/Registry/StaticAutoRegister.h | 손 항목 · 등록자 짝, `source_location` 빠뜨리기, 올리기 · 내리기 함수 쌍을 넘기기(컴파일되지 않는다) |
| 등록 한 번의 결과(정적 · 실행 중 · 모듈 줄) | `[[nodiscard]] Subscription`(거절이면 빈 구독, 놓으면 내림). `subscribe` · `subscribeEntry` · `RegistrationSlot::bind` · `SubscriptionList<T*>`. 목록은 `RegistrationList` · `LockedRegistrationList`, 등록자는 `StaticAutoRegister` · `ModuleEntryAutoRegister`(구독 함수 하나만) | Core/Delegate/Subscription.h | 올리기 · 내리기 함수 쌍과 `_bRegistered`, `AlreadyPresent` 를 성공으로(둘째가 첫째의 줄을 뺀다), 잠금 목록 손 `remove`(`addOrLogError`) |
| 까닭마다 구독을 쥐는 멈춤 · 막기 표(잠금 없이 읽음) | `SubscriptionCounter`(주인의 맨 끝 멤버). `issue` · `hasLiveSubscription` | Core/Delegate/SubscriptionList.h | 손 `atomic` 수 · `IDAllocator` · 해제 함수 사본 |
| 몸통이 함수 하나를 부르는 서브시스템 | 프로세스 수명 `DelegateSubsystem`, 게임 인스턴스 `DelegateGameInstanceSubsystem`. 목록에만 더한다(`SubsystemCollection::add`) | Core/Subsystem/DelegateSubsystem.h | 짝마다 파생 클래스와 `SW_ENGINE_SUBSYSTEM` 줄 |
| 모듈 오르내림 알림 | `ModuleRegistrationHostSubsystem::subscribeModulePhase` · `publishModulePhase`(`ModulePhasePublishKey`), 단계 `ModulePhase` | Engine/Base/Module/ModuleRegistrationHostSubsystem.h | 단계마다 함수 쌍 |
| 등록 줄 거절 판정과 사유 로그 | `RegistrationUtil::validate` · `validateUnnamed` | Core/Registry/StaticAutoRegister.h | 손 조건, 로그 없는 `return false`, 손 `isNullOrEmpty` 조건 · `RegistrationUtil::reportRejected` |
| 다른 스레드가 쓰는 값 한 벌을 찢기지 않게 읽기 | `SeqlockCell<T, SeqlockWriters>`(읽기 `readRetrying`, 처음부터 값이 있는 칸을 기본값 없이 받으면 `readWaiting`, 마지막 값이 남아야 하는 여러 쓰기는 `writeRetrying`, 버려도 되는 캐시만 `tryWrite`) | Core/Concurrency/SeqlockCell.h | 칸마다 원자 읽기, 손 `tryRead` 재시도, 쓰기 결과 버리기(`[[maybe_unused]]`) |
| 믿을 수 없는 쪽(네트워크 · 파일)이 쌓는 큐 | `BoundedLockedSwapQueue`(차면 false). `push`. 같은 대상의 갱신을 하나로 접을 때는 큐를 훑지 않고 키 → 자리 표를 곁에 둔다(`FractureNetworkSync::queueDriveTarget`) | Core/Concurrency/Queue/LockedSwapQueue.h | 상한 없는 `LockedSwapQueue` 에 바깥 입력 |
| 관찰자 칸 하나 · 구독자 여럿 | `ObserverSlot`(잠금 없이 읽는 층 0) · `DelegateSlot`(같은 스레드) · `SubscriptionList` | Core/Base/ObserverSlot.h · Core/Delegate/DelegateSlot.h · Core/Delegate/SubscriptionList.h | 손 콜백 · 구독 목록 |
| 런타임 구현 앞에 개발 기능(검증 · 계측) 끼우기 | `DecoratorChain<T>`(프레임 경계 `applyAtFrameBoundary`) | Core/Delegate/DecoratorChain.h | 런타임 안 `#if !SW_SHIPPING`, 프레임 도중 사슬 바꾸기 |
| 프로세스 안 주제 발행 · 구독(구독자마다 큐) | `MessageBroker<TMessage>`(잎 잠금). `registerSubscriber` · `deliver` · `takeMessages` | Core/Event/MessageBroker.h | 손 `Inbox` 맵 |
| 스플래시 창 세움 알림 · 리눅스 그리기 상태 | `SplashStartupHandshake`, 리눅스 `LinuxSplashFrame::capture` · `PaintState::capture`. `markReady` · `markFailed` · `waitUntilReported`, 리눅스 `LinuxSplashChannel::PaintState` | Engine/Platform/Window/SplashStartupHandshake.h · Engine/Platform/Window/Linux/LinuxSplashThread.h | 백엔드마다 조건 변수 · 깃발 |
| 틱 · 콜백 구간이 미룬 일 | `DeferredDelegateQueue`: `GameObjectManager::deferStructuralChange` · `deferHierarchyChange` · `executeOrDeferPostTickOnScene`, 틱 안 `TickContext::deferPostTickOnScene`. 항목은 `Callback` · `ComponentCallback` · `ObjectCallback` · `SceneCallback` variant | Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h | 람다에 매니저 · 핸들 캡처(인라인 40 B 초과), 값 사본 캡처(`shared_ptr<const T>` 로), `isBound` 사슬 |
| 워커가 한 번 채우고 주인이 가져가는 비동기 결과 | `AsyncLoadResult<TValue>`(`getValueToFill` → `publish`, `Pending` 아니면 `getValue`). 값은 `Ready` · `Failed`, 주인은 `getState`(`AsyncLoadState`) | Core/Concurrency/AsyncLoadResult.h | 손 `atomic<uint8>` 상태 + 값 |
| 프레임을 넘겨 도는 워커 일 | `SnapshotFrameJob<Input, Output>`(입력은 `launch` 채우기에서만, 값 · `shared_ptr`) | Engine/Base/Frame/FrameJob.h | 주인 멤버를 읽는 `FrameJob`, 입력 생포인터 |
| 프레임 루프(엔진 · App · 서버)의 단계 하나 | `FrameStep<TFrame>` 표 + `FrameStep::run`. 줄을 `of<MemoryTag::…>( &TFrame::단계 )` 로 더한다. 멈추는 단계는 `GameStepFlow` 를 돌려준다 | Engine/Base/Frame/EngineFrameHooks.h | 루프 몸통의 맨 호출, 단계 함수의 태그 인자 |
| 워커에 넘기고 같은 프레임에 기다리는 일 | `FrameJob`(주인의 마지막 멤버, 결과 접근자가 `wait`), 씬 서브시스템은 `findFrameJob`. `launch` · `launchParallel` · `wait` · `finish` | Engine/Base/Frame/FrameJob.h | `TaskGroupHandle` + 깃발, 호출처가 부르는 `waitXxx` |
| 초기화 때 한 번 정하고 읽기만 하는 칸 | `OnceInit<T>`(`set` 한 번, 종료가 `reset`) | Core/Concurrency/OnceInit.h | 평범한 멤버 + "스레드를 띄운 뒤 안 바뀐다" 주석 |
| 협조 중단 신호 | `StopSource` · `StopToken`(`requestStop` · `isStopRequested`) | Core/Concurrency/StopToken.h | 손 `atomic<bool>` 중단 깃발(깨우기 규약에 묶인 `TaskSubsystem::_bStop` 은 예외) |
| 기다리는 일(디스크 · 소켓)을 받은 차례로 하는 전용 스레드 | `DedicatedWorker`(`start` · `submit` · `stop`) | Core/Task/DedicatedWorker.h | 손 스레드 + 큐 + 조건 변수 |
| 스레드 사이 큐 | `ConcurrentQueue`(`QueueMode` · `QueueFullPolicy`), 통째로 바꿔 넘기면 `LockedSwapQueue`, 워커 훔치기는 `WorkStealingDeque` | Core/Concurrency/Queue | 손 뮤텍스 `deque` |
| 고정 크기 블록 · 프레임 임시 · 잠금 없는 풀 · 발행 배열 되쓰기 | `PoolAllocator` · `TypedPoolAllocator`, `LinearAllocator` · `FrameAllocator`, `LockFreeObjectPool`, `SharedVectorPool` | Core/Memory · Core/Task/LockFreeObjectPool.h · Core/Concurrency/Queue/SharedVectorPool.h | 손 빈 목록 풀 |
| 개발 구성에서만 세는 횟수 · 캐시 적중 계측 | `DevCounter`(배포는 빈 형식), `CacheStats::getOrCreate` → `recordHit` · `recordMiss` | Core/Concurrency/DevCounter.h · Core/Diagnostics/CacheStats.h | 런타임 클래스의 `uint32` 칸 · 접근자, 캐시마다 손 카운터 |
| 도구가 바꾸는 서브시스템 값과 되돌리기 | `ToolState`(`setStart` · `set` · `get`, 되돌리기 `Subsystem::resetToolState`) | Core/Subsystem/ToolState.h | 시작 값 사본 · 손 되돌리기 재정의 |
| 잠금을 쥔 동안 남기는 로그 | `ScopedDeferredLog`(놓은 뒤에 쓴다) | Core/Log/ScopedDeferredLog.h | 잠금 안에서 바로 로그 |

## 게임 데이터 · 씬

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 조건식의 그냥 이름 해석 | `ConditionNameResolver`(`none` · `declared` · `only`), 게임 플래그 `GameFlags::makeNameResolver`. 호출 인자는 칸 형식이 읽을 때 대조(`flag` 는 `ConditionFlagParams`, `tag` 는 `TagID`, `zoneAttribute` 는 `AttributeName`, `assetTag` 는 `AssetTagName`) | Engine/Gameplay/Behavior/ConditionExpr.h · Game/Framework/Runtime/Base/Condition/GameFlags.h · Engine/Data/Serialization/Compose/AssetTags.h | 모든 이름을 `flag` 로, 머리글로 가르기, `forEachCall` 로 인자 대조(수집 전용) |
| 선언된 이름의 강형 키(`TagID` · `FlagName` · `AttributeName`), 태그 계층 | `DeclaredName<TRegistry>`, 표 `TagRegistry` · `FlagRegistry` · `AttributeRegistry`(`find` · `resolve`, 코드 태그는 `static constexpr HashedNameLiteral` + `requireNative`(함수 정적 · 서브시스템 · 틱마다 푸는 getter 를 두지 않는다), 계층 `isSubtagOf`). 선언은 팩 매니페스트 `tags` · `flags` 표. 데이터 칸 · 상태 칸도 이 형식(선언 안 된 이름은 로드 오류). 모드는 `ModSession` 이 올리고 뺀다. id 로 찾는 정의 목록은 `GameCatalog` 키 칸에 이 형식. 에디터는 `DeclaredNameCombo`, 테스트는 `TestTags.h` · `TestFlags.h`. 표 몸통 `DeclaredNameRegistry` · `DeclaredNameResult`(`HashedStringPool::findDeclaredNameTable`), 태그 부모 `TagRegistry::getParent`, 어트리뷰트 선언 `AbilityCatalog::addAbilitySet`, 기동 선언 `DeclarationCatalogSubsystem` · `declarePack` · `removeNames`, 상태 칸 `PROPERTY( RuntimeState )` · `StateIO::declaredName`, 목록 `collectAll`, 키 칸 형식은 `empty` · `c_str` · `computeHash` 를 갖춘다 | Core/String/Name/DeclaredName.h · DeclaredNameRegistry.h · TagRegistry.h · Engine/Gameplay/Behavior/FlagRegistry.h · Engine/Gameplay/Behavior/AttributeRegistry.h | `hashed_string` 칸 · 해시 키 · 점 접두 가르기, 코드로 플래그 이름 잇기, 모드 이름을 기본 팩에 선언, 태그 getter 를 함수 정적 · 틱마다 풀기, 상태 칸에 철자를 들고 `resolve`, 쿠킹 뿌리 `SW_ASSET_COOK_ROOT` 로 선언 표 경로 손으로 늘어놓기, `getID` 키 맵 손 판정 |
| 게임 데이터 카탈로그 | `GameCatalog` · `XMLCatalog` · `XMLCatalogElement`, 더하기는 `tryAdd` · `GameDataXML::addUnique`(자식 목록 겹침도) · `validateAdded`, 판정은 `XMLCatalogLoader::readAndValidate`(오류 하나면 전체 실패), 여러 파일은 `XMLSourceText` 판. 읽기 `readDef` · `overlayProperties`, 몸통 `GameDataXML::relayIssues` → `XMLSourceText::addIssues` | Game/Framework/Runtime/Base/GameData | `load()` 복사, 겹침을 로그만, `void addX`, 읽기 안의 `SW_LOG_ERROR`, `setSource` 바꿨다 되돌리기 |
| XML 표 읽기 · 카탈로그 루트 읽기 결과 | `XMLElementReadResult`(`isClean` · `isLoaded`, 문맥의 오류로 판정하는 읽기는 `.relayTo( context )`), 루트 `readInDocumentOrder` · `readInTableOrder`, 필수 섹션 `.required()`. 표 줄 · 몸통 `XMLElementRow.h`, 나무만 `makeCounted` | Engine/Data/Serialization/XML/XMLElementReadResult.h · Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h | 읽은 수 `uint32` 반환, 손 수 검사(`loadRoot`), `(void)` 로 버린 표 읽기 |
| 줄 하나를 정의로 읽어 `GameCatalog<TDef>` 에 더하기 | `XMLCatalogEntryReader<TDef>`, `XxxInternal::readEntry`, 출처는 `const XMLSourceText&` | Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h · Engine/Data/Serialization/XML/XMLDocument.h | 지역 `CatalogReader`, 이름만 받아 `XMLSourceText` 재구성(줄을 잃는다) |
| 바디 쌍(차례 없음)의 해시 · 정렬 열쇠 | `PhysicsBodyPairKey::make`. 오브젝트 id + 트리거 열쇠 `PhysicsOverlapTracker::PairKey` 는 따로(`computeHash` 를 두면 `DefaultHash` 가 부른다) | Engine/World/Physics/Collision/PhysicsContactTracker.h | 쌍마다 `PairKey` · `PairKeyHash`, 손 `pair` 정렬 |
| 씬 코드가 그 씬의 에셋 매니저로 프리팹 스폰 | `PrefabCache::spawnInScene`(`GameObjectManager::getSceneEngineSubsystems`) | Engine/World/Object/Prefab/PrefabCache.h | `_pAssetManager` 널 검사 삼항과 `getAssetCache<PrefabCache>().spawn` |
| 자동 플레이에 맞춰 폰을 AI ↔ 플레이어 조종자로 | `AutoPlayPossession`(`isStale` · `sync` · `ensureController` · `reset`), 감시 `ControlSystem::findControllerKind`. 규칙 쪽 `hasPendingSpawn`, 감시 값 `*.ControllerKind` | Game/Framework/Runtime/Character/Control/AutoPlayPossession.h | 조종자 핸들 · 적용값 사본, 손 `possess`, 플러시마다 재스폰, 둘로 접는 감시 값, `returnPawnToPlayer` 분기 |
| 규칙 상태(유닛 · 타일 · 청크)를 안정 번호마다 뷰 오브젝트로 맞추기 | 길은 둘이다: 번호가 이어지는 개체는 `SimulationViewSync<TID>`(`beginCollect` · `show` · `endCollect` → 틱 밖 `flush`, 바뀐 슬롯만 고친다), 신원 없는 모습은 `PrefabViewPool`(프레임마다 다시 보인다). 돌려 쓰기는 `PrefabPool`. `respawnMissing` · `destroyAll` · `clear` | Game/Framework/Runtime/Base/GameMode/SimulationViewSync.h | `(id, 핸들)` 목록 손 병합, "보인 것" 사본 |
| 오브젝트 id 열쇠 기록을 오브젝트가 놓일 때 지우기 | `ISceneSubsystem::onObjectsDestroyed`(씬 비우기 `onSceneCleared`), 씬 부품은 `processDeferredDestruction` 자리(`SpawnedChildRegistry::removeObjects`) | Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h | 주기적 `findGameObjectByID` 덜어 내기 |
| 등록된 한 형식의 컴포넌트를 활성 · 비활성으로 돌기 | `GameObjectManager::forEachActiveRegistered<T>` · `forEachInactiveRegistered<T>`(몸통 `forEachRegisteredByActivity`) | Engine/World/Object/GameObject/GameObjectManager.h | 핸들 모아 손 거르기(`resolveComponent` · `isPendingDestroy` · `isActiveInHierarchy`) |
| 컴포넌트를 씬 공간 색인에 올리고 둘레 후보 모으기 | `SpatialLayerUtil::syncEntry` · `removeEntry` · `collectNear`(여유를 더한 상자의 후보라 판정은 부르는 쪽이 지금 자리로), 상자 질의 `SceneSpatialGridSubsystem::queryAround`. 엔진 층 컴포넌트는 `add` 한 줄 | Game/Framework/Runtime/World/Query/SpatialLayerUtil.h · Engine/World/Object/GameObject/Subsystem/SceneSpatialGridSubsystem.h | 손 `requireCellSize` + `add`, `getAll<T>` 전체 훑기, `projectToPlane` 뒤 손 상자 |
| 소유자의 주 씬 컴포넌트 · 매니저 · 이름 · id | `Component::findOwnerScene` · `findManager`(읽기) · `findMutableManager`(쓰기, 틱 안은 Debug 에서 멈춤) · `getOwnerName` · `getOwnerObjectID`(`GameObject::getMutableManager`) | Engine/World/Object/Component/Component.h | private 사본, `getOwner().getManager()` 다시 적기, `getPrimarySceneComponent()` 다시 적기, `getObjectManager` 도우미 |
| 같은 오브젝트의 `SkeletalMeshComponent` 에 건 애니메이션 단계 작업 | `AnimationPhaseTaskLink`(`link` · `unlink` · `onMeshDetached` · `findSkeletalMesh`) | Engine/Animation/Scene/AnimationPhaseTaskLink.h | 손 유닛 포인터 · 구독 |
| 폰이 디딘 움직이는 바닥 번호 · 기준 자리 | `PawnBasedPosition`(`findFirstRider` 등). `getNumber` · `findX` · `findZ` | Game/Framework/Runtime/Gameplay/Gimmick/Movement/ScopedMovingPlatformPose.h | 컴포넌트마다 바닥 칸 |
| 컴포넌트가 폰의 버튼을 읽기 | 버튼 이름 칸(`PROPERTY hashed_string _xButton`) 하나와 `PawnComponent::isNamedButtonDown` · `wasNamedButtonTriggered`(스키마에 없는 이름은 이름마다 한 번 알린다). 되감기 · 예측이 넘긴 의도는 `findNamedButton`(같은 오브젝트의 폰은 `findOwnerButton`)으로 풀어 `ControlIntent::isDown` · `wasTriggered` 에 넘긴다. 버튼이 있을 때만 틱을 켜는 화면은 시작할 때 `findOwnerButton( … ).has_value()` | Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h | 버튼마다 찾은 번호 칸(`optional<int32> _xIndex`)과 `onBeginPlay` 의 찾는 줄, 행동 열거 + 눌림 마스크 |
| 서버 권위 폰 복제(허브 · 슈터)의 설정 · 서버 · 클라이언트 · 라우터 | `HubPawnNetSettings` · `HubPawnNetSession`(`start` · `stop` · `isLinkLost`). `makeSmoothing` | Game/Samples/Hub/Net/HubPawnNetSession.h | 컴포넌트마다 설정 · `_server` · `_client` |
| 애니메이터(스켈레탈 · 스프라이트)의 알림 받는 쪽 · 프레임 알림 | `AnimationNotifyDispatch`(`setListener` · `beginFrame` · `getFired` · `dispatch`) | Engine/Animation/IAnimationNotifyListener.h | 손 `AnimationNotifyFrame` 채우기 |
| 규칙 상태가 카탈로그 · 지갑 · 그래프를 빌릴 때, 판이 열리기 전의 읽기 | 참조를 받는 생성자로만 만든다(실패할 수 있으면 `static optional<T> make`). 주인은 `PROPERTY( CustomState ) optional<Run>`, getter 는 `requireRun()`, 감시는 `find…`. 저장 읽기는 `make` 뒤 `StateIO::optionalValue`, `serializeGameState` 첫머리에 `io.validateFilled( _run )`(`io.check` 는 쓰기에서 통과해 빈 칸 역참조). 결정성 `isDeterministicMade`. 빌리는 상태는 `REFLECT( Abstract )`. 저장 읽기 성공 뒤 `emplace` | Game/Framework/Kits/Genre/Action/Metroidvania/Component/MetroidvaniaGameModeComponent.h | 메서드마다 `_pCatalog == nullptr`, 기본 생성 뒤 `initialize`, 열기 전 0 반환, `REFLECT()`(`$ctor` 가 나온다) |
| 널일 수 있는 씬의 오브젝트 관리자 | `Scene::findObjectManager( const Scene* )` | Engine/World/Scene/Scene.h | 에디터의 동명 자유 함수 |
| 2D 4방향, 한 칸 변위 · 좌우 고르기 | `FacingDirection` · `FacingDirectionInfo`(`getStepX` · `getStepY` · `turnByAxisX` · `kAxisDeadZone`) | Game/Framework/Runtime/Character/Movement/FacingDirection.h | 키트 방향 열거 · `switch` · 축 문턱 |
| 3D 장면에 선 2D 스프라이트가 카메라에서 본 몸의 방향으로 클립 고르기 · 카메라 마주 보기 | `DirectionalSpriteComponent`(`face`, 고르기 `pickDirection`). 클립 이름은 `<클립>_<FacingDirection 이름>`. 모습을 프레임마다 다시 놓는 쪽은 놓은 뒤 `face` | Game/Framework/Kits/Genre/RPG/ClassicJRPG/Client/DirectionalSpriteComponent.h | 뷰마다 요 차이로 방향 고르기, 손 빌보드 회전, 방향 클립 이름 손 잇기 |
| 걸음 조우(주기 · 걸음마다 확률 · 걸은 거리 범위) | `StepEncounterRule`(`StepEncounterMode::Period` · `Chance` · `Range`) + 셈 `StepEncounterCounter`(`advance` → `roll` → `markEncounter`). 방식은 데이터가 고른다 | Game/Framework/Runtime/World/Encounter/StepEncounterCounter.h | 키트마다 조우 판정 · 걸음 셈, 새 방식을 키트 옆에 따로 |
| 방 그래프의 바닥 · 문 표식 | `PrefabViewPool::showAreaFloor` · `showAreaDoor` | Game/Framework/Client/View/PrefabViewPool.h | 뷰마다 크기 셈 |
| 컴포넌트가 리플렉션 인터페이스를 내보내는 포트 | `XxxPort<TOwner>`(`InterfacePortOwner<TOwner>`), `PROPERTY( Interface = I ) XxxPort<주인> _xxxPort{ *this };` | Foundation/Reflection/ReflectionMacros.h · 각 `I…` 헤더 | 중첩 `Port` 와 오프셋으로 주인 되짚기 |
| `IItemCollector` 가 가방에 전부 아니면 없음 | `IItemCollector::addItemToBag` · `addStackToBag`(가방 없으면 `NoRoom`) | Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h | 포트마다 자리 검사 + 넣기 |
| 절대 자리(월드 원점 0 기준)에 씬 컴포넌트 놓기 | `SceneComponent::setZeroOriginPosition`(부모 있으면 로컬) | Engine/World/Object/Component/SceneComponent.h | 손 `getWorldOrigin().toLocal`, `setLocalPosition` 에 손 변환 |
| 판 끝 승패 소리 · 승리 보상 | `MatchGameModeComponent` 의 `_wonSound` · `_lostSound` · `_winReward`. 결과를 더 내면 `collectExtraResult`(값 `MinigameResultValue::addMoney`). 포트 `IMinigameResultSource` 는 결과를 내는 디렉터가 갖는다: 판 끝이 있는 디렉터는 `MatchGameModeComponent` 가 내보내고, 끝이 없는 판(마을 · 도시 · 공원)의 디렉터는 `MinigameResultPort` 멤버 하나로 내보낸다 | Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h | 디렉터마다 소리 · 보상 칸 · 승패 분기(`finishMatch` 뒤) |
| 판 디렉터가 입력을 받는 조건 | 기본은 도는 판(`MatchGameModeComponent::isAcceptingInput` = `isMatchInProgress`). 자동 플레이가 사람을 대신하는 디렉터는 명령 입구와 재정의에서 `isAwaitingPlayerCommand()`. 차례 · 연출을 더 가르는 디렉터만 제 조건을 덧붙인다 | Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h | 디렉터마다 `isStarted() && isMatchEnded() == false && isAutoPlayOn() == false` 다시 적기, 키트 `isAwaitingCommand` 가 같은 세 조건일 때 |
| 자동 플레이가 한 수씩 두는 간격 | 씬 칸 `GameModeComponent::_autoPlayInterval` 과 `consumeAutoPlayStep( frameTime )`(걸음마다 한 번. 판을 열 때 베이스가 한 간격을 건다) | Game/Framework/Runtime/Base/GameMode/GameModeComponent.h | 디렉터마다 간격 칸 · `Countdown` 상태 칸 · `startGame` 의 거는 줄 |
| 뷰가 모습을 다시 맞출 때를 아는 번호 | 디렉터 `getViewRevision()`(판을 열 때 · 복원할 때 베이스가 올리고, 걸음 밖에서 모습을 바꾸면 `markViewChanged()`), 뷰 `GameModeViewComponent::consumeViewRevision( director )` · `invalidateViewRevision()`. 규칙 객체의 내용 정체성은 `IdentityToken` 그대로 | Game/Framework/Runtime/Base/GameMode/GameModeComponent.h · Game/Framework/Client/View/GameModeViewComponent.h | 디렉터마다 `get…Revision` · 뷰마다 `_shownRevision` 칸과 `destroyViews` 의 0 대입 |
| 뷰의 모습 묶음(`PrefabViewPool` · `PrefabViewPoolSet`)의 수명 | 멤버를 뷰를 받는 생성자로 만든다(`, _fighterViews{ *this }`). 베이스가 플레이 끝에 지우고, 묶음 목록 없는 `drawFrame( manager, &그리기, … )` 이 프레임마다 모두 비우고 끈다. 일부 묶음만 그리는 뷰는 `drawFrame( std::tie( … ), … )` | Game/Framework/Client/View/GameModeViewComponent.h | `destroyViews` 에 묶음마다 `destroyAll`, 묶음 전부를 `std::tie` 로 다시 적기 |
| 프레임마다 수가 달라지는 인스턴스 메시 | `InstancedMeshComponent::moveInstancesPadded( 목록, 상한 )`(모자란 칸은 크기 0) | Engine/Rendering/Visual/Component/InstancedMeshComponent.h | 뷰마다 숨김 칸 채우기(`resize` + 크기 0) |
| 씬 칸이 가리키는 카메라 리그의 디렉터 | `CameraDirectorComponent::findOnObject( manager, _cameraRig )` | Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h | 뷰마다 `resolveGameObject` + `getComponent` 두 줄 · 제 `findCameraRig` |
| 배속 입력(일시정지 · 빠르게 · 느리게)의 액션 이름 | 씬 칸 하나 `GameSpeedActions` 를 `GameModeInput::submitSpeedActions( director, _speedActions )` 에 넘긴다 | Game/Framework/Runtime/Base/Flow/GameSpeedControl.h | 뷰마다 액션 이름 칸 셋 |
| 자리 세션의 음성(들은 것 재생 · 마이크 보내기) | `SeatVoiceChat`(`update( manager, 세션, 말하는 중 )` · `close`) | Game/Framework/Client/View/SeatVoiceChat.h | 뷰마다 `VoiceCapture` · `VoicePlayback` 멤버와 잇는 고리 |
| 시나리오가 컴퓨터 쪽(봇 · 적)을 세워 두기 | 개발 명령 `gamemode.holdbots <오브젝트> <0\|1>`(`GameModeComponent::setBotsHeld`), 디렉터는 걸음마다 `isBotHeld()` 를 읽는다 | Game/Framework/Runtime/Base/GameMode/GameModeComponent.h | 키트마다 `<키트>.pacify` · `freeze` 명령과 깃발 |
| 규칙 알림의 소리 | 디렉터가 낸다: 걸음에 꺼낸 알림마다 `getSoundQueue().queueEvent( … )`, 종류 → 소리는 사건별 소리 표(`EnumArray<종류, hashed_string>` 씬 칸, 빈 칸은 소리 없음). 뷰는 디렉터의 `getStepEvents()` 로 모습을 바꾸고, 보는 사람에 따라 갈리는 알림과 제 입력의 되먹임(놓기 · 거절)만 소리로 낸다 | Game/Framework/Runtime/Base/GameMode/GameSound.h | 누구에게나 같은 규칙 알림의 소리를 뷰가 내기, 알림 종류 `switch` 로 소리 고르기 |
| 자리마다 사람이 잡았는지(나머지는 컴퓨터가 몬다) | 주인이 `uint32` 표를 들고(이 화면의 사람 표는 상태 칸, 접속한 사람 표는 `Transient` — `SeatSessionServer::getRemoteMask` 가 원천) 셈은 `SeatMaskUtil`(`has` · `claim` · `release` · `releaseLocal` · `setRemote`) | Game/Framework/Runtime/Base/GameMode/SeatMaskUtil.h | 키트마다 `1u << 자리` 비트 셈, 놓을 때의 원격 자리 검사 다시 적기 |
| 깃발 · 재화 · 수배 · 날짜로 이기고 지는 미니게임 | `MatchGoalGameModeComponent` 의 `_winWhen` · `_loseWhen`, `PlayerConditions::fill` · `ScheduleConditionContext::fillFromClock`, 수배는 `WantedLevelPort` | Game/Framework/Runtime/Gameplay/Match/MatchGoalGameModeComponent.h | 키트 손 승패 판정, 씬마다 판 끝 디렉터 |
| NPC 일정의 시간 창 예약(멱등 · 정원 · 복원 검사) | `ScheduleReservationList`(`ScheduleSlotKey` · `ScheduleReservation`), 제공자는 슬롯 고르기 · 자리만 | Game/Framework/Runtime/Character/AI/Schedule/IScheduleSlotProvider.h | 제공자마다 예약 구조체 · 겹침 판정 |
| 태그를 가진 가장 가까운 대상의 평면 거리 | `GimmickUtil::findNearestTaggedDistance` | Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h | 손 조회 · 거리 반복 |
| 오브젝트 월드 위치(주 씬이 없을 수 있음) · 메시 함께 감추기 | `GameObject::findWorldPosition` · `MeshComponent::setVisibleOnObject` | Engine/World/Object/GameObject/GameObject.h · Engine/Rendering/Visual/Component/MeshComponent.h | 널 검사 뒤 위치, 메시 루프(`getPrimarySceneComponent()`) |
| 기다림 뒤 열린 동안 제때 누르기(낚시 입질 · 반응 단계) | `TimedReaction`(`start` · `updateWithPress` / `update` + `press`, `getPhase` · `getOpenRatio`) | Game/Framework/Runtime/Gameplay/Interaction/TimedReaction.h | `Waiting` · `Bite` 열거 · 깃발 |
| 쓰는 이의 가방 | `InventoryComponent::findForUser`. 지갑은 조종자 먼저라 `WalletComponent::findForObject` | Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h | 손으로 뒤지기(차례가 갈린다) |
| 낀 장비(칸 이름 + 아이템 인스턴스)를 상태 바이트로 싣기 | `Equipment::serializeWorn` 으로 목록을 쓰고 읽은 뒤, 끝까지 맞으면 `restoreWorn`(낄 수 없는 것은 넘긴 가방으로) | Game/Framework/Runtime/Gameplay/Inventory/Equipment.h | 주인마다 칸 이름 · `Inventory::serializeSlot` 반복을 손으로 적기 |
| 이름으로 고른 버튼이 이번 프레임에 눌렸나 | `PawnComponent::wasNamedButtonTriggered` | Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h | 번호 찾아 `wasButtonTriggered` |
| 카탈로그 루트 자식을 칸 · 목록에 읽기 | `XMLCatalogElement` 표 줄에 칸 포인터(`GameDataXML::readInto`) | Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h | 원소마다 읽기 함수(`readDef`) |
| "N 개 이상 모으면" 효과 단계(장비 세트 · 태그 · 각인 · 방어구 세트) | 단계 정의는 `CountTierDef` 를 물려받아 개수 칸 `count` 를 얻는다. 고르기 `CountTierUtil::forEachReached`, 읽기 검사(못 채우는 개수 · 같은 개수) `forEachProblem` | Game/Framework/Runtime/Base/GameData/CountTierUtil.h | 단계 정의에 개수 칸을 다시 선언, 손 `if ( pieces >= … )` 반복, 같은 개수를 따로 검사 |
| 키트 규칙 수치(체력 · 속도 · 주기 · 값 · 보상)의 기본값 | 데이터 필수다: 카탈로그 · 규칙 설정 칸에 `PROPERTY( Required )` 를 달고 선언 자리 초기값에 뜻을 두지 않는다(데이터에 없으면 읽기가 오류로 멈춘다). 범위는 `Min` · `Max` 선언과 `ConfigRangeUtil::validateRanges` | Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h · Game/Framework/Kits/Genre/Strategy/CityBuilder/CityCatalog.h | 코드 기본값으로 도는 규칙 설정, 규칙 `.cpp` 의 수치 상수, 설정 범위 손 검사 |
| 디렉터가 게임 기능 범위의 카탈로그 쥐기 | `GameModeComponent::acquireBoundCatalog( BoundAssetRef<T>& )` | Game/Framework/Runtime/Base/GameMode/GameModeComponent.h | `findSubsystem<const T>()` + 널 로그 |
| HUD 가 있을 때만 뷰모델 걸기 · 떼기 | `IHUDViewModelBinder::bindIfPresent` · `release` | Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h | 인터페이스 널 검사 사본 |
| 명령을 걸음과 기록 · 다시 흘리기 | `ReplayUtil::record` · `run` | Game/Framework/Runtime/Gameplay/Match/ReplayUtil.h | 손 `_step` 새김 · 재생 루프 |
| 열 때 만드는 상태(`optional<Run>`) 싣기, 카탈로그가 없으면 복원 미루기 | `DeferredStateRestore::serializeSlot` | Engine/World/Object/Component/DeferredStateRestore.h | 손 있음 표지 · 읽기 |
| 적 상태 게이지(체간 · 강인도 · 실드), 방향 · 부위 배율, 카운터 · 파괴 · 일격 | `HealthStateMachine` 의 poise, `StrikeRules`(`<Strike>`) · `StrikeState`(`plan` → `record`) | Game/Framework/Runtime/Character/Combat/StrikeState.h · Health/HealthStateMachine.h | 키트 게이지, 손 피해 배율 |
| 판을 넘는 진행 파일의 이름 · 읽고 쓰기 | 씬 칸 `GameModeComponent::_progressFile`(`getProgressFile`), `PlayerStatsSubsystem::readProgress` · `writeProgress` 에는 이름 글 대신 디렉터를 넘긴다 | Game/Framework/Runtime/Base/GameMode/GameModeComponent.h · Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h | 키트의 파일 이름 상수(같은 키트의 둘째 게임이 첫 게임의 진행을 읽는다), 정의 id 로 이름 잇기 |
| 진행을 저장하는 디렉터의 열기 · 읽기 | `startGame` 에서 `PlayerStatsSubsystem::findProgressFileName( *this )` 가 빈 글이면 false(판을 열지 않는다). 읽기는 `readProgress` 한 번이고, false(상태 머리가 다르거나 잘린 파일, 플랫폼이 읽지 못한 파일 — `IPlatformServices::readCloudFile` 의 `ReadResult::Invalid`)면 받는 상태는 읽기 전 그대로이니 오류를 남기고 그 상태로 연다(파일이 없으면 true). 읽힌 뒤 키트 데이터와 맞지 않아 버리는 판정(`RunAccountProgress::isAllowed`)은 `refuseProgress` 로 알린다. 거절한 파일은 서브시스템이 기억해 그 실행의 `writeProgress` 가 덮지 않으므로 저장은 조건 없이 부르고, 진행을 일부러 비우는 명령만 `discardRefusedProgress` 뒤에 쓴다(통계 · 업적 파일은 `discardRefusedStats`). 디렉터마다 테스트 케이스 하나가 `test::ProgressFileStartCheck::run`(범위 카탈로그가 하나면 `runOnCatalog`)을 부른다 | Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h · Test/Unit/Game/Framework/Runtime/Base/GameMode/ProgressFileStartCheck.h | 이름 없이 열어 저장 없이 돌기, 읽기 결과를 버리기, 디렉터가 "읽었나" 깃발을 들어 저장을 건너뛰기, 디렉터 테스트마다 이름 지우기 · 열림 판정을 손으로 적기 |

## UI · 입력

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 스크롤 길이 · 오프셋 자르기 · 보이게 하기 | `UIScrollRange`(`getMaxOffset` · `clampOffset` · `computeRevealDelta`) | Engine/UI/Layout/ScrollPanel.h | 손 `max( 0, 내용 − 길이 )` |
| 필요할 때 여는 오버레이(알림 · 자막 · 툴팁) | `UIOverlayScreen`(`acquire` 가 열고 남이 닫으면 다시 연다, `markFailed` 뒤에는 열지 않는다). 연 쪽이 닫는 화면은 `UIOwnedScreen` | Engine/UI/Screen/UIOwnedScreen.h | 손 핸들 · 실패 깃발 |
| 화면 열며 준비하기 | `UISubsystem::openScreen<T>( 경로, 람다 )`, 엔진 문서는 `getEngineDefaultAssets()._uiX.get()` | Engine/UI/UISubsystem.h | 연 뒤 다시 찾아 채우기, 경로 상수 |
| 판 번호로 다시 그리는 모델 화면(모델 사라지면 닫기) | `UIModelScreen`(`findModelRevision` · `updateModel` · `rebuild`) | Engine/UI/Screen/UIModelScreen.h | 손 판 번호 · 약한 참조 |
| 게임 모드 뷰의 HUD 뷰모델 만들고 걸기 | `GameModeViewComponent::ensureHUDViewModel` | Game/Framework/Client/View/GameModeViewComponent.h | 만들기와 걸기를 따로(`make_unique` · `unique_ptr`) |
| 뷰모델 칸에 값 넣기 | 칸은 `PROPERTY` 선언 하나다. 넣는 쪽이 `hud.set( hud._칸, 값 )`(보임 `setShown` · 비율 `setRatio` · 올림 정수 `setCeil`)으로 넣고, 알릴 이름은 칸의 주소로 리플렉션에서 찾는다. 뷰 상태 없이 디렉터만 읽는 HUD 는 뷰모델의 `show( director )` 하나에 둬도 된다. 여러 뷰가 같이 쓰는 세 줄 HUD 는 `RunHUDViewModel::setLines` | Engine/UI/Interface/UIViewModel.h | 칸마다 세터 선언 · 본문, 이름 글 · `#member` 매크로, 값 묶음 구조체(`XxxHUDValues`), 칸에 직접 대입(알림이 없다) |
| 판의 결과 글(이김 · 짐 · 비김) | 뷰모델을 `MatchHUDViewModel` 에서 물려받는다(칸 `_winVisibility` · `_loseVisibility` · `_drawVisibility`). 판 디렉터의 뷰는 `GameModeViewComponent` 가 갱신 뒤에 넣고, 뷰모델을 디렉터가 쥔 게임은 `setMatchResult( getMatchResult() )` 한 줄이다. 문서는 글 위젯을 그 칸에 묶고, 비길 수 있는 판은 비김 위젯을 둔다 | Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h | 키트 결과 칸(won · victory · cleared), 세터 안의 결과 줄, 비김에 진 글 보이기 |
| HUD 글 | 글은 문서와 문자열 표가 든다. 코드는 수와 현지화 키 · 메시지(`SW_LOCKEYREF` · `SW_LOCALIZED_MESSAGE` · `LocalizedMessage::join`)만 칸에 넣고 글 위젯이 그릴 때 푼다 | Engine/Text/Localization/LocalizedText.h | 코드에서 서식 함수로 조립한 HUD 글, 넣는 쪽의 `LocalizedText::resolveNow`, 메시지를 받는 글 위젯의 `_bLocalized="false"` |
| 줄 화면(`RowPanelScreen`)의 줄이 누르면 하는 일 · 그 자동화 · 리플레이 | 줄을 만든 컴포넌트의 반사 함수 하나(`FUNCTION() bool 이름( const hashed_string& id, int32 argument )`). 줄은 `PanelRow::_command` 에 함수 이름을 싣고 `RowPanelScreen::runCommand` 가 부른다(자동화는 `findNthRow`, 리플레이는 이름 글). 명령을 더하면 그 함수 하나다 | Game/Framework/Client/Panel/RowPanelScreen.h | 번호 상수 · 명령 열거 + `switch`/`if` 사슬, 명령 목록 X 매크로(번호가 줄 순서라 끼워 넣으면 리플레이가 다른 명령을 돈다) |
| 게임 상태 명령(가방 · 제작 · 구매)의 종류 · 리플레이 바이트 · 원격 호출 | 받는 컴포넌트(`ICommandable`)의 반사 함수 하나. 결과 형식 하나(`optional<InventoryCommandResult>` 류)를 돌려주고 인자는 `int32` · `float32` · 글이다. 첫머리에서 제 이름과 인자를 `GameCommandCall::write` 로 적어 `ControlSystem::acceptCommand` 에 넣고, 입구를 지난 뒤(라이브 · 재생) `GameCommandCall::invoke<결과>` 가 같은 함수를 다시 부른다. 클라이언트가 부를 수 있는 명령은 `FUNCTION( Server, Reliable, Validate )` 와 `validate<이름>` 짝을 더 적고 글 인자를 `string_view` 로 받아 `hashed_string::findInterned` 로만 찾는다. 명령을 더하면 그 함수 하나다 | Game/Framework/Runtime/Character/Control/GameCommandCall.h | 명령 종류 열거 + 검사 · 적용 `switch`, 모든 종류의 칸을 든 명령 구조체, 번호를 싣는 리플레이 바이트, 받은 글을 `hashed_string( 글 )` 로 이름 표에 넣기 |
| 문서 화면(`UIScreen`)의 단추 명령 | 그 화면 형식의 반사 함수 하나(`FUNCTION() void 이름()`). 문서의 `_command` 글이 함수 이름이고 `UIScreen::onCommand` 의 기본 구현이 `runCommand` 로 부른다(`Close` 는 `UIScreen::close`). 같은 명령을 여러 단추가 내면(목록 줄 · 탭 · 휠 칸) 함수가 `getCommandSource()` 로 누른 단추를 읽는다. 할 일을 못 한 길(스택 밖 · 목록에 없는 단추 · 사라진 모델)은 `refuseCommand()` 를 부르고 돌아가 디스패치가 경고하게 한다. 화면 형식은 `REFLECT( Abstract )` · `REFLECT_BODY( Override )` 를 단다(없으면 제 명령 함수가 보이지 않는다). 화면 밖에서 명령을 받는 주인(`ReplayBar`)은 제 형식으로 `runCommand` 를 쓴다. 명령을 더하면 그 함수 하나다 | Engine/UI/Screen/UIScreen.h | 명령 열거 + `tryParseEnum` + `switch`, 명령 글 X 매크로 + `if ( command == … )` 사슬, 명령 글을 가르는 `onCommand` 재정의 |
| 축을 놓았다 다시 기울일 때만 한 칸(메뉴 · 카드 · 칸 커서) | `AxisStepEdge` | Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h | `_lastStep` + 문턱 |
| UI 사각형 안의 점(반열림) | `UIRect::contains` | Engine/UI/WidgetTree/WidgetGeometry.h | 손 네 변 비교(닫힘 · 반열림이 갈린다) |
| 입력 맵의 액션 · 레이어 이름을 코드에 적기 | 맵 파일에서 만든 `UIActionName` · `DefaultInputActions` · `PhotoModeInputActions` · `CutsceneInputActions` · `CommonInputActions` · `FarmInputActions` · `ArenaInputActions`(레이어는 `::Layer`), 에디터 코드 액션은 `EditorInputAction` | 생성 헤더 `sw/config/<구조체>.gen.h`(Scripts/generators/config_headers.py 의 `INPUT_ACTION_TABLES`) | 이름 글자 리터럴 · 손으로 적은 이름 표(맵과 어긋나도 컴파일된다) |
| 패드 방아쇠 적응형 효과 걸고 풀기 | `InputSubsystem::claimTriggerEffects`(구독이 풀리면 꺼짐), 데이터 `TriggerEffectDef`, 무기 `WeaponDef::getTriggerEffect`. XML `<TriggerEffect>` | Engine/Platform/Input/InputSubsystem.h · Engine/Platform/Input/Core/GamepadButton.h | `setTriggerEffect` 직접 호출, 효과 값 재정의(`getGamepad`) |

## 온라인

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 속도 제한 | 서버 여럿이 보는 키(계정 · 주소)는 `SharedWindowCounter`(`SharedWindowLimit` · `fromBucket`, `OnlineError::writeRetryAfter`, 저장소 실패는 `Unavailable` 로 거절 = fail-closed). 연결 하나 · 프로세스 자원만이면 `TokenBucket`. 답 `SharedWindowDecision`, 읽기 `OnlineError::readRetryAfter` | Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h · Core/Time/TokenBucket.h | 메모리 버킷(서버 수만큼 한도가 는다), 손 창 · 카운터, 캐시 장애 시 허용, 서비스마다 `CacheRequest::makeIncrement` 견주기 |
| 밖 저장소 연결의 전송 보안 · 이 기계 판정 | `TransportSecurity`(`isLocalHost` · `validate`), `NetAddress::isLoopback` | Foundation/Network/NetAddress.h | `"localhost"` 글자 비교 |
| 푸시 배달 결과 쌓기 · 요청 id → 배달 id | `PushDeliveryQueue`(기반 `IPushNotificationProvider`), 응답 판정 `PushPayloadUtil::mapDeliveryStatus` · `computeRetryAfter`. 죽은 토큰 신호는 제공자 몫. `complete` · `trackRequest` · `takeDelivery` · `pollResults`(`PushDeliveryResult`) | Game/Framework/Kits/Feature/Online/LiveOps/Server/Push/IPushNotificationProvider.h | 제공자마다 버퍼 · 맵 |
| 감사 붙은 운영 쓰기를 태그로 맡기고 완료 받기 | `ServiceAuditedWriteQueue<TResult>`(`rejectInvalid` · `submit` · `takeCompletions`). 다시 읽기 · 버스 알림은 `onCommitted` 로 잇고 `pollControlCompletions` | Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceAuditedWriteQueue.h | 서비스마다 완료 버퍼 · `applyWrite`, `ServiceControlCompletion` 으로 손 옮기기, `submitWrite` 람다 |
| 비공개 함수로 스트림 콜백 넘기기 | `StreamHandlerRelay<TOwner>`(주인이 `friend` 로 `handleOpened` · `handleReceived` · `handleWritable` · `handleClosed` 를 연다) | Foundation/Network/Transport/IStreamTransport.h | 중첩 `IStreamHandler` |
| 되쓰는 임시 버퍼 비우기(커진 용량 놓기) | `StreamLimit::releaseScratch` | Foundation/Network/Transport/StreamTransportDesc.h | 손 `clear` + `shrink_to_fit` |
| 스트림 위 길이 접두 프레임 | `StreamFrameDecoder`(`append` · `next`) · `StreamFrameView::appendFrame`(길이 상한을 몸을 받기 전에 본다) | Foundation/Network/Message/StreamFrameDecoder.h | 손 길이 읽기 · 버퍼 잡기 |
| 감기는 16 비트 시퀀스 비교 | `NetSequence::isGreater` · `isLess` · `computeDifference` | Foundation/Network/NetProtocol.h | 맨 `<` · `>` |
| 살아 있는 것을 늦게 들어온 연결에 알리기 · 연결마다 상태 | `NetLiveItemList` · `NetJoiningPeers` · `NetPeerBarrier` · `NetConnectionTable` | Foundation/Network/Message/NetLiveItemList.h | 키트마다 참가 목록 · 끝과 시작 차례 |
| 관심 영역 · 복제 우선도 · 연결마다 병렬 | `NetInterestGrid` · `NetPrioritizer` · `NetParallelFor` + `NetParallelScratch<T>` | Foundation/Network/Replication | 키트마다 거리 거르기 · 누적기 |
| 메시지 하나 안의 비트 예산 | `NetSendBudget`(`reserveBits` · `tryReserveBits`) | Foundation/Network/Message/NetSendBudget.h | 쓴 뒤에 크기 재기 |
| 형식 목록으로 받는 서버 키트 인터페이스 묶음 | `ServerKitResolvedInterfaces<ServerKitRequired<…>, ServerKitOptional<…>>`, 파생은 `fill` 만 | Engine/Base/Module/IServerKitLocator.h | 손 `tuple` · `static_assert` |
| 종류를 접두로 싣는 id · 저장소 키 | id 형식 안 `EnumArray::makeKeyed` 접두 표 + 만들기 · 읽기 짝(`LedgerHolder::tryMakeKey` · `tryParseKey`, `LedgerAssetID::make` · `getKind`) | Core/Container/EnumArray.h, Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h | `startsWith( "acct." )`, 접두 상수 복사 |
| 서비스 저장소 키(만들기 · 읽기 · 열거) | `ServiceKey<TShape>`(`kLayout` · `tryParse` · `tryMake` · `makePrefix`). 설정의 id 는 등록 때 `ServiceKeySegment` 로 한 번 검사해 든다 | Game/Framework/Runtime/Online/Store/ServiceKey.h | `substr` · `rfind` · `appendFormat` 키 조립, 부를 때마다 `tryMake` 실패 분기 |
| 남는 레코드 표의 주기 훑기 한 쪽 | `ServiceScanPage<TItem>`(커서를 이어 읽고 비면 처음부터). 읽기 `ServiceRecordReader::readPage` | Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h | 늘 `""` 부터 상한만큼(남는 것이 앞을 채워 뒤가 밀린다) |
| 탈퇴 후속(지운 계정의 키트 레코드 정리 · 소급) | 판 있는 `IAccountDeletionHook`(`getVersion` 을 올리면 `replayAccountDeletionHook` 이 다시 부른다). `LoginStoreLogic` | Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionHook.h | 키트 소급 예약 작업, 원장 묘비로 탈퇴 판정 |
| 판 있는 서버 백필(커서 · 쪽 · 배포 창 · 회차 차지) | `ServiceBackfillRecord::runPage` · `readDone` + `IServiceBackfillStep`, 예약 `ServiceBackfillJob`, `OnlineServerConfig::getBackfillRollout` | Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h, Game/Framework/Runtime/Online/Scheduler/Server/ServiceBackfillJob.h | 손 진행 레코드 · 회차, 서비스마다 `holdRun` · `request` 짝 |
| 서버 버스 주제 구독 · 해지 | 로직은 `EventBuffer<ServerBusTopicChange>`, 바인딩은 `OnlineServiceHost::applyServerBusTopicChanges` | Game/Framework/Runtime/Online/Bus/ServerBus.h · Service/Server/OnlineServiceHost.h | 손 `{ _topic, _bSubscribe }` · 맵 갱신 |
| 요청 번호 + 결과만 내는 완료 | `OnlineServiceCompletion<TResult>`(`using XCompletion = OnlineServiceCompletion<XResult>`). 결과 말고 실을 값이 있으면 키트 형식(예 `MatchQueueCompletion`) | Game/Framework/Runtime/Online/Service/OnlineMethodTable.h | `{ _requestTag, _result }` 사본 |
| 응답 오류 코드 · 본문 → 서비스 결과 | `OnlineServiceResult<T>::fromReply` | Game/Framework/Runtime/Online/Service/OnlineMethodTable.h | `errorCode == 0 ? …` |
| 원장 이동으로 잔액이 바뀐 계정 | `LedgerBalanceChange`, `LedgerTransferResult::appendAccountChanges`(`LedgerHolderKind::Account` 만 모은다) | Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h | `{ _accountID, _balance }`, `_listHolderBalance` 손 거르기 |
| 비밀번호 해시 입력(솔트 + Argon2id 매개변수) | `PasswordHashParams`, `LoginAccountRecord::getHashInput` · `setPasswordHash` | Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h | 형식마다 매개변수 + 솔트 칸, `NetPasswordHashParams` 옮겨 적기 |
| 계정이 낀 묶음 찾기(탈퇴 정리) | 계정이 앞 칸인 색인 표(예 `ChatWhisperParticipantKey`)를 같은 트랜잭션에 넣고 같은 TTL, 옛 데이터는 백필 | Game/Framework/Kits/Feature/Online/Chat/Server/ChatLogic.cpp | 계정마다 표 전체 훑기(N × C) |
| 테스트: 계정 차단 목록 가짜 | `test::FakeAccountBlockList`(`TestCacheAccountPresence` 의 `RecipientBlockList` 만 따로) | Test/Unit/Game/Framework/Runtime/Online/Identity/Server/FakeAccountBlockList.h | 파일마다 `IAccountBlockList` 가짜 |
| 테스트: 감사 줄 수 세기 | `test::ServiceAuditTestCount::countAction`, 거절은 `test::AdminTestAudit::countDenied` | Test/Unit/Game/Framework/Runtime/Online/Audit/Server/ServiceAuditTestCount.h | `listEntries` 손 루프 |
| 테스트: 원장 잔액 · 지급, 라이브 이벤트 가짜, 관리자 역할 상한 | `test::LedgerTestUtil`(`readAccountBalance` · `grant` · `spend`), `test::FakeLiveEventQuery`, `test::AdminTestRoleLimit`. `ILiveEventQuery` 가짜 | Test/Unit/Game/Framework/Runtime/Online/Ledger/Server/LedgerTestUtil.h · Test/Unit/Game/Framework/Kits/Feature/Online/OnlineCore/Server/FakeLiveEventQuery.h · Admin/Server/AdminTestAudit.h | 손 `LedgerTransferRequest`, 가짜 사본 |
| 상점 · 창고 · 거래소의 재시도 판정(지난 결과를 다른 판정보다 먼저) | `EconomyStoreLogic::findReplay` | Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h | `findReplay` 사본(재생 답에 잔액이 빠진다), 손 `Ledger::findJournal` 견주기 |
| 원장 자산 한 줄(id + 양) | `LedgerAssetAmount`(판 든 잔액은 `LedgerBalance`) | Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h | `{ _assetID, _amount }` 사본 |
| 재원을 발행하는 서비스 우편(운영 · 보상) 틀 | `ServiceMailStore::makeMintMessage` | Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h | 손 `ServiceMailMessage`(만료 · 보관 기간을 빠뜨린다) |
| 2 인 넷 대전 연결(구독 · 번호 · 상대 감시) | `NetLockstepDuelLink` | Game/Framework/Kits/Feature/Network/NetLockstep/NetLockstepMessage.h | 세션마다 구독 · 감시 |
| 내가 모는 몸을 입력 프레임에 그리기(평면 걷기, 드문 송신) | `NetSelfPose`(`reconcile` · `update` · `computeShown`), 호스트 `NetInputAck`. 권위 폰은 `ClientPawnPrediction`, 물리 폰은 `SeatPawnReplicationClient` | Game/Framework/Runtime/Base/Network/NetSelfPose.h | 내 몸도 `NetPoseTrack`, `ClientPrediction` + `PredictionSmoother` 묶음 |
| 호스트가 간격 두고 보낸 여러 몸 이어 그리기 | `NetPoseTrack`(`beginSample` · `observe` · `follow` · `findPose` · `getSecondsSinceSample`) | Game/Framework/Runtime/Base/Network/NetPoseTrack.h | 받은 자리 그대로, `InterpolationBuffer` + `NetRenderClock` |
| 플레이어 제작 콘텐츠 온라인 공유(올리기 · 받기 · 신고 · 내리기) | `UserContentClient` · `UserContentMethod`, 설정 `UserContentKitConfig` · `usercontent._listKind`. 서버는 바이트를 안 읽으므로 받은 쪽이 그 종류 읽기로 검사(`applyIslandBytes`). 제재 계정은 지우지 않고 숨긴다. GM 은 `AdminMethod::TakeDownContent` · `IUserContentModeration`. 예 `VoxelGameModeComponent`, 종류 글 `voxel_island` | Game/Framework/Kits/Feature/Online/UserContent | 종류마다 새 키트, 검사 없이 적용, 자유 글 제목(금칙어 필터를 지나지 않는다) |

## 렌더 · RHI

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 플랫폼마다의 값(기본 백엔드 · 백엔드 목록)을 이 빌드의 것으로 고르기 | 플랫폼 목록(`SW_BUILD_PLATFORM_LIST`) 차례로 편 표와 `build::kPlatform`(`RHIPlatformBackendTable::kArrRow`). 플랫폼의 값은 쿠킹 표(`CookContract.json`)의 줄 하나다 | Core/Base/BuildConfig.h · Engine/Rendering/Graphics/RHI/RHIBackendInfo.h | 플랫폼 넷을 `#if` · `#elif` 사슬로 다시 나열(값만 다를 때) |
| 렌더 파이프라인 기능과 그 기능이 요구하는 패스 종류 | `SW_RENDER_PIPELINE_FEATURE_LIST( X )` 한 줄(열거자 + 패스 종류 이름). 끄는 칸(`RenderSettings::findFeatureEnabledFlag`) · 씬에서 모으기(`SceneCooker::collectRenderFeatures`)는 그 기능만 적는다 | Engine/System/Config/Pack/PackEngineSettings.h · Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.cpp | 열거와 패스 표를 따로 적기, 칸이 없는 기능까지 나열한 `switch` |
| 머티리얼 종류의 크기 · 성분 → 셰이더 타입 | 종류 목록(`SW_MATERIAL_PROPERTY_KIND_LIST`)의 크기 칸을 읽는 `findShaderTypeOfSize`(`MaterialPacking::shaderTypeFromReflection`) | Engine/Rendering/Graphics/Material/MaterialDef.h · MaterialPacking.cpp | 크기(4 · 8 · 12 · 16 · 64)를 `if` 로 다시 적기 |
| 렌더 그래프 이름(패스 · 첨부 · 입출력 · 자원 선언) | `hashed_string` 칸, 스왑체인은 `RenderGraphPassDesc::getSwapchainOutputName()`, 표지는 `view()` · `c_str()` | Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h | `string` 칸, `_resolved*` 사본, 다시 intern, `StringUtil::equals( IgnoreCase )` |
| 셰이더 멤버 형식 | `ShaderVariableInfo` 의 `_scalar` · `_rows` · `_columns`(표시만 `describeType`) | Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h | 형식 이름 글로 가르기 |
| GPU 만들기 · 업로드 결과와 실패 기억 | `RHISubmitResult`(`Accepted` · `Busy` · `Rejected`, `mergeSubmitResults`), `RHIRejectedRequestCache<열쇠>` · `RHIBusyRetry`, 장치를 놓으면 `reset`. 재시도는 `canAttempt` · `consumeRetry` | Engine/Rendering/Graphics/Core/RHIFormat.h | `bool` 결과, 손 재시도 표시, `Rejected` 를 프레임마다 다시 |
| 수면을 누른 물결 | 한 번 고리(발 · 탄 · 강체)는 `SurfaceDeformSubsystem::applyRipple`(CPU), 지나가는 항적 · 거품은 `WaterWakeComponent`(`WaterRippleRenderer` 컴퓨트) | Engine/World/Environment/Surface · Engine/World/Environment/Water | 물 · 키트마다 파동 격자 |
| GPU 버퍼 되읽기에 요청 때 값 짝짓기 | `AsyncBufferReadbackWithMeta<TMeta>` | Engine/Rendering/Graphics/RHI/Transfer/AsyncBufferReadback.h | 손 메타 고리(덮인 칸의 옛 메타와 새 바이트가 짝지어진다) |
| bindless 등록표 칸 값(버퍼 · 텍스처 · CB 구간) | `RHIBindlessResourceEntry`(`RHIBindlessRegistry<…>`), 잠금 · 표는 `RHIBindlessState`. 뷰 핸들 칸은 이 값을 든다(`BindlessResourceRecord` · `UAVEntry`) | Engine/Rendering/Graphics/RHI/Backend/RHIBindlessRegistry.h | 백엔드마다 칸 구조체, `getBindlessOwner` 다시 적기 |
| 엔진 CB 의 bindless 번호 칸 판정 · 키 | `shaderslot::BindlessIndexField::tryParse`(셰이더는 목록 `engine_texture_roles.hlsli` · `engine_structured_buffers.hlsli` 로 편다) | Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h | `endsWith( "Index" )`, 손 `g_<이름>Index` |
| 엔진 상수 버퍼(FrameCB · ViewCB · PassCB)의 칸 — 셰이더 필드 · 열거자 · 드는 버퍼 | 목록 `engine_constants.hlsli` 의 `X( 형식, 이름 )` 한 줄(`EngineConstant` · `shaderslot::kEngineConstants` · `binding.hlsli` 버퍼 몸통이 펴진다) | Content/engine/resource/shaders/shared/binding/engine_constants.hlsli | 버퍼 몸통의 손 필드, 열거자 · 이름 · 버퍼를 따로 적은 표 |
| 셰이더 리소스 선언 → 엔진 구조 버퍼 · 레지스트리 칸 · 슬롯 | `shaderslot::tryGetEngineStructuredBuffer` 의 열거 `EngineStructuredBuffer` 가 열쇠(`FrameResourceRegistry`, `ShaderBindingLayout::find`), 글은 `kEngineStructuredBufferNames`. `registerBuffer` · `getBuffer` | Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h · ShaderBindingLayout.h | `g_` 떼어 키, 이름 문자열 조회 |
| 전역 머티리얼 값(FrameCB `g_MaterialGlobal<이름>`) — 열거자 · 값 칸 · 엔진 상수 · 묶음의 `_global` 칸 | 목록 `engine_constants.hlsli` 의 `SW_MATERIAL_COLLECTION_GLOBALS` · `SW_MATERIAL_SCENE_GLOBALS` 한 줄(`MaterialGlobal` · `MaterialGlobals::_arrValue` · `EngineConstant::MaterialGlobal<이름>` 이 펴지고 프레임 시드가 열거를 돈다. 묶음 값은 데이터가 적는 `MaterialGlobalSlot` 에도 열거자 하나) | Content/engine/resource/shaders/shared/binding/engine_constants.hlsli · Engine/Rendering/Graphics/Material/MaterialGlobals.h | 값마다의 구조체 칸, 값마다의 `setFloat4` 줄, 칸마다의 `switch` 갈래 |
| 엔진 구조 버퍼 — 열거자 · 선언 이름 `g_Sw<이름>` · 칸 · 원소 크기 · PassCB 번호 칸 | 목록 `engine_structured_buffers.hlsli` 의 `X( 이름, 칸, C++ 원소 바이트 )` 한 줄(`EngineStructuredBuffer` · `kEngineStructuredBufferNames` · `kEngineStructuredBufferSlots` · `kGPUStructSizes` 의 줄 · 굽기 검사의 예약 자리 · `binding.hlsli` 의 `g_Sw<이름>Index` 가 펴진다) | Content/engine/resource/shaders/shared/binding/engine_structured_buffers.hlsli | 열거자 · 이름 · 칸 별칭(`k…Buffer`) · 예약 줄 · 크기 줄을 따로 적은 표, 컴파일러가 넣는 번호 칸 매크로 |
| C++ 테스트 · 엔진 · 셰이더가 함께 읽는 식 | 두 언어 공유 헤더(`shading_math.hlsli` `ShadingMath`, `post_grade_math.hlsli` `PostGradeMath`), 테스트는 공유 식을 바로 부른다 | Content/engine/resource/shaders/shared/**/*_math.hlsli | C++ 로 옮겨 적은 함수 · 테스트 기준 사본 |
| 그래픽스 PSO 스테이지 구성 | `RHIGraphicsStageShape`(요청이 한 번 판정, `RHICompiledGraphicsStages` 는 RT 수만)(요청 `RHIGraphicsShaderRequest`) | Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequest.h | 같은 칸 두 벌, 백엔드 재판정 |
| 버퍼 안 한 자리 열쇠(버퍼 + 오프셋) | `RHIBufferOffsetKey` | Engine/Rendering/Graphics/RHI/Resource/RHIBufferSlice.h | 손 열쇠 구조체 |
| 번호 칸(64 초과 가능) 켜짐 표시 · 켜진 칸 돌기 | `RHISlotMask<SlotCount>`(`set` · `reset` · `any` · `forEachSet`), 리소스 칸은 `RHIShaderSlots::Mask` | Engine/Rendering/Graphics/RHI/RHISlotMask.h | `uint64` 마스크 |
| 펜스 지나 놀고 있는 전송 작업 재사용(DX12 · Vulkan) | `RHITransferJobPool<Job>`(잎 뮤텍스, 회수 콜백에서도 `release`) | Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h | 백엔드 빈 목록 · 잠금 |
| 간접 드로우를 내는 길 | `RHIIndirectDrawPathInfo::select` → `RHIIndirectDrawPath` | Engine/Rendering/Graphics/RHI/Backend/RHIIndirectDrawPath.h | 백엔드마다 지원 분기 |
| 패스 종류 → 실행 함수(종류의 줄이 원형 이름 `_executor` 로 고른다) | `PassExecutorRegistration<TContext>`(원형의 .cpp 가 등록 줄 하나로 올린다 — `ViewPassExecutorRegistration` · `FramePassExecutorRegistration`, 조회 `find`) | Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h | 실행기마다 switch · 실행기 안의 원형 표 · 원형마다 실행기 멤버 선언 · 원형이 쓸 일마다 문맥의 전달 함수(실행기의 기록 면은 `PassExecutorBody` 특수화가 벗으로 쓴다) |
| 패스 종류를 가리키는 이름(코드의 리터럴 · XML 의 `_type`) | `RenderPassKindKey` 로 받고 `RenderPassKindInfo::find`(없으면 멈춤) · `tryGet`(데이터 검증)으로 줄을 찾는다. 줄은 데이터(`engine/render/pass_kinds/default.passkinds.xml`)이고 모든 종류는 `RenderPassKindTable::getLoaded( … )._listKind` 를 돈다 | Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h | 패스 종류 열거 · 종류 이름 상수 목록 · 종류 수를 따로 적은 배열 · 코드에 적은 종류 줄 |
| 패스 종류 표의 줄이 이름으로 가리키는 컴퓨트 셰이더 형식(매개변수 표) | `SW_COMPUTE_SHADER( 형식 )`(등록부 `ComputeShaderRegistration`, 형식 헤더의 짝 .cpp) | Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h | 표의 줄에 셰이더 형식의 주소를 적기 |
| 컴퓨트 셰이더가 이름으로 받는 자원(상수 버퍼 · 읽기 버퍼 · UAV) | 셰이더 형식 = 매개변수 칸만 멤버로 둔 구조체(`ComputeShaderConstantBuffer` · `ComputeShaderBuffer` · `ComputeShaderUAV _이름{ "셰이더 선언 이름" }`). 패스는 `ComputeShaderParameters<형식>` 의 칸에 값을 넣고 `apply` 한다. 칸은 그 종류의 번호 형식만 받는다(읽기 칸에 UAV 번호는 컴파일 오류). 자원을 더하면 칸 한 줄이다 | Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h · ComputeShaderParameters.h | 매개변수 서수 열거 + 이름 · 종류 표, `set( 서수, 값 )` 과 종류 단언 |
| 프로브의 베이크 데이터 · 개정 번호 | `BakedProbeData<에셋>`(`reload` · `assignIfFits` · `getRevision`). 에셋 읽기 `loadFromAsset` | Engine/Rendering/Graphics/Lighting/BakedProbeData.h | 컴포넌트 손 데이터 · 검증 |
| 점 · 스폿 거리 감쇠와 0 나눗셈 하한 | `ShadingMath::computeRadiusFalloff` · `kLightFalloffEpsilon`(C++ `shadermath::`) | Content/engine/resource/shaders/shared/surface/shading_math.hlsli | 감쇠 함수 · 최소 거리 사본 |

## 에디터

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 겹치지 않는 이름 | `EditorNaming::makeUnique` | Editor/Base/EditorNaming.h | 번호 붙이기 루프 |
| 코드가 리터럴로 쓰는 데이터 이름(아이콘 · 테마 키)의 컴파일 검사 | `EditorCheckedName<목록>`(`SW_EDITOR_ICON_NAME` · `SW_THEME_COLOR_KEY` · `SW_THEME_METRIC_KEY`). 목록은 configure 가 데이터에서 만든다(`Scripts/generators/config_headers.py` → `sw/config/Editor*.gen.h`) | Editor/Base/Config/EditorCheckedName.h | 데이터와 따로 손으로 적은 이름 목록 |
| 경로 · 이름 입력칸 | `string` 칸 + `EditorWidgets::drawAssetPathField`(`bSubmitOnEnter`) · `drawHintField` · `inputText` · `inputTextWithHint`. 고정 버퍼는 비밀(다시 할당하면 옛 사본이 지워지지 않고 남는다)과 검색어 칸에만 쓴다 | Editor/Shell/Widget/EditorWidgets.h | `fixed_string` 경로 칸(긴 경로 · 끌어 놓기가 잘린다) |
| 칸을 떠날 때 확정하는 글 칸 여럿이 버퍼 하나 | `EditorTextFieldDraft`(`prepare` · `onActivated` · `onDeactivated`) | Editor/Shell/Widget/Model/EditorTextFieldDraft.h | id · 버퍼 하나만(다음 칸 활성이 앞 칸 비활성보다 먼저 와 글이 사라진다) |
| 미리보기 씬의 몸 · 타깃을 프리팹으로 다시 놓기 | `EditorPreviewPrefabSlot`(`commitInputPath` · `requestRespawn` · `resetForNewScene` · `respawn`). 실패는 `NotFound` | Editor/Shell/GUI/Panel/Model/EditorPreviewPrefabSlot.h | 손 경로 · 핸들 · 표지, "몸이 있고 경로 같음" 판정(실패 경로를 프레임마다 재스폰), `destroyGameObject` → 스폰 손 코드 |
| 콘텐츠 · 설정 파일 하나 쓰기 | `AssetWriter{ AssetWriteBaseline }`(고쳐 쓰면 `Captured`: `AssetReadBaseline` 을 읽기 앞에 재고 `acceptRead` · `readText` · `captureLoaded`. 새 산출물만 `None`) | Editor/Base/Asset/AssetWriter.h | 저장 때 기준 새로 재기(바뀐 내용을 덮는다), 저장마다 새 쓰기 문 |
| 여러 파일 한 번에 쓰기(옮기기 · 참조 · 현지화 · 임포트) | `EditorFileTransaction`(`writeFile`, 끝은 `finish( 다 했나 )` 하나). 결과 `Finish` | Editor/Base/Asset/EditorFileTransaction.h | 차례로 쓰고 중간 실패 방치, 손 `prepareOverwrite` · `commit` · `rollback`, 손 `captureWritten` · `isOpen` |
| 씬 오브젝트 편집의 길(기록 · 플레이 사본 · 잠금) | `EditorPlaySessionSubsystem::routeSceneEdit` → `EditorSceneEditRoute`(인스펙터는 `PropertyGridObjectEdit::applyObjectEdit`) | Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h | `allowsSceneEdits()` 거짓 = 플레이 중으로 읽고 기록 없이 변경, bool 로 넘기기 |
| 그래프 노드의 캔버스 id(삭제 · 되돌리기를 넘어 유지) | `EditorGraphNodeIDTable` | Editor/Shell/Widget/Model/EditorNodeGraphRules.h | 배열 번호 + 1 |
| 에셋 대상 에디터 명령 만들기 · 부르기 | `EditorCommandSubsystem::makeAssetTarget` · `executeOnAsset` | Editor/Base/Commands/EditorCommandSubsystem.h | 위젯 층 대상 사본 |
| 미리보기 씬에 피사체 하나 | `editor::spawnPreviewSubject( Scene& )` | Editor/Base/Workspace/EditorSubsystems.h | 패널마다 상수 |
| ImGui 프레임이 이번 · 지난 프레임인가 | `EditorWidgets::isCurrentOrPreviousFrame` | Editor/Shell/Widget/EditorWidgets.h | 손 뺄셈 |

## 개발 · 자동화 · 스크립트

| 일 | 정본 | 자리 | 쓰지 않는 꼴 |
| --- | --- | --- | --- |
| 매니페스트가 없는 공유 라이브러리(Engine 계열 · 호스트 코드 이미지 · 프로그램 모듈)의 이름 명단(출력 폴더 · 낡은 산출물 지우기) | 명단을 적지 않는다 — `sw_read_declared_libraries` 가 `Source/` · `Test/` 의 CMakeLists.txt 에서 선언 줄(`sw_add_engine_library(<이름>` · `sw_add_host_executable(<이름>` · `sw_set_module_bin_output(<이름>)`)을 글로 읽는다(이 구성이 선언하지 않는 것도 읽힌다). 선언 줄에는 이름을 글자로 적는다. 라이브러리를 더하면 그 선언 하나다 | cmake/Modules/Build/ModuleOutputs.cmake | `set(SW_…_NAMES …)` 손 명단 + 타깃 선언, 타깃 목록에서 모으기(구성이 선언하지 않는 이미지를 모른다) |
| 개발 기능 DLL 붙이기 · 해제 | `SW_DEV_FEATURE` + `DevFeatureCleanupList`(`addCleanup` · `release`). 등록부 `DevFeatureRegistrySubsystem` | Dev/Tools/Feature/DevFeatureRegistrySubsystem.h · DevFeatureCleanupList.h | 손 떼기 함수, `ScopedGameFeature`(DevTools 가 못 본다) |
| 자동화 대상 찾기 | `AutomationTarget`, `findComponent` · `findComponentInActiveScene` · `findStartedComponentInActiveScene`, 단계는 `findComponentForStep`(정의 `AutomationComponentWatch.h`) | Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h | 동명 첫째 고르기, 손 `find` 함수(`getComponent`) |
| 개발 명령 결과 | `DevCommandResult`(`DevCommandReply::ok` · `okFormat` · `okOrFailure` · `okOrFailureFormat`, `DevCommandFailure::make` · `invalidArguments` · `makeFormat`), 덧붙여 짓는 답은 `ok()` 에 `append` · `appendFormat` | Dev/Engine/System/Console/DevCommandRegistrySubsystem.h | 실패를 `ok` 에, `expected<string, …>`, 따로 `StringBuilder` |
| 개발 명령 인자 수 | 등록 줄의 사용법 글(`DevCommandArgumentCounts`), `run` 이 본다. 값에 따라 달라지는 수만 본문. 등록부 `DevCommandRegistrySubsystem` | Dev/Engine/System/Console/DevCommandRegistrySubsystem.h | 본문 `size()` 검사 · `"usage: …"`, 최소 · 최대 칸 |
| 개발 명령 인자 읽기 | `readIntArgument` · `readInt64Argument` · `readFloatArgument`(양 끝 포함) · `readPositiveFloatArgument` · `readCountArgument` · `readDiskPathArgument` · `readAssetArgument` · `readOptionalBoolArgument`. 모두 `DevCommandRegistrySubsystem` 의 함수 | Dev/Engine/System/Console/DevCommandRegistrySubsystem.h | 손 `parseInt` + 범위 검사 |
| 접두사 + 이름 프로파일 구간 등록 | `FrameProfilerSubsystem::registerNamedScopeSite`(`registerEngineNamedScope` · `ScopedEditorProfile::registerNamedScope`) | Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h | 손 `registerScopeSite` |
| 프레임 프로파일러 켜기 | `FrameProfilerEnableRequest` | Engine/Diagnostics/Profiling/FrameProfilerEnableRequest.h | 켜기 칸 공유 |
| 프로파일 구간의 통계 그룹 · 장치 | `ProfileStatGroup`(`SW_DEFINE_PROFILE_STAT_GROUP`, `findScopeGroup`), `ProfileDevice`(`getScopeDevice`). 받는 곳 `registerScope` | Engine/Diagnostics/Profiling/ProfileStatGroup.h | 이름 앞머리(`GPU.`)로 가르기, 열거 + switch |
| 스크립트 결과 캐시 | 외부 도구 산출물은 `ResultCache`, 린트 파일별 결과는 `ResultStore`, 커밋 훅의 색인 사실은 `open_facts`. 합치면 느리다(작은 파일 다수는 Defender 비용, 색인은 일부만 읽어야 함). 린트 규칙 `inspect` 결과가 `ResultStore` 몫 | Scripts/common/file_store.py · Scripts/common/repo_index.py | 손 pickle · JSON 캐시, 린트 결과를 키 파일로 |
| configure 때 "정규식 맞는 줄이 있는 파일" 고르기 | `sw_filter_files_with_line`(목록을 한 번에), 규칙은 `project_constants.py` + `cmake_tables.py` 의 `RULES` | cmake/Modules/Build/SourceLineScan.cmake | 파일마다 `file(STRINGS … REGEX)` |
| CMake 에서 바뀐 때만 파일 쓰기 · 줄 목록 쓰기 | `sw_write_file_if_changed` · `sw_write_lines_if_changed`(목록 파일 · 응답 파일 · 생성 triplet) | cmake/Modules/Config/CMakeUtility.cmake | `string(REPLACE ";" "\n" …)` 뒤 손으로 쓰기, 파일마다 둔 쓰기 래퍼 |
| 수 전역 변수(int32 · float32)의 범위 | `SW_GLOBAL_VARIABLE_RANGE` · `SW_TEST_GLOBAL_VARIABLE_RANGE`(참조는 `SW_EXTERN_GLOBAL_VARIABLE_RANGE` · `SW_EXTERN_TEST_GLOBAL_VARIABLE_RANGE`), 쓰기는 `GlobalRangedValue<T>::trySet`. "끔" 값(0 · -1)은 범위에 넣는다. 범위 형식 `GlobalVariableRange`, `setValue` 도 범위 밖을 거절 | Core/GlobalVariable/GlobalVariableManager.h | 읽는 곳 `clamp`, 범위 변수 대입 · `SW_EXTERN_GLOBAL_VARIABLE` |
| 내비 비동기 경로 질의 확인 · 떠돌기 설정 | `NavAsyncPathTestState`, `NavWanderSettings`(`request` · `takeResult` · `cancel`) | Game/Samples/Hub/Dev/ScenarioTest/NavWanderComponent.h | 컴포넌트마다 질의 표, 전용 스포너(대신 `-gv_stressTestPrefab`) |
| 테스트: 결정적 실행 정책 바꿨다 되돌리기 | `test::ScopedDeterministicRunPolicy` | Test/Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h | 손 저장 · 복원(`SW_REQUIRE_*` 가 끊으면 안 되돌아간다) |
| 테스트: 비공개 리플렉션 칸 읽고 쓰기 | `test::ReflectedFieldRead`([Testing](Testing.md), .cpp 전용 형식은 `getTypeInfo()`). `read` · `readReference` · `write` · `edit`, `StaticType()` 을 못 부를 때 | Test/Unit/Foundation/Reflection/ReflectedFieldRead.h | `requireCodeProperty` + `getValuePointer` |
| 테스트: 데이터 형식(XML · JSON) 왕복 | `FormatRoundTripTestUtil`(`expectXMLSurvivesRewrite` · `expectJSONSurvivesRewrite`) | Test/Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h | 손 칸 비교 |
| 테스트: 상태 바이트 왕복 · 결정성 | `StateBytesTestUtil`(`roundTrips` · `readFrom` · `isSame` · `isDeterministic`), 깨진 바이트만 손 `Archive` | Test/Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h | 손 왕복(`writeState` → `readState`) |
| 테스트: 물리 상자 강체 · 프레임 돌리기 | `test::PhysicsTestBodies`(`addBox` · `addBox2D` · `runFrames`) | Test/Unit/Engine/World/Physics/Component/PhysicsTestBodies.h | 손 루프 · 1/60 |
| 테스트: RTS 유닛 카탈로그 · 월드 | `test::RTSTestWorld`(`loadUnits` · `runTicks`) | Test/Unit/Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSTestWorld.h | 손 `<Rules>` · `update` 루프 |

## 만들지 않은 공용 형식

같은 일처럼 보여도 하나로 합치지 않기로 한 것이다. 다시 합치자는 제안은 이 줄의 근거를 먼저 반박한다.

| 합치지 않은 것 | 근거 |
| --- | --- |
| 서브시스템 범위 기반(`EditorSubsystem` · `ISceneSubsystem` · `GameInstanceSubsystem`)을 템플릿 하나로 | 범위마다 가상 계약(`resetToFreshEditor` · 씬 틱 · `kSimulationState`)이 달라 묶어도 형식이 남는다. 찾기는 이미 `findSubsystemFrom<T>` 하나 |
| 씬 서브시스템 `onSceneCleared` 의 빈 기본값 | 있으면 비우기를 잊어도 컴파일되어 앞 씬 상태가 샌다 |
| 키트 프로토콜 등록 항목 `kOnlineEntry`(11 개)의 매크로 · 생성 | 정의는 모듈 이미지 하나에만(`DuplicateNamePolicy::Fatal`)이라 매크로는 손 줄 둘을 바꿀 뿐이고 `create_online_kit` 가 이미 만든다 `OnlineProtocolService` · `OnlineProtocolClient` 가 `TProtocol::kOnlineEntry` 로 찾는다 |
| 구현 하나인 Dev 인터페이스(`IAutomationRuntime` · `IAutomationLogCounter` · `IAutomationStepContext` · `IShaderCookProvider` · `IDevToolsClientSubsystem` · `IDevConsoleView`)의 구체화 | DLL 경계를 넘고 구현이 위쪽이라 아래 층이 위 층을 include 하게 된다 |
| `ObserverSlot` 과 `DelegateSlot` · `SubscriptionList` · `RegistrationSlot` | `ObserverSlot` 은 층 0 상수 초기화 · 잠금 없는 읽기 · `rebind` 우선이고, `RegistrationSlot` 은 둘째 등록을 거절(`getDevRequired`)한다. 합치면 층이나 계약을 잃는다 |
| `DelegateSlot` 과 `MulticastDelegate` | 칸은 주인 하나를 단언한다. 합치면 둘째 주인이 말없이 함께 붙어 덮던 결함이 "둘 다 불린다" 로 바뀔 뿐 막히지 않는다 |
| 등록 줄의 본문 함수 칸(`DevCommandRegistration::_pBoundFunc` · `AutomationWatchRegistration::_pBoundFunction` + `_pContext`)의 `Delegate` 화 | 줄은 `constexpr` 리터럴 값인데 `Delegate` 는 비리터럴이라 동적 초기화 · 소멸 차례 문제가 생긴다 |
| 강형 `FileID` · `WideFileID` | 씬 노드 `_fileID` 한 칸에 둘이 함께 들어 형식으로 가를 수 없고 합쳐도 읽는 개념이 줄지 않는다. 상한은 `SceneDocument::kMaxLocalFileID` · `validateFileIDs`. 섞지 말 번호가 생기면 `TypedID` |
| RHI 필수 · 선택 기능 표(`RHIRequiredFeature`) | 숫자 하한은 `RHIDeviceLimits::findBelowFloor` 하나. 나머지는 API 마다 조회가 달라 표를 둬도 코드가 남는다. 정책은 "경고 + `RHIInitResult::DriverUnsupported`"(`IRHIDevice::getInitResult`) |
| 상태 바이트 레이아웃 선언 | 정본은 `StateIO` 이고 복원은 읽은 뒤 짝지어 입힌다. 남은 손 코덱은 Jolt 몫 하나(`statePair` 예외 표에 까닭). 세이브는 `captureSaveState` · `readSaveState` · `writeSaveState`, 봉투 `GameStateSnapshot`, 리플레이는 `writeSimulationState` · `restoreSimulationState`. Jolt 몫은 `JoltPhysicsScene` · `PhysicsContactTracker`(`StateRecorder`) |
| 정렬 벡터를 `sw::map` · `sw::set` 으로 옮기지 않은 넷(`NetSlotTable::_listLiveSlot` · `NetObjectTableSubsystem::_listScene` · `ListSelection::_listIndex` · `HousingLayout::_listPlacement`) | 위치 색인 · 제자리 거르기 · 목록째 교체에 기대 옮길 수 없다. 까닭은 각 칸 주석. `NetEndpoint::sendTo` 는 위치를 세고 `HousingLayout` 은 `tryInsert` 로만 끼운다 |
| WebGPU 콜백 userdata 등록표 | 쓰는 곳이 WebGPU 두 파일뿐. 판정 정본은 `RHITransferTicket` · `RHITransferSerials::classify`, 세대 핸들은 `SlotHandleTable` |
