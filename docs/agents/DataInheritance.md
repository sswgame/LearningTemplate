# DataInheritance

데이터 파일 상속의 규칙. 상속은 루트에 `_base="<에셋 id>"`(카탈로그 항목은 `_base="<id>"`)를 적고 다른 칸만 쓴다 — 형식마다 합치기 코드를 쓰지 않는다(리플렉션 형식 `PROPERTY( InheritKey )`, 손 XML 형식은 스키마, 카탈로그는 설정 표 한 줄). 모든 에셋 글은 `AssetComposer::compose` 한 길(부모 → 조건 → 덮어쓰기 층)을 지나고 런타임은 쿠킹이 펼친 결과만 읽는다. 경로 · 에셋 읽기 · 데이터 칸 읽기는 [AssetLoading](AssetLoading.md).

## 파일에 적는 법

| 자리 | 규칙 |
|---|---|
| 속성 | 자식이 적은 것만 덮는다(빈 값 `attr=""` 도 적은 것) |
| 구조체 칸 | 안으로 들어가 같은 규칙. 두 번 적으면 오류(`FieldRepeated`) |
| 열쇠 있는 목록 | 원소의 `InheritKey` 칸으로 합친다: 작업 없음 = 있으면 합치고 없으면 끝에 더함, `_op="Replace"` · `_op="Remove"`(없는 열쇠는 오류), `_before="X"` · `_after="X"`(둘 다 적으면 오류). 위에서 아래로 차례로 얹는다 |
| 열쇠가 글인 목록(`kTextKey` — 머티리얼 `_alwaysDefines`. 리플렉션 글 목록은 `PROPERTY( InheritKey )`, 파이프라인 `_listPermutation` · `_listRenderFeatureRef`) | 글 하나씩 더하고 `<item _op="Remove">글</item>` 로 지운다 |
| 열쇠 없는 목록 · 글 값 | 자식이 적으면 통째로 바뀐다. 빈 원소(`<_listInput />`)는 비운다 |

- 순환 · 없는 부모 · 형식이 다른 부모 · 깊이 초과(`_dataInheritanceMaxDepth`)는 로드 실패 — 로드 강제. 부모 없이 자식 칸만으로 읽지 않는다.
- 열쇠를 잘못 적으면 새 원소가 더해진다 — 빈 칸은 그 형식의 검증이 잡으니 새 형식은 검증을 꼭 둔다.

## 새 형식을 올리는 법

1. `SW_ASSET_TYPE` 한 줄([AssetLoading](AssetLoading.md) "에셋 읽기 입구"). 다른 에셋을 가리키는 칸은 `AssetRef<T>`.
2. 리플렉션 형식: 목록 원소의 이름 칸에 `PROPERTY( InheritKey )`(본보기 `RenderGraphPassDesc`). 적을 곳은 이 하나다 — 팩 쿠커는 게임 코드를 링크하지 않고 올리는 모듈이 대상마다 달라 게임 리플렉션에 기대지 못하므로 빌드가 `Source/` 의 선언에서 규칙 표를 만든다(`Scripts/generators/inheritance_rule_table.py`). 이름이 같은 두 형식의 규칙이 다르면 빌드가 멈추고(문서 루트는 형식 이름 하나다), 표가 리플렉션과 다르면 `AssetComposerTest.DeclaredRulesMatchReflection` 이 진다.
3. Engine 손 XML 형식: `SW_DATA_INHERITANCE_SCHEMA` + `AssetComposer::compose`(본보기 `MaterialXML::makeInheritanceSchema`). 게임 · 키트 · DevTools 의 손 형식은 올릴 길이 없다(등록은 Engine 모듈만, `SW_GAME_AUTO_REGISTER_MODULE` 단언) — 리플렉션 형식으로 만든다.
4. 칸 덮어쓰기로 안 풀리는(차이가 쌓이는) Engine 형식만 같은 매크로에 합치기 함수(`DataInheritance::MergeFunction`)를 넘긴다.
5. 카탈로그는 `Content/engine/resource/settings/data_catalog_inheritance.xml` 에 `<Entry name key>` 한 줄. 읽는 코드는 고치지 않는다.
6. 조건 · 동작은 등록된 어휘를 쓴다("행동 어휘"). 칸을 더하면 실행이 읽고 시나리오가 효과를 확인한다. 읽히지 않는 칸은 넣지 않는다.
7. 핫 리로드가 있는 종류는 `_base` 칸을 `AssetReferenceUse::InlinedAtLoad` 로 둔다(`EditorAssetIndex::planDependents` 가 자식을 다시 읽는다).

## 저장

- **부모와의 차이로 쓴다** — 펼친 한 벌을 쓰면 `_base` 가 끊긴다. 리플렉션 형식 `ReflectedXMLFile::saveDescAsChild` · `saveDesc`, 손 형식 `AssetSaveUtil::saveDelta`, 카탈로그 `DataCatalogInheritance::tryMakeFileDelta` + `validateDeltaReadsBack`. 차이로 적을 수 없는 편집은 오류이고 부모 없는 한 벌로 쓰는 대체는 두지 않는다.
- 새 형식의 저장은 `FileUtil::writeFile` 이 아니라 `AssetSaveUtil::saveText` 를 쓴다 — 조건(`_when`)을 지킨다.
- 부모(없으면 형식 기본값)와 같은 칸은 쓰지 않는다(칸마다 적는 표시는 없다). 필수 · 열쇠 · 접근자 칸과 값이 있는 `optional` 은 같아도 쓴다. 살아 있는 객체 위에 읽을 글은 `XMLSerializer::serialize` 의 기본(모든 칸)으로 만든다. **코드에서 기본값을 바꾸면 그 칸을 적지 않은 모든 데이터가 바뀐다** — 바뀌면 안 되는 값은 데이터에 적는다. 이름 · 경로 칸의 C++ 문자열 기본값은 `PROPERTY( Required )` 이거나 헤더 초기값 + `PROPERTY( DefaultName )`(리플렉션 파서 강제).
- 층을 얹어 읽은 에셋은 원본 자리에 쓰지 않는다(`AssetLayer.SaveWouldBake`).

## 쿠킹

- 팩 쿠커는 `_base` 파일을 펼친 한 벌로 담는다. 쿠킹본에 `_base` 가 남으면 오류(`DataInheritance.NotFlattened`). 부모는 `AssetIO` 로 읽어 쿠킹 입력이 된다 — 의존 목록을 따로 적지 않는다.

## 조건(`_when`) · 덮어쓰기 층 · 경로 교체

```xml
<Interaction id="Use" maxDistance="3">
	<_when _if="quality.low" maxDistance="5" />
	<_when _if="!platform.windows" _op="Remove" />
</Interaction>
```

- 조건은 자기를 품은 원소 하나만 고친다(속성 · 빼기). 자식 원소를 품으면 오류 — 조건부로 더하려면 원소를 적고 반대 조건으로 뺀다.
- `_if` 는 에셋 태그(`축.값`)만 묻는다. 게임 상태 · 모르는 축은 읽기 오류. 게임 플래그는 `flag` 축 태그로 넣는다.
- 축: `platform` · `target` 은 쿠킹(쿠킹본에서 풀린다), `quality` · `locale` · `region` · `feature` · `flag` · `layer` 는 로드(태그가 바뀌면 그 에셋을 다시 읽는다).
- 부모의 조건을 지운 차이 저장은 오류(`DataInheritance.WhenDropped`).
- 덮어쓰기 층은 게임 팩 설정 `<Engine _listAssetLayer>`. 층 파일 `<뿌리>/X` 는 루트에 `_base="<X 의 GUID 참조>"` 를 적은 차이다. 없거나 X 가 아니면 읽기 오류(`AssetLayer.NoBase` · `BaseMismatch`). 쿠킹 때 펼치지 않고 읽을 때 얹는다.
- 바이너리(텍스처 · 오디오 · 메시)는 `<Engine _assetRemap>` 경로 교체. 사슬은 오류, 쿠킹 안에서는 바꾸지 않는다.
- **네트워크 게임플레이 값을 로드 축에 기대지 않는다** — 서버가 에셋 합성 해시를 대조해 다르면 끊는다(`Net.AssetDigestMismatch`). `PerClient` 축(품질 · 언어)만 달라도 된다. 시뮬레이션 데이터에 쿠킹 축과 로드 축 조건을 섞지 않는다.
- 한 프로세스의 태그 문맥은 하나다(캐시 열쇠가 경로뿐). 플레이어마다 다른 값은 데이터 키로 나눈다.

## 카탈로그 항목 상속

| 적는 것 | 뜻 |
|---|---|
| 항목 `_base="<id>"` | 같은 파일 · 같은 종류 항목(뒤에 있어도 된다) |
| 항목 `_base="<에셋 id>#<id>"` | 다른 파일 항목(게임 팩이 `common` 을 부모로) |
| 항목 `_abstract="true"` | 틀 — 부모로만 쓰고 읽은 결과(`getAll` · 에디터 콤보)에는 없다. `_base` 와 함께 적어도 된다 |
| 루트 `_base="<에셋 id>"` | 파일 전체를 물려받고 항목을 더하거나 `_op="Remove"` |
| 규칙에 없는 자식 | 통째로 바뀐다. `<X _op="Clear"/>` 는 비운다 |

- 틀(`_abstract`)은 실제 항목을 공통 값의 부모로 쓰지 않으려고 둔다. 값은 `true` 하나이고(그 밖은 `AbstractInvalid`) 자식은 물려받지 않으며, 다른 파일의 틀도 부모가 된다. 틀을 가리키는 `CatalogKey` 는 쿠킹 오류다. 카탈로그 편집기 표에는 틀 행도 보인다.
- 덮어쓰기 층은 원본 · 다른 파일의 틀을 부모로 쓰거나 고치지 못한다(배포본은 펼친 글이라 틀이 없다). 층이 쓸 값은 실제 항목에서 물려받는다.
- 규칙에 없는 종류의 `_base` · `_abstract` 는 오류(`TypeNotListed`). 두 파일이 서로의 항목을 부모로 삼으면 핫 리로드 순환 오류.
- 온라인 서버 설정 `LoadBot.online.json` 은 `Hub.online.json` 을 `_base` 로 물려받지 않는다. `_base` 병합은 키를 지울 수 없어 Hub 의 시드 테스트 계정 · `_bLightPasswordHash` · 신뢰 프록시 목록이 봇 설정으로 따라 들어온다. 중복은 보안보다 싸다(사용자 결정 2026-12-20).
- 외형 항목의 머티리얼은 메시 구간 **이름**으로 적는다(번호는 다시 임포트하면 어긋난다).
- 외형 프리셋(`CharacterAppearance` 의 `parent`)은 이 구조에 올리지 않는다(씨앗 · 쌓이는 규칙).

## 애니메이션 · 스프라이트 형식의 열쇠

| 형식 | 열쇠 | 통째로 바뀌는 것 |
|---|---|---|
| `.animset.xml` | 클립 `name` | — |
| `.animgraph.xml` | 파라미터 · 상태 `name` · 전이 `id` · 레이어와 마스크 `name` · 주석 `id` | `blend_space` · `pose_node` · `condition` · `trigger` |
| `.spritelib.xml` | 분류 · 라벨 `_name` | — |
| `.rig.xml` | 대상 · 노드 `name` | 노드 안의 목록 |
| `.retarget.xml` | 사슬 `name` · 뼈 짝 `source` · 자세 `bone` | 사슬의 뼈 목록 |
| `.physics.xml` | 바디 `_bone` | 셰이프 · 충돌 쌍 |
| `.sockets.xml` · `.notifies.xml` | 소켓 · 가상 뼈 · 알림 `name`, 발 닿음 `notify` | — |

## 프리팹 변형 · 씬 조립

- 프리팹 변형은 `_base` + `<PrefabOverrides>`(씬 인스턴스와 같은 형식). `<Part path="0">` 로 물려받은 부품을 덮고 `<PrefabInstance>` 로 더한다. 물려받은 부품은 지울 수 없다.
- 씬 앵커는 엔티티 `scene="<씬>"`, 멤버는 앵커의 `<Part path="내부 id">` 로 덮는다(없는 대상은 경고하고 버린다). 씬 상속은 루트 `_base`(엔티티 id 가 열쇠). 데이터 레이어는 엔티티 `layers="A,B"`(선언하지 않은 이름은 오류).
- 내부 씬의 코드는 멤버를 이름으로 찾지 않는다(멤버 이름은 `앵커/내부`). 멤버는 지울 수 없다.
- 참조 대상의 레이어가 가리키는 쪽의 레이어에 없으면 쿠킹 실패(`SceneCooker.DataLayerCrossReference`).

## 행동 어휘와 행동 에셋 변형

행동 트리 · 스케줄 · 대화 · 어빌리티 · 기믹은 실행기를 합치지 않고 조건 · 동작 이름만 공유한다.

- **조건** `ConditionExpr` — 등록 `SW_CONDITION( 이름, 칸 스키마, 함수 )`, 모르는 이름은 로드 오류. 세계는 형식 있는 문맥 칸(`GameplayContext`)으로 넘긴다. 매 프레임 값 비교(애니메이션 전이)와 게임 문맥 없는 곳(사용자 설정 `enabledWhen`)에는 쓰지 않는다. 비교 연산은 어디서나 `CompareOp`(Engine/Base) 하나다.
- **동작** `ActionRegistry` — `SW_GAME_ACTION( OpenShop, "shop.open", OpenShopParams, &openShop )`, 칸은 리플렉션 구조체, 칸 이름은 `id` · `name` · `task` 와 겹치지 않게. 어빌리티 이펙트(복제 · 예측) · 기믹 노드 · 에디터 명령에는 쓰지 않는다.
- 행동 트리 변형은 노드 `id` 가 열쇠. `<SubTree tree>` 는 읽을 때 펼치고 `<SubTree slot>` 은 러너가 채운다.

## 입력 맵 묶음(레이어 쌓기 — 상속의 예외)

입력은 공통 맵 하나 위에 미니게임 여럿의 차이가 함께 얹혀야 해 부모 사슬이 아니라 레이어 쌓기다. `hub.gamesettings.xml` 의 `<inputMap path="…"/>` 줄(공통 맵 `common/input/common.input.xml` 과 미니게임이 아닌 맵) 뒤에 미니게임 정의(`*.minigames.xml`)의 `inputMap` 이 적은 차이(`game/input/<미니게임>/`)를 쌓는다(읽는 차례는 줄 차례 → 정의 차례. 기본 맵은 없다). 미니게임의 맵은 정의 줄 하나에만 적고, 게임 시작 · 쿠킹 · 입력 맵 패널은 같은 목록을 받는다(`InputMapSourceList::collectAssets` · `appendRegistered`. 맵을 데이터로 가진 다른 기능은 `InputMapSourceRegistration` 한 줄을 등록한다). 공통 맵은 파일 하나다. 게임이 Hub 하나라 골라 쌓을 일이 없으므로 기능마다 파일을 나누지 않고, 새 공용 액션도 이 파일에 더한다(사용자 지적 2026-12-26). 차이 파일은 `<action>`(새 액션) · `<override>`(바인딩을 통째로) · `<remove>` 를 적는다. 키트 시연 · 서부 평원의 맵은 설정 줄에 적는다.

- 시간 · 거리 문턱은 엔진 입력 설정의 값이고 맵 파일에 적으면 모르는 속성 오류다. 맵 전체 기본 레이어도 없다. 바인딩 · 액션 · 감싼 `<layer>` 가운데 하나가 레이어를 적는다. 맵 파일이 적는 맵 전체 값은 `virtualCursor` 하나인데 공통 맵에는 적지 않는다(`Move` 의 왼쪽 스틱, `Jump` · `Duck` 의 패드 A · B 와 겹쳐 묶음이 거절된다). 가상 커서는 쓰는 미니게임의 레이어에 적는다(`<layer virtualCursor>`).
- 레이어는 한 파일이 정의하고, 공통 맵은 기능마다 레이어를 나눈다(다른 기능 · 미니게임과 같은 키를 쓸 수 있게). 한 장소 · 미니게임만 쓰는 레이어는 `enabled="0"` 으로 두고 폰의 `_listInputLayer` 나 미니게임의 `inputContexts` 가 켠다.
- `<override>` 는 `layer` 를 적지 않으면 덮는 액션의 레이어에 남는다. 한 액션은 묶음에서 한 번만 덮거나 지운다.
- 같은 레이어 · 발화 규칙 · 입력의 두 액션, 없는 액션을 가리킨 차이, 깨진 묶음은 오류로 게임을 띄우지 않는다(`InputMap::loadSources` — 게임 시작 · 쿠킹 · `InputMapSourceListTest` · 패널 다시 읽기 강제).
- **액션 이름**: 두 미니게임 이상이 같은 뜻이면 접두어 없는 공용 이름(`Move`, `Interact`; 정의는 공통 맵), 한 미니게임만 쓰면 그 접두어(`Farm.Use`, 다른 미니게임에 같은 뜻이 생기면 공용으로 옮긴다). 기준은 묶인 키가 아니라 뜻이다. 장치 이름공간(`Camera.Pan`)과 별도 맵 이름(`Photo.Move`, `UI.Pause`)은 접두어를 유지한다.
- **코드가 적는 이름은 맵에서 만든 상수다**(강제: 컴파일): 엔진 맵(`ui` · `default` · `photo_mode` · `cutscene`)과 공통 맵의 액션 · 레이어 이름은 configure 가 맵 파일에서 `sw/config/<구조체>.gen.h` 로 만든다(`UIActionName` · `DefaultInputActions` · `PhotoModeInputActions` · `CutsceneInputActions` · `CommonInputActions`, 레이어는 `<구조체>::Layer`. 에디터 입력은 맵 파일이 없고 코드의 등록 줄이 원본이다: [EditorUI](EditorUI.md) "입력과 맥락 메뉴"). 액션을 더하거나 이름을 바꾸는 곳은 맵 파일 하나이고, 이름 글자를 코드에 다시 적지 않는다. 맵을 더하려면 `Scripts/generators/config_headers.py` 의 `INPUT_ACTION_TABLES` 에 한 줄을 적는다. 미니게임 차이 맵의 액션은 뷰 · 폰의 PROPERTY 칸이 데이터로 받아 코드에 이름이 없다. 키트 코드가 폰 버튼 이름을 적어야 하는 맵만 그 표에 올린다(`FarmInputActions` · `ArenaInputActions`).
- 게임 코드는 키를 묻지 않는다. 한 공용 액션을 읽는 쪽은 하나로 정한다(디렉터 둘이 읽으면 둘 다 발화).
- 우선순위: 공통 < 미니게임 차이 < 플레이어 재배치(`UserSettingsSubsystem::reapplyAll`). 재배치 겹침은 함께 켜진 레이어까지 본다(`canLayersFireTogether`).
- 한 미니게임의 키를 바꿀 때는 공통 맵을 고치지 않고(모든 미니게임이 바뀐다) 꺼진 자기 레이어에 액션을 둔다. `<override>` 도 묶음 전체의 액션을 덮으므로 Hub 전체에서 바뀌어도 되는 키에만 쓴다.

## 합치지 않은 것

- `PrefabOverrides` 합치기(열쇠가 지역 id 키, 씬 인스턴스는 사라진 대상을 경고로 넘긴다), `_listRenderFeatureRef`(여러 파일 믹스인 — 이름이 겹치면 오류), JSON 설정(`ConfigSource` 층), 오디오 `_parentEvent`(래퍼 안 이벤트), `AudioEffectDef` 목록(열쇠가 비는 원소), 스케줄 `<Archetype>`, `SkeletonVariant` 칸(곱해지고 쌓인다 — `Skeleton::mergeVariantText`)은 위 구조에 올리지 않는다. 같은 일을 다시 하려면 이 줄의 까닭이 사라졌는지 먼저 본다.
