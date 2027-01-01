# AssetLoading

에셋 경로 · 신원, 에셋 읽는 입구, 데이터 파일 칸 읽기의 규칙. 상속 · 조건 · 입력 맵 묶음은 [DataInheritance](DataInheritance.md).

## 경로 · 에셋 신원 (R1 ~ R9)

코드 주석이 `(R2)` 처럼 이 번호를 가리킨다.

| 규칙 | 뜻 |
|---|---|
| R1 OS 경계 하나 | 파일 · 폴더 · 라이브러리 · 환경 변수 · 실행 파일 OS 호출은 `PlatformFileUtil`(과 짝)만. `std::filesystem` 금지(린트 `conventions` 강제) |
| R2 디스크 I/O 는 절대 경로만 | `FileUtil` · `PlatformFileUtil` I/O 는 절대 경로만(상대 · `C:foo` 는 오류) |
| R3 에셋은 에셋 경로만 | 에셋 id 를 도메인과 그 아래로 가르는 곳은 `AssetPaths`(`parseDomain` · `findUnderDomain`) 하나다. 부르는 쪽이 문자열에서 도메인을 추측하지 않는다 |
| R4 쓰기는 FileUtil | `AssetPaths` · `AssetIO` 는 읽기와 경로 풀기만 |
| R5 상대 → 절대는 경계에서 한 번 | 명령줄 · 설정 · 콘솔 · 시나리오 값은 들어오는 자리에서 `ProcessRoots`(기동 때 고정) 기준으로 한 번. 실행 중 작업 폴더는 읽지 않는다 |
| R6 폴백 없음 | 필요한 값이 없으면 오류로 멈춘다 |
| R7 확인과 실행은 같은 해석 | 있는지 묻는 쪽과 읽고 쓰는 쪽이 같은 함수로 푼다 |
| R8 같은 일은 하나 | 같은 판정 · 정규화 · 표 · 파서는 하나. 답을 아는 쪽이 값을 넘긴다 |
| R9 구성 차이는 크기대로 | [CppStyle](CppStyle.md) "Build configuration switches" |

- 디스크 입구는 `AbsolutePath`(`tryMake` · `tryResolve`, `FileUtil::toDiskPath`)로 받는다. `PathUtil::isAbsolutePath` 는 `C:foo` 도 절대로 본다.
- 루트는 `ProcessRoots`(실행 산출물 `Logs` · `Crashes` · `Screenshots` · `BugReports` · `Automation` 등 · `Cache` 다시 만드는 캐시 · `State` 잃으면 안 되는 상태, 폴더 이름 리터럴 · 작업 폴더 의존 금지), 사용자 폴더는 `UserDataPath`. 소스 트리의 `Cache` · `State` 는 `build/` 아래라, 새로 지을 때 `build/` 를 통째로 지우지 말고 `build/<프리셋>` 만 지운다.
- 명령줄 디스크 경로는 `CommandLineDiskPath`, 개발 명령은 `readDiskPathArgument`.
- 런타임 게임 코드는 디스크 경로 · `Content/` 의 `FileUtil` 읽기를 쓰지 않는다(`AssetIO` · 에셋 캐시). 데이터로 정한 경로는 `DataPath`.

## 에셋 읽기 입구

- **종류 등록**은 `SW_ASSET_TYPE( id, 정의.withSuffixPathRule().withLoader( AssetTypeLoader::of<T>( 메모리 태그 ) ) )` 한 줄(`withSuffixPathRule` 은 접미사로 가르는 카탈로그를 카탈로그 편집기 · 맵 검사에 올린다. 전용 창이 모든 칸을 고치는 종류만 뺀다 — 스킬 트리처럼 일부 칸만 고치면 건다), 공유 캐시는 `SW_SHARED_ASSET_CACHE`(Engine) · `SW_MODULE_SHARED_ASSET_CACHE`(모듈) 한 줄. 검증 전용 로더를 두지 않는다(스키마 테스트도 진짜 로더를 부른다).
- `request( 경로 )` 는 핸들, `load( 경로 )` 는 `SharedAssetRef<T>`. `XMLCatalog` 에 감싸개를 두지 않는다. 다시 읽은 횟수는 `AssetReloadWatch<T>` 로만 본다(`_seen…ReloadCount` 칸 금지).
- 새 에셋 캐시의 `reload` 는 `ReloadResult` 를 돌려준다(`void` 는 등록이 컴파일되지 않는다 — 강제). 실패하면 옛 판을 둔다. 진행 중 세션 · 워커 일감은 `shared_ptr<const T>`(`.snapshot()`)로 쥐고, 지어 둔 것은 `AssetReloadWatch` 로 다시 짓는다.
- **사본을 만들지 않는다.** `loadFromAsset` 은 비공개. 게임 범위 서비스는 `GameInstance::loadRequiredCatalog`, 테스트 · 미리 보기는 `loadFromDetachedText`, 쿠커가 읽는 형식만 `loadCopyFromAsset`. 사본이 맞는 것은 기동 때 서비스 상태로 옮기는 엔진 설정, 쓰는 쪽이 고치는 입력(`InputMap` · `NavMeshAsset`), 도구 입력뿐이다.
- 공유 객체는 `const`. 실행 상태가 섞인 카탈로그는 정의와 실행으로 나눈다(`BehaviorTree` · `BehaviorTreeRunner`).
- **플레이 중에는 게임 스레드에서 파일을 읽지 않는다.** 읽을 것은 `AssetRef` · `DataPath` 칸으로 적어 씬 · 셀 · 기능의 미리 읽기(`SceneContentPreload`)가 붙들게 하고(붙들려면 그 종류가 `SW_SHARED_ASSET_CACHE` 다), 이름으로 고르는 것은 시작 때 읽거나 `request` 한다. 어기면 개발 빌드가 `AssetLoad.SyncReadInGameplay`(결정적 실행은 `…InDeterministicRun` 정보)로 경로를 알린다. `FileUtil` · `MappedFile` 로 바로 읽는 길도 잡힌다. **플레이 중에 읽어도 되지만 비동기로만 읽는다**(사용자 결정 2026-12-31): 미리 읽지 못한 것은 `request` 하고 준비될 때까지 기본 에셋으로 두었다가 갈아 끼운다(언리얼 비동기 로드 + 기본 머티리얼). 경고를 경로마다 때우지 말고 게임 스레드가 기다리는 풀기를 비동기 풀기로 바꾼다. 의존(메시 → 머티리얼 → 텍스처 · 설정 xml)은 요청이 함께 싣는다. 참조로 따라갈 수 없는 의존은 가진 에셋의 로더가 같은 워커에서 읽어 쥔다: 이름으로 트는 클립은 애니메이션 셋이, 곁 파일(본 LOD · 미러 표)은 스켈레톤이 쥔다. 화면이 가려진 구간만 `ScopedSyncReadAllowance` 를 멤버로 쥔다 — 호출처마다 달지 않는다. 종류를 공유 캐시로 올리면 에디터 종류 줄에 `AssetReloadRoute::sharedCache` 도 건다.
- **에셋은 id 로 읽는다**(`ReflectedXMLFile::loadAsset` · `DataDocumentUtil::parseAssetRoot` · `DataDocumentUtil::loadAsset` · `loadAssetAs` · `parseAssetText`). 읽은 글을 id 없이 글 입구로 넘기면 린트 `code-patterns` `assetEntrance` 가 막는다.
- **다른 에셋을 가리키는 칸은 `AssetRef<T>`**: 스스로 읽지 않고, 접미사가 다르면 로드 오류, 칸이 만들어지는 곳에서 `T` 는 완전해야 한다. 종류 없는 파일 · 폴더는 `DataPath`. 한 칸이 두 종류를 가리키면 칸을 나눈다(글 칸에 `AssetPath` · `AssetType` 을 다는 것은 파서 오류). 경로 칸은 리플렉션 선언에서만 온다(생성 목록 `build/Cache/AssetReferenceFields.generated.json`, 빌드가 만들고 커밋하지 않는다. 낡음은 `--check-asset-refs`).
- **쿠킹은 닿는 것만 담는다**(`PackReachability`). 코드가 경로를 조립해 읽는 파일은 뿌리(`_cookRules` · `<RequiredData>` · `AssetCookRoot`)나 곁 파일(`AssetCompanionRule`)로 선언한다. 안 하면 배포에서 빠진다.
- 에셋 정체성은 GUID(글 칸은 `guid:`), 내용 변경은 내용 해시이고 한 값에 두지 않는다. 형식 판 올림으로 GUID 를 넣지 않는다(`asset-ids --fix` 가 쓴다). 사람은 `.meta` 를 만지지 않는다. 글 에셋 · 원본 · 생성물의 GUID 는 모두 곁 `<파일>.meta` 하나에 있어 파일을 다시 써도 남고, 새 파일에 GUID 를 주는 쓰기 입구는 `AssetIdentityRules::writeAssetText` 다. 옮기기 · 지우기는 [FolderLayout](FolderLayout.md) "콘텐츠".
- **곁 `.meta` 가 있는 에셋은 `guid:<32자>` 로만 가리킨다**(경로 칸 `AssetRef` · `DataPath` 와 글 칸, `check-content` 강제. 경로로 적은 참조는 `py -3 -m Scripts asset-ids --rewrite-references` 가 고쳐 쓴다). 경로로 적는 예외는 넷이다.
  - 임포트 산출물(곁 `.meta` 없음, `AssetIdentity.json` 의 `_listOutputSuffix`): 정본은 원본 GUID 와 산출물 이름에서 나오는 결정적 id(원본 `.meta` 의 `_listOutput` 줄)다. 에디터는 그 id 를 `guid:` 로 저장하고, 손 데이터는 경로로 적어도 된다. 끊어진 경로는 린트가 막는다.
  - CMake 인자(`AssetReferenceFields.json` 의 `_listCMakeArgument`): 값이 명령줄 글 그대로다.
  - 엔진 설정(`Config/Engine` · `Config/Platform`): 에셋 색인보다 먼저 읽는다.
  - 폴더, 작업 사본(`scratch/…`), 쓰는 자리 칸(`PROPERTY( WriteTarget )`): 정체성이 없다.
- **글 칸**(`AssetReferenceFields.json` 의 `_listTagAttribute` — 시나리오 `Launch.value` · `Variable.value` · `DevCommand.line` · `ExpectLog.contains` · 감시 값의 `target` · `key` · `EditorText.value`, 지역 `_value` · `_do`, 기믹 노드 `_params`, 머티리얼 그래프 `MaterialGraphValue._value`)은 형식이 없는 글이라 `guid:` 를 받는 쪽이 푼다. 에셋을 받는 전역 변수는 `GlobalAssetPath`(`getPath`), 개발 명령 인자는 `DevCommandRegistrySubsystem::readAssetArgument`, 감시 값의 대상 · 키와 로그 글 · `EditorText` 는 `AssetIndex::readReferenceText` · `AssetReferenceFields::expandReferenceTexts` 로 읽는다. 기믹 노드의 에셋 매개변수는 `GimmickParamType::Asset`(대상 종류 `_pAssetType` 필수, 읽기는 `Gimmick::getParamAsset`), 머티리얼 그래프 설정은 형식 `asset` 으로 선언한다. `String` 으로 두면 창이 경로를 적고 종류를 검사하지 않는다. 참조 검사 · 쿠킹은 글 칸의 `guid:` 낱말도 참조로 따라가므로, 실행 중에 생기는 사본의 식별자를 글로 찾는 줄(`asset.expectScratchContains`)은 `guid:` 머리 없이 32 자만 적는다. 에셋을 글 칸으로 받는 새 단계 · 감시 값은 그 `<요소>.<속성>` 을 `_listTagAttribute` 에 올린다(없으면 린트 · 검사 · 쿠킹이 그 참조를 못 본다).

- **배포 팩 폴더에 평문 메타 파일을 두지 않는다**(사용자 결정 2026-12-18). 팩 폴더는 `engine/` · `common/` · `game/` · `dlc/` · `dev/`(도메인 첫 마디. `dev/` 는 자동화 전용이라 배포 패키지에 넣지 않는다)와 `chunks/`(씬을 열 때 올리는 팩)로 나눈다(`PackFolderLayout`). 패키지에는 `.pack` 과 빌드 기록 `base.packbuild` 만 담고, 청크 목록과 그 분리 서명은 도메인 기본 팩 안의 항목이다. 패치 목록(`.packpatch`)과 빌드 기록은 팩 밖 바이너리다(패치 목록은 그 팩의 서명을 담고, 빌드 기록은 모든 기본 팩에서 나온다).

## 데이터 파일 읽기

- **로더는 칸을 `PROPERTY` 구조체로만 읽는다**(사용자 결정 2026-12-25, 예외 없음). 입구는 XML 이 `XMLFields::readProperties<TDef>`, JSON 이 `JSONFields::readText<TDef>`(글) · `readAsset<TDef>`(에셋) · `readListText<TDef>`(줄 목록)이다. 루트는 `XMLCatalogLoader`(`readInDocumentOrder` · `readInTableOrder`) · `DataDocumentUtil::loadRootOrWarn`, 곡선은 `CurveDef` 칸을 읽어 `rebuildCurve` 로 세운다. 직렬화는 `XMLSerializer` · `JSONSerializer` · `BinarySerializer` 를 리플렉션으로 쓰고, Serialization 밖에서 pugixml · JSON 라이브러리를 부르지 않는다. 형식이 데이터를 표현하지 못하면 손 읽기를 더하지 않고 리플렉션을 넓히거나 데이터의 글 문법을 칸으로 바꾼다. 쓰는 쪽도 읽는 형식에 담아 `XMLFields::writeProperties` · `JSONFields::writeProperties`(지금 값 위에 겹쳐 읽는 형식은 `writeEveryField`)로 쓰고 키 이름을 글자로 다시 적지 않는다.
- **로더와 가공 코드는 폴더로 가른다.** 값을 손으로 읽는 도우미(`XMLNode` 의 속성 · 글 읽기, `XMLReadUtil`, `JSONValue`)는 문서를 고쳐 쓰는 코드의 것이고, 그 코드는 경로 마디가 `Serialization` · `Editor` 이거나 `Source/Dev/Tools/` 아래에 둔다. 그 밖의 파일이 부르면 린트 `code-patterns` 의 `loaderHandReads` 가 막는다. 예외 표는 없다. 바깥 표준 형식(glTF · VRM · JWT · 영수증 · 트레이스)의 해석기는 `JSONDocument{ TextCase::Exact }` 로 연다(키의 대소문자가 뜻인 문서라 엔진 데이터의 너그러운 이름 비교를 쓰지 않는다). 엔진 데이터를 이것으로 열지 않는다. 에디터의 XML 편집은 바뀐 칸만 직렬화기로 덮어써 주석을 지킨다.
- 칸으로 적는 법:

  | 데이터의 꼴 | 칸 |
  | --- | --- |
  | 속성 하나에 적는 목록 | `vector` · 고정 배열. 값 하나로 적을 수 있는 원소(글 · 수 · 이름 · 열거 · 칸 하나인 구조체)만이다. 구분자는 `XMLReadUtil::kListSeparators` 하나, 벡터 원소는 성분 수만큼의 낱말이고 `;` 가 원소의 끝이다(`0 0; 1 0`) |
  | 칸이 둘 이상인 구조체 · 그 목록 · 능력치(`StatBlock`) | 표시 없이 자식 원소다. 목록은 감싼 원소 안의 줄(줄 이름은 `ItemElement`)이고, 부모 바로 아래에 되풀이하면 `XMLForm = Repeated` 를 단다. 글 · 수 목록을 원소로 적을 때만 `ChildElement`. 비면 안 되는 목록은 `NonEmpty` |
  | 여러 정의가 함께 쓰는 줄 묶음(`ItemStackList`) | 묶음 구조체의 칸은 이름 없는 `XMLForm = Repeated` 목록 하나다. 정의는 칸 이름으로 줄 이름을 정한다(`PROPERTY( Name = "In" ) ItemStackList _inputs` → `<In …/><In …/>`). 정렬 · 합치기 · 파생 값은 그 형식의 `SW_SERIALIZE_POST_READ` 가 한다 |
  | 읽은 뒤 다른 형식으로 바꾸거나 정의끼리 대조할 줄(원장 자산 · 컴파일할 조건식 · 확률 줄) | 줄 구조체 목록을 `Repeated` 칸으로 읽고, 카탈로그가 읽은 목록을 돌며 바꾸고 검사한다. 원소를 노드에서 다시 찾지 않는다 |
  | 칸이 아니라 카탈로그 함수가 읽는 원소의 이름 | 카탈로그의 공개 상수(`QuestCatalog::kQuestElement`) 하나를 로더와 편집 모델이 함께 쓴다. 칸이면 편집 모델은 `getFieldAttributeName( &TDef::_field )` 로 얻는다 |
  | 원소의 본문 글 | `XMLForm = Text`(글 하나나 수 목록) |
  | 이름을 데이터가 정하는 속성 · 키 | `ExtraAttributeList<T>`(원소의 첫 칸이 이름, 둘째 칸이 값). 종류 키로 형식을 고른 뒤 `readNamedValues<TDef>` 로 그 형식에 읽는다 |
  | JSON 의 이름 → 객체 표, 없을 수 있는 객체 | `map<string, TDef>` · `optional<TDef>`. 다른 읽기에 넘길 JSON 원문은 `RawJSONText` |
  | 적었는지가 뜻인 칸 | `optional<T>`. 실행 형식을 그대로 읽는 곳만 `PropertyWrittenSet` |
  | 한 원소를 구조체 둘이 읽음 | 서로의 `XMLFields::isFieldName<TOther>` 를 `pfnOtherSchema` 로 넘긴다 |
  | 칸이 아닌 자식 원소를 부르는 쪽이 이어 읽음 | `pfnOtherChild` 로 `&XMLFields::isChildReadByCaller` 를 넘기고, 이어 읽는 쪽이 모르는 이름을 알린다. 넘기지 않으면 칸이 아닌 자식은 모두 오류(`Xml.UnknownElement`)다 |
  | 되풀이하는 줄(`XMLForm = Repeated`)이 하나씩만 있어야 하는 id · 이름 | 줄 형식의 그 칸에 `InheritKey`. 겹치면 읽기 오류(`XMLFields.RepeatedKey`)라 카탈로그가 다시 검사하지 않는다 |

- 새 XML 형식은 견본 한 줄을 `TestXMLFormatRoundTrip.cpp` 의 표에 더한다(읽고 쓴 꼴이 견본과 같고 다시 읽은 값이 같다). JSON 형식과 엔진 밖 모듈의 형식은 그 모듈의 테스트에서 `FormatRoundTripTestUtil` 에 모든 칸을 적은 견본을 넘긴다. 설정 표가 서기 전에 엔진 설정이 필요하면 `BakedEngineConfig::readSection<T>` 로 그 섹션만 읽는다.
- 실행 상태 저장 · 복원(세이브 몫 · 리플레이 키 · 되감기 키 포함)은 값 형식의 `SW_DECLARE_STATE_IO()` + `serializeState( StateIO& io )` 하나다. 이름과 상관없이 상태 바이트 함수가 칸을 손으로 맞추면 린트 `code-patterns` `statePair` 가 막는다.
- **카탈로그 참조 엄격도**: 같은 파일 필수 id 연결은 로드 · 쿠킹 실패, 다른 팩 · 코드가 채울 연결은 `optional="true"` 경고, 코드 등록 이름 오류는 로드 실패, 다른 파일 카탈로그 연결은 둘을 쥐는 쪽이 시작 때 검사, 원소 자기 칸 오류는 그 원소 제외. 참조 검사는 `Content/engine/resource/settings/data_catalog_references.xml` 의 `<Reference>` 줄 한 벌이다(카탈로그마다 `find( id ) == nullptr` 루프 금지). 카탈로그 항목을 가리키는 칸은 행동의 칸 구조체(`SW_GAME_ACTION`)에서도 `CatalogKey<EntryDef>` 로 선언하면 끝이다(쿠커가 볼 줄은 빌드가 선언과 카탈로그 읽기 코드에서 만든다 — `Scripts/generators/catalog_key_table.py`. 따라가지 못하는 읽기 꼴은 빌드가 자리를 대고 멈춘다).
