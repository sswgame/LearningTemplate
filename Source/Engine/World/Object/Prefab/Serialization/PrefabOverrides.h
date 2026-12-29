/**
 * @file PrefabOverrides.h
 * @brief 프리팹 인스턴스가 프리팹과 다른 점(덮어쓴 값 · 지운 컴포넌트 · 더한 컴포넌트)을 뽑고, 프리팹 위에 다시 얹습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    class PrefabAsset;

    enum class SerializeFormat : uint8; // 정의는 SerializePurpose.h

    /**
     * @struct PrefabPartOverride
     * @brief 프리팹 인스턴스가 그 안의 중첩 부품 하나에 덮어쓴 것입니다(`<PrefabOverrides>` 안의 `<Part>` 항목, 유니티 nested override).
     * @details 경로는 인스턴스 루트에서 부품까지 노드 키(`PrefabNestedPart::_partKey` — 저작본 노드는 목록 인덱스)를 `/` 로 이은 것이다(`2/0`).
     *          쿠킹으로 펼친 프리팹도 노드에 펼치기 전 경로(`PrefabInstanceNode::_partPath`)를 실어 같은 경로가 나온다.
     */
    struct SW_API PrefabPartOverride
    {
        string _partPath;    ///< 인스턴스 루트에서 부품까지의 경로
        string _overrideXML; ///< 그 부품의 `<PrefabOverrides>`(부품의 스폰 상태에 얹는다)

        /** @brief 부품 경로 @p parentPath 아래 토막 @p key 를 이은 경로입니다(`2` + `0` → `2/0`, 부모가 비면 토막 그대로). */
        static string joinPath( string_view parentPath, string_view key );
    };

    /**
     * @class PrefabOverrides
     * @brief 씬이 프리팹 인스턴스를 저장하는 형식입니다 — 프리팹 경로와 덮어쓴 것만 적습니다(언리얼 레벨의 블루프린트 인스턴스 ·
     *        유니티 `PrefabInstance` 의 `m_Modifications` 와 같은 모양).
     * @details 그래서 프리팹을 고치면 다음 로드에서 놓인 인스턴스에 퍼지고, 인스턴스가 덮어쓴 값은 그대로 남습니다.
     *
     *          형식(`<PrefabOverrides>`)은 네 종류의 자식을 둡니다.
     *          - `<Object _bActive="false"/>` — 오브젝트 자기 칸 가운데 프리팹과 다른 것. 이름(`_name`)은 씬 오브젝트가 들고 있어 넣지 않습니다.
     *          - `<Remove key="#9db080fc534fcdd9"/>` — 프리팹에 있는데 인스턴스가 지운 컴포넌트.
     *          - `<Override key="#edcbb43a3dfead50"><SpriteComponent _localPosition="1,0,0"/></Override>` — 프리팹 컴포넌트 가운데 값이 다른 칸만.
     *          - `<Add after="#0244d8c8807cd288"><TagComponent _localID="…" .../></Add>` — 인스턴스가 더한 컴포넌트(전체 상태). `after` 는 인스턴스 목록에서 바로 앞에 있던
     *            물려받은 컴포넌트의 키이고, 얹을 때 그 뒤에 들어갑니다. 앞에 물려받은 것이 없으면 `after` 가 없고 맨 앞에, 그 키가 프리팹에서 사라졌으면 끝에 붙습니다.
     *          - `<Part path="#<노드 id>/#<노드 id>"><PrefabOverrides>…</PrefabOverrides></Part>` — 인스턴스 안 중첩 부품에 덮어쓴 것(`PrefabPartOverride`). 루트 상태를 만드는
     *            `tryMakeInstanceState` 는 읽지 않고, 부품을 스폰하는 `PrefabCache::spawnNestedInstances` 가 읽습니다. 씬 오브젝트와 프리팹의 중첩 노드가 같은 형식을 씁니다.
     *
     *          키는 프리팹 쪽 컴포넌트의 지역 id 키(`#<16진>` — `ComponentStableKey`)입니다. 옛 순번 키(`이름#n`)는 오류로 남기고 받지 않습니다. 프리팹 컴포넌트의
     *          이름을 바꾼 인스턴스는 그 컴포넌트를 지우고 새로 더한 것으로 적힙니다(언리얼도 상속한 컴포넌트의 이름은 바꾸지 못한다).
     *          비교는 같은 직렬화기가 쓴 두 상태 XML 의 칸 글(속성 값 · 자식 원소)을 비교합니다 — 저장될 값 그대로를 비교하므로 부착 · 핸들 PROPERTY 도
     *          저장할 id 로 비교합니다(`ObjectSaveParams`).
     */
    class SW_API PrefabOverrides
    {
    public:
        /** @brief 씬 오브젝트 안에서 덮어쓴 것을 담는 원소 이름입니다. */
        static constexpr const utf8* kRootName = "PrefabOverrides";

        /**
         * @brief 인스턴스 상태와 기준 상태의 차이를 `<PrefabOverrides>` XML 로 만듭니다. 다른 점이 없으면 @p outOverrideXML 은 빈 글입니다.
         * @return 두 상태 가운데 하나라도 오브젝트 상태 XML 로 읽지 못하면 읽지 못한 쪽(인스턴스 · 기준)과 이유입니다(그때 부른 쪽은 전체 상태를 저장한다). 부른 쪽이 알립니다.
         */
        [[nodiscard]] static expected<void> computeOverrides( string_view instanceStateXML, string_view baseStateXML, string& outOverrideXML );

        /**
         * @brief @p loadedOverrideXML(읽은 덮어쓰기)의 `<Override>` · `<Remove>` 가운데 대상 컴포넌트가 @p baseStateXML 에 없는 것을 @p inoutOverrideXML 끝에 더합니다. 없으면 그대로입니다.
         * @details 차이는 살아 있는 값으로 뽑으므로 대상 없는 항목은 거기에 나오지 않는다. 씬 저장이 이것으로 다시 얹는다(유니티 unused override) — 프리팹이 그 컴포넌트를
         *          다시 가지면(되돌리기 · 브랜치 병합) 값이 살아난다.
         * @return 어느 글이든 읽지 못하면 false 이고 @p inoutOverrideXML 은 그대로입니다.
         */
        [[nodiscard]] static bool appendUnusedEntries( string& inoutOverrideXML, string_view baseStateXML, string_view loadedOverrideXML );

        /**
         * @brief 기준 상태에 덮어쓴 것을 얹어 인스턴스의 오브젝트 상태 XML 을 만듭니다. @p overrideXML 이 비면 기준 상태 그대로입니다.
         * @param instanceName 비어 있지 않으면 루트의 `_name` 을 이것으로 씁니다(씬 오브젝트 이름).
         * @details 프리팹에서 사라진 컴포넌트를 가리키는 덮어쓴 값은 얹지 않고 씬 오브젝트 이름과 함께 경고합니다. 씬 저장은 그것을 남깁니다(`appendUnusedEntries`). 읽지 못하면 false 입니다.
         *          합치기를 공통 구현(`DataInheritance`)으로 옮기지 않은 까닭: 컴포넌트 목록의 열쇠가 칸 값이 아니라 지역 id 키이고 원소 이름이 타입이며, 씬 인스턴스는 프리팹에서 사라진 대상을 오류가 아니라 경고로
         *          넘겨야 한다(프리팹을 고쳤다고 씬이 읽히지 않으면 안 된다). 프리팹 변형은 같은 형식을 쓰되 `validateOverrideTargets` 로 엄격하게 먼저 본다.
         */
        [[nodiscard]] static bool tryMakeInstanceState( string_view baseStateXML, string_view overrideXML, string_view instanceName, string& outStateXML );

        /**
         * @brief @p overrideXML 의 `<Override>` · `<Remove>` · `<Add after>` 가 가리키는 컴포넌트가 @p baseStateXML 에 모두 있는지 봅니다. 프리팹 변형을 읽을 때 부릅니다.
         * @details 씬 인스턴스와 달리 변형은 저작 자산이다 — 없는 열쇠의 삭제 · 교체는 데이터 상속의 규칙대로 오류다. 없으면 이름과 함께 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool validateOverrideTargets( string_view baseStateXML, string_view overrideXML, string_view sourceName );

        /**
         * @brief @p overrideXML 이 컴포넌트 @p componentKey(비면 오브젝트 자기 칸)의 칸 @p fieldName 을 적었으면 true 입니다(더한 컴포넌트의 칸 포함). "이 칸이 어디서 왔나" 를 프리팹 변형 사슬에서 찾을 때 씁니다.
         */
        [[nodiscard]] static bool writesField( string_view overrideXML, string_view componentKey, string_view fieldName );

        /**
         * @brief 오브젝트 상태에서 형식 기본값과 같은 칸을 뺍니다(언리얼 델타 직렬화: CDO 와 다른 칸만 쓴다). 저장이 부릅니다.
         * @details 기본값은 컴포넌트를 타입 이름으로 새로 만들어 같은 직렬화기로 쓴 글입니다. 늘 쓰는 칸(`PropertySerializer::isAlwaysWritten`)은 남기고, 만들지 못하는 타입(올라오지 않은 모듈)의 원소는 그대로 둡니다.
         *          그래서 코드의 기본값을 바꾸면 적지 않은 칸의 값도 바뀝니다(`docs/agents/DataInheritance.md`). 한 파일의 상태를 함께 받아 형식마다의 견본을 나눠 씁니다. 빈 글과 읽지 못한 글은 그대로 둡니다.
         */
        static void omitDefaultValues( vector<string>& inoutListStateXML );

        /**
         * @brief @p inoutOverrideXML 에 부품 항목(`<Part>`)들을 더합니다. @p inoutOverrideXML 이 비었으면 루트를 만듭니다. 더할 것이 없으면 그대로입니다.
         * @return 어느 글이든 `<PrefabOverrides>` XML 로 읽지 못하면 false 이고 @p inoutOverrideXML 은 그대로입니다.
         */
        [[nodiscard]] static bool appendPartOverrides( string& inoutOverrideXML, const vector<PrefabPartOverride>& listPartOverride );

        /**
         * @brief @p overrideXML 의 부품 항목(`<Part>`)을 문서 순서대로 모읍니다(비우고 채웁니다). 비었으면 빈 목록입니다.
         * @return 읽지 못하거나 경로 · 본문이 빈 항목이 있으면 오류를 알리고 false 입니다.
         */
        [[nodiscard]] static bool collectPartOverrides( string_view overrideXML, vector<PrefabPartOverride>& outListPartOverride );

        /**
         * @brief 직렬화한 글 @p stateText(오브젝트 상태 · 덮어쓴 것, 형식은 @p format — XML 또는 JSON) 안에서 프리팹 경로로 보이는 값(`.prefab` 이 든 글)을 @p inoutListPath 끝에 더합니다.
         * @details 값이 어느 칸인지 묻지 않고 문서의 모든 속성 값 · 원소 글 · JSON 글을 본다 — 상태는 직렬화기가 쓴 글이라 칸 구조체가 없다. 비었거나 읽지 못하는 글은 건너뜁니다.
         */
        static void collectPrefabPaths( string_view stateText, SerializeFormat format, vector<string>& inoutListPath );
    };
} // namespace sw
