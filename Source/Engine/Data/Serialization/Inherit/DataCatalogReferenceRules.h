/**
 * @file DataCatalogReferenceRules.h
 * @brief 카탈로그 안의 id 참조 규칙("이 원소의 이 속성은 저 원소의 id 다")을 데이터 표 한 벌로 적고, 런타임 · 쿠커 · 에디터가 같은 표로 봅니다.
 *
 * @details 예전에는 규칙이 카탈로그 .cpp 의 멤버 포인터 표(`XMLCatalogReference`)라 게임 모듈을 올리기 전에 도는 팩 쿠킹이 볼 수 없었고, 깨진 참조는 로그만 남긴 채
 *          로드가 성공했다. 이제 규칙은 에셋 표(`kTableAssetID`)이고 XML 원문 위에서 본다 — 쿠커(`PackCooker`)는 팩에 담기 전에, 카탈로그 읽기(`XMLCatalogLoader`)는
 *          펼친(`_base`) 문서 위에서 같은 함수(`validateDocument`)를 부른다. 필수 참조가 깨지면 로드 · 쿠킹 실패다. 선택 참조(`optional="true"`)는 경고만 하고 넘어간다 —
 *          다른 팩 · 코드 등록이 채우는 id 처럼 이 파일 안에서 다 볼 수 없는 연결에만 쓴다. 빈 값은 적지 않은 것이라 보지 않는다(필수 칸은 리플렉션 `Required` 가 본다).
 *          언리얼 데이터 검증(`UEditorValidatorSubsystem` · 쿠커의 에셋 참조 검사)이 쿠킹 전에 같은 규칙을 돌리는 자리다(기억). 에셋인 까닭은 `DataCatalogInheritance` 와 같다 —
 *          쿠킹이 모듈 코드를 볼 수 없고 배포 런타임도 읽는다.
 * @code
 *     <DataCatalogReferenceTable>
 *       <Catalog root="GhostHunt">
 *         <Reference owner="Room" attribute="ghosts" target="Ghost"/>             <!-- 목록(쉼표 · 공백 · 세미콜론) -->
 *         <Reference owner="Class/Learn" attribute="spell" target="Spell"/>       <!-- 항목의 자식 원소 -->
 *         <Reference owner="Site" attribute="garrison" target="Unit" named="true"/> <!-- `id:수` 꼴 -->
 *         <Reference owner="Quest/Stage" attribute="next" target="Stage" inEntry="true"/> <!-- 같은 퀘스트 안의 단계 -->
 *         <Unique owner="Ghost" attribute="id"/>                                    <!-- 한 파일 안에서 겹치면 오류 -->
 *         <Reference owner="Part" attribute="replaces" target="Part" absent="true"/> <!-- 지운 항목의 id — 아직 있으면 오류 -->
 *       </Catalog>
 *       <Catalog root="FighterCatalog">
 *         <Reference owner="Fighter/Move" attribute="frames" defaultAttribute="id" target="Move" file="moves"/> <!-- 루트의 moves 가 가리키는 다른 파일 -->
 *       </Catalog>
 *       <Catalog root="*">                                                          <!-- 루트를 가리지 않는다: 여러 카탈로그가 함께 쓰는 정의 -->
 *         <Reference owner="Pattern" attribute="start" target="State" inEntry="true"/>
 *       </Catalog>
 *       <CatalogKey tag="AbilitySetDef" catalog="AbilityCatalog" entry="AbilitySet"/> <!-- 항목 종류 → 카탈로그 루트 · 원소 -->
 *       <Field owner="AbilitySystemComponent" field="_abilitySetID" tag="AbilitySetDef"/>  <!-- `CatalogKey<AbilitySetDef>` 칸 -->
 *       <Derived type="BossAbilityComponent" base="AbilitySystemComponent"/>               <!-- 칸을 물려받은 형식 -->
 *       <Cooked root="Chart"/>                                                              <!-- 팩에 이진 쿠킹본(`XMLBinary`)으로 담는 루트 — `XMLCatalog` 프레임 밖의 것만 -->
 *     </DataCatalogReferenceTable>
 * @endcode
 *          `XMLCatalog` 프레임의 루트는 표에 적지 않는다. 선언(`kXMLRootName`)을 configure 가 엔진에 굽고(`sw/config/XMLCatalogRoots.gen.h`) 생성자가 쿠킹 루트로 올린다 —
 *          카탈로그를 더할 때 고치는 곳은 그 선언 하나다. 프레임 루트를 `<Cooked>` 로 다시 적으면 겹친 줄이라 표 전체가 오류다.
 *          `<CatalogKey>` · `<Field>` 는 카탈로그 밖(씬 · 프리팹의 컴포넌트 · 구조체 칸 `CatalogKey<Tag>`)에서 항목을 가리키는 칸이다. 쿠커는 쿠킹하는 팩들의
 *          카탈로그 항목을 모으고(`DataCatalogKeyCheck`) 칸 값이 그 안에 있는지 대조해 없으면 쿠킹 실패다. 줄이 코드와 다르면
 *          `DataCatalogReferencesTest.FieldTableMatchesReflection` 이 진다(쿠커는 게임 모듈의 리플렉션을 보지 못한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /**
     * @struct DataCatalogReferenceRule
     * @brief 참조 규칙 한 줄입니다(표의 `<Reference>`). 속성 이름은 PROPERTY 이름이다(`XMLFields`).
     */
    REFLECT()
    struct SW_API DataCatalogReferenceRule
    {
        REFLECT_BODY();

        string         _rootName;      ///< 카탈로그 루트 원소 이름. `*` 는 어느 루트에나 걸린다(여러 카탈로그가 함께 쓰는 정의)
        vector<string> _listOwnerPath; ///< 루트의 자식(항목)에서 값을 적은 원소까지의 원소 이름들(`_owner` 를 '/' 로 나눈 것)
        PROPERTY( Required )
        string _owner; ///< 값을 적은 원소 경로 글(`Class/Learn`)
        PROPERTY( Required )
        string _attribute; ///< id 를 적은 속성
        PROPERTY( Required )
        string _target; ///< 가리키는 원소 이름(루트의 자식). 겹침 규칙(`<Unique>`)은 비어 있다
        PROPERTY( DefaultName )
        string _targetKey{ "id" }; ///< 가리키는 원소의 id 속성
        PROPERTY()
        string _defaultAttribute; ///< `_attribute` 를 적지 않았으면 이 속성의 값을 id 로 본다(기술의 `frames` 가 없으면 자기 `id`). 비면 없음
        PROPERTY( Name = "file" )
        string _fileAttribute; ///< 가리키는 원소를 이 파일이 아니라 루트의 이 속성이 적은 에셋(루트의 자식)에서 찾는다. 루트가 적지 않았으면 보지 않는다(필수는 읽는 코드가 본다)
        PROPERTY()
        bool _bNamed{ false }; ///< 값이 `id:수` 꼴이다(콜론 앞이 id)
        PROPERTY()
        bool _bOptional{ false }; ///< 깨져도 경고만 한다
        PROPERTY()
        bool _bInEntry{ false }; ///< 가리키는 원소를 루트가 아니라 같은 항목(owner 경로의 첫 원소)의 자식에서 찾는다(퀘스트 안의 단계 · 트리 안의 스킬)
        PROPERTY()
        bool _bAbsent{ false }; ///< 값이 가리키는 원소가 없어야 한다(`absent="true"` — 지운 항목의 id 를 이어받는 칸, 부품의 `replaces`)
        bool _bUnique{ false }; ///< 겹침 규칙(`<Unique owner attribute>`) — owner 원소의 attribute 값이 한 파일 안에서 겹치면 오류다
    };

    /** @brief 겹침 줄(`<Unique>`)의 칸입니다. `<Reference>` 와 달리 owner · attribute 만 받는다. */
    REFLECT()
    struct SW_API DataCatalogUniqueRow
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _owner;
        PROPERTY( Required )
        string _attribute;
    };

    /** @brief 루트 이름 한 칸을 받는 줄입니다(`<Catalog root>` · `<Cooked root>`). */
    REFLECT()
    struct SW_API DataCatalogRootRow
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _root;
    };

    /**
     * @struct DataCatalogKeyTarget
     * @brief 항목 종류 한 줄입니다(표의 `<CatalogKey tag catalog entry>`) — `CatalogKey<Tag>` 의 `Tag` 이름이 가리키는 카탈로그 루트와 항목 원소.
     */
    REFLECT()
    struct SW_API DataCatalogKeyTarget
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _tag; ///< 항목 종류 이름(이름공간 없는 C++ 형식 이름 — 프로퍼티 메타 `_catalogKeyTag`)
        PROPERTY( Required )
        string _catalog; ///< 카탈로그 루트 원소 이름
        PROPERTY( Required )
        string _entry; ///< 항목 원소 경로 — 루트의 자식부터 '/' 로 잇는다(`Honor/Action` · 서식지 키 `Habitat/Key`)
        PROPERTY( DefaultName )
        string _targetKey{ "id" }; ///< 항목의 id 속성
    };

    /**
     * @struct DataCatalogKeyField
     * @brief 카탈로그 키 칸 한 줄입니다(표의 `<Field owner field tag>`) — 씬 · 프리팹에서 원소 `owner` 의 속성 · 목록 원소 `field` 가 항목 종류 `tag` 의 id 다.
     */
    REFLECT()
    struct SW_API DataCatalogKeyField
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _owner; ///< 칸을 가진 리플렉션 형식 이름(씬 · 프리팹의 원소 이름 — 컴포넌트 · 구조체, 또는 `<Element>` 줄이 카탈로그 원소로 이은 정의 형식)
        PROPERTY( Required )
        string _field; ///< 리플렉션 칸 이름(`PropertyInfo::_name` — `PROPERTY( Name )` 으로 바꿨으면 그 이름이지 멤버 이름이 아니다). 씬의 속성, 또는 `<item>` · `<entry>` 를 품은 자식 원소
        PROPERTY( Required )
        string _tag; ///< 항목 종류 이름(`<CatalogKey tag>`)
        PROPERTY()
        string _attribute; ///< 카탈로그 원소에서 이 칸을 적은 속성(`PROPERTY( Name )` 철자). 비면 칸 이름에서 `_` 를 뗀 것(`XMLFields::getAttributeName` 과 같다)
    };

    /**
     * @struct DataCatalogKeyUse
     * @brief 문서에서 찾은 카탈로그 키 값 하나입니다(`DataCatalogReferenceRules::collectKeyUses`). `_id` 는 문서 글을 가리키므로 문서보다 오래 두지 않는다.
     */
    struct DataCatalogKeyUse
    {
        const DataCatalogKeyField* _pField{ nullptr };        ///< 값을 든 칸 줄
        size_t                     _ownerOffset{ 0 };         ///< 칸 주인 원소의 원문 위치(`XMLNode::getSourceOffset`, 모르면 `string_view::npos`)
        string_view                _id;                       ///< 적힌 값(카탈로그 정의 원소의 쉼표 목록은 id 하나씩, 씬 칸은 값 하나)
        bool                       _bCatalogElement{ false }; ///< 카탈로그 정의 원소(`<Element>`)의 속성이면 true. 적힌 이름은 `findElementAttribute`, 아니면 칸 이름이다
    };

    /**
     * @struct DataCatalogKeyStruct
     * @brief 구조체 칸 한 줄입니다(표의 `<Struct owner field type>`) — 씬 · 프리팹에서 구조체 칸 하나는 형식 이름이 아니라 칸 이름의 원소로 적혀(`<_eliteEnemyKind>`)
     *        쿠커가 원소 이름으로 주인을 찾을 수 없다. 이 줄이 "`owner` 원소 아래 `field` 원소는 `type` 이다" 를 알린다.
     */
    REFLECT()
    struct SW_API DataCatalogKeyStruct
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _owner; ///< 칸을 가진 리플렉션 형식 이름
        PROPERTY( Required )
        string _field; ///< 구조체 칸 이름(자식 원소 이름)
        PROPERTY( Required )
        string _type; ///< 칸의 구조체 형식 이름(그 형식의 `<Field>` · `<Struct>` 줄이 다시 걸린다)
    };

    /**
     * @struct DataCatalogKeyElement
     * @brief 정의 형식 ↔ 카탈로그 원소 연결 한 줄입니다(표의 `<Element type catalog path>`) — 카탈로그 정의(`MechPartDef`)는 카탈로그 글에 형식 이름이 아니라 원소 이름(`<Part>`)으로
     *        적혀, 정의의 카탈로그 키 칸(무기 → 탄)을 쿠커가 찾으려면 이 연결이 필요하다. 정의의 칸은 속성으로 적히고 목록은 쉼표 목록이다(`XMLFields`).
     */
    REFLECT()
    struct SW_API DataCatalogKeyElement
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _type; ///< 정의 형식 이름(`<Field owner>`)
        PROPERTY( Required )
        string _catalog; ///< 카탈로그 루트 원소 이름
        PROPERTY( Required )
        string _path; ///< 원소 경로 — 루트의 자식부터 '/' 로 잇는다
    };

    /**
     * @struct DataCatalogKeyDerived
     * @brief 물려받은 형식 한 줄입니다(표의 `<Derived type base>`) — 씬 · 프리팹의 원소 이름은 가장 아래 형식이라, 바탕의 키 칸 줄(`<Field owner>` · `<Struct owner>`)을 찾으려면 이 연결이 필요하다.
     */
    REFLECT()
    struct SW_API DataCatalogKeyDerived
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _type; ///< 물려받은 리플렉션 형식 이름
        PROPERTY( Required )
        string _base; ///< 바탕 형식 이름(다시 물려받은 형식일 수 있다)
    };

    /**
     * @class DataCatalogReferenceRules
     * @brief 참조 규칙 표 한 벌입니다. 읽은 뒤에는 바꾸지 않는다(`validateDocument` 는 const — 쿠킹 작업이 나란히 불러도 된다).
     */
    class SW_API DataCatalogReferenceRules
    {
    public:
        static constexpr const utf8* kTableAssetID = "engine/settings/data_catalog_references.xml"; ///< 규칙 표(에셋 id). 코드 뿌리로 엔진 팩에 담긴다

        DataCatalogReferenceRules();

        /**
         * @brief `kTableAssetID` 를 읽은 표입니다. 쿠킹 작업 안이면 표도 그 작업의 입력이 된다. 읽지 못하거나 깨졌으면 오류를 남기고 nullptr 입니다(규칙 없이 통과시키지 않는다).
         * @details 글이 지난번과 같으면 푼 표 한 벌을 나눠 준다(카탈로그를 읽을 때마다 표를 복사하지 않는다). 표는 읽은 뒤 바꾸지 않으므로 나눠 쥐어도 된다.
         */
        [[nodiscard]] static shared_ptr<const DataCatalogReferenceRules> load();
        /** @brief 표 글을 읽습니다(테스트). 줄마다 `owner` · `attribute` · `target` 이 필수이고, 모르는 속성 · 원소는 오류입니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view tableText, string_view sourceName );

        /** @brief 루트 @p rootName 을 팩에 이진 쿠킹본으로 담으면 true 입니다. 카탈로그 프레임(`XMLCatalog`)의 루트는 선언에서 오고(파일 머리말), 그 밖은 `<Cooked root>` 줄이다. */
        [[nodiscard]] bool isCookedRoot( string_view rootName ) const;
        /** @brief 글 @p text 의 어딘가에 쿠킹하는 루트가 적혔으면 true 입니다(`isRootMentioned` 처럼 값싼 앞검사). */
        [[nodiscard]] bool isCookedRootMentioned( string_view text ) const;
        /** @brief 루트 @p rootName 의 규칙이 있으면 true 입니다. */
        [[nodiscard]] bool hasRulesFor( string_view rootName ) const;
        /**
         * @brief 글 @p text 의 어딘가에 규칙이 있는 루트(`<루트`)가 적혔으면 true 입니다 — 쿠커가 파일마다 파싱하지 않고 거르는 값싼 앞검사다(거짓 양성은 파싱이 거른다).
         *        루트를 가리지 않는 줄(`root="*"`)은 그 줄의 항목 원소(`<Pattern`)로 고른다.
         */
        [[nodiscard]] bool isRootMentioned( string_view text ) const;
        /**
         * @brief 문서 루트 @p root 의 규칙을 모두 봅니다. 없는 id 마다 `XMLCatalog.UnknownReference`(필수) · `XMLCatalog.UnknownOptionalReference`(선택)를,
         *        `absent` 규칙의 값이 아직 있는 항목이면 `XMLCatalog.RemovedIDStillPresent` 를, 겹침 규칙의 겹친 값마다 `XMLCatalog.DuplicateID` 를 @p issues 에 적는다.
         *        카탈로그 읽기는 그 문서의 문맥을 넘겨 칸 오류와 함께 한 번에 낸다.
         * @return 필수 참조가 깨졌거나 지운 id 가 남아 있거나 겹침이 있으면 false 입니다. 규칙이 없는 루트는 true 입니다.
         */
        [[nodiscard]] bool validateDocument( const XMLNode& root, ValidationContext& issues ) const;
        /** @brief `validateDocument` 를 출처 이름 @p sourceName 의 문맥 하나로 돌리고 바로 로그로 냅니다. 문서를 따로 보는 쿠커가 쓴다. */
        [[nodiscard]] bool validateDocumentAndReport( const XMLNode& root, string_view sourceName ) const;

        /** @brief 읽은 규칙입니다(표 순서). */
        const vector<DataCatalogReferenceRule>& getRules() const { return _listRule; }
        /** @brief 항목 종류 줄입니다(표 순서). */
        const vector<DataCatalogKeyTarget>& getKeyTargets() const { return _listKeyTarget; }
        /** @brief 카탈로그 키 칸 줄입니다(표 순서). */
        const vector<DataCatalogKeyField>& getFieldRows() const { return _listKeyField; }
        /** @brief 항목 종류 @p tag 의 줄입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const DataCatalogKeyTarget* findKeyTarget( string_view tag ) const;
        /** @brief 형식 @p owner 의 칸 @p field 줄입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const DataCatalogKeyField* findKeyField( string_view owner, string_view field ) const;
        /** @brief 구조체 칸 줄입니다(표 순서). */
        const vector<DataCatalogKeyStruct>& getStructRows() const { return _listKeyStruct; }
        /** @brief 정의 형식 ↔ 카탈로그 원소 줄입니다(표 순서). */
        const vector<DataCatalogKeyElement>& getElementRows() const { return _listKeyElement; }
        /** @brief 형식 @p owner 의 구조체 칸 @p field 줄입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const DataCatalogKeyStruct* findKeyStruct( string_view owner, string_view field ) const;
        /** @brief 물려받은 형식 줄입니다(표 순서). */
        const vector<DataCatalogKeyDerived>& getDerivedRows() const { return _listKeyDerived; }
        /** @brief 형식 @p type 의 물려받음 줄입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const DataCatalogKeyDerived* findKeyDerived( string_view type ) const;
        /** @brief 정의 형식 @p type 의 첫 원소 줄입니다(한 정의가 여러 자리에 놓이면 줄이 여럿이다). 없으면 nullptr 입니다. */
        [[nodiscard]] const DataCatalogKeyElement* findKeyElement( string_view type ) const;
        /** @brief 칸 줄 @p field 가 카탈로그 원소에서 쓰는 속성 이름입니다(`_attribute`, 비면 칸 이름에서 `_` 를 뗀 것). */
        [[nodiscard]] static string findElementAttribute( const DataCatalogKeyField& field );
        /** @brief 카탈로그 루트 @p root 에서 항목 종류 @p target 의 항목 id 를 @p inoutListID 뒤에 더합니다(경로 `_entry` 를 따라간다, 빈 id 는 뺀다). 루트가 항목 원소 하나(한 단계 경로)면 그 id 하나다. 둘 다 아니면 아무것도 하지 않는다. */
        static void collectEntryIDs( const XMLNode& root, const DataCatalogKeyTarget& target, vector<string_view>& inoutListID );
        /**
         * @brief 문서 루트 @p root 아래에서 칸 줄(`<Field>`)이 가리키는 키 값을 모두 @p inoutListUse 뒤에 더합니다.
         * @details 씬 · 프리팹의 칸 주인 원소, `<Element>` 줄이 이은 카탈로그 정의 원소를 보고 `<Derived>` · `<Struct>` 줄을 따라간다. 빈 키는 적지 않은 것이라 뺀다.
         *          쿠커의 키 검사(`DataCatalogKeyCheck`)와 쓰는 것만 담는 고르기(`PackDependencyGraph`)가 같은 함수로 칸을 찾는다.
         */
        void collectKeyUses( const XMLNode& root, vector<DataCatalogKeyUse>& inoutListUse ) const;

    private:
        /** @brief 표의 줄을 원소 이름 표(`XMLElementReadResult`)로 읽어 이 표에 담습니다. 안에 든 형식이라 줄 목록을 바로 채운다. */
        struct TableReader;

        /** @brief 빈 표에 @p tableText 를 읽습니다. 깨졌으면 false 이고, 부른 쪽(`loadFromDetachedText`)이 버린다. */
        [[nodiscard]] bool readTable( string_view tableText, string_view sourceName );
        /** @brief @p node 와 그 아래 원소를 모두 훑어 칸 주인 원소의 값을 모읍니다. */
        void collectUses( const XMLNode& node, vector<DataCatalogKeyUse>& inoutListUse ) const;
        /**
         * @brief 형식 @p typeName 과 그 바탕 형식들(`<Derived>`)의 원소 @p node 에서 칸 줄의 값을 모읍니다. 구조체 칸 줄(`<Struct>`)이면 그 자식 원소를 그 형식으로 다시 본다.
         * @param bCatalogElement 카탈로그 정의 원소(`<Element>`)다. 칸은 속성 이름(`findElementAttribute`)으로 찾고 목록은 쉼표 목록이다.
         */
        void collectTypedUses( const XMLNode& node, string_view typeName, bool bCatalogElement, vector<DataCatalogKeyUse>& inoutListUse ) const;
        /** @brief 겹침 규칙 하나를 봅니다. 겹친 값마다 알리고, 겹침이 있으면 false 입니다. */
        [[nodiscard]] static bool validateUnique( const XMLNode& root, const DataCatalogReferenceRule& rule, ValidationContext& issues );

    private:
        vector<DataCatalogReferenceRule> _listRule;       ///< 표의 줄(루트 · 줄 순서)
        vector<DataCatalogKeyTarget>     _listKeyTarget;  ///< 항목 종류 줄
        vector<DataCatalogKeyField>      _listKeyField;   ///< 카탈로그 키 칸 줄
        vector<DataCatalogKeyStruct>     _listKeyStruct;  ///< 구조체 칸 줄
        vector<DataCatalogKeyElement>    _listKeyElement; ///< 정의 형식 ↔ 카탈로그 원소 줄
        vector<DataCatalogKeyDerived>    _listKeyDerived; ///< 물려받은 형식 줄
        vector<string>                   _listCookedRoot; ///< 팩에 이진 쿠킹본으로 담는 루트(생성 표의 프레임 루트 + 표의 `<Cooked>` 줄)
    };

    /**
     * @class DataCatalogKeyCheck
     * @brief 씬 · 프리팹의 카탈로그 키 칸(`<Field>`)이 쿠킹하는 팩들의 카탈로그 항목(`<CatalogKey>`)을 가리키는지 봅니다 — 쿠커가 모든 도메인의 데이터 글을 한 번씩 넘긴다.
     * @details 문서마다 `addDocument` 로 넘기면 카탈로그 루트면 항목 id 를 모으고, 칸 주인 원소(어느 깊이든)면 칸 값을 모은다. 다 넘긴 뒤 `validate` 가 대조한다 —
     *          글의 차례(씬이 카탈로그보다 먼저)와 팩 경계(게임 씬이 `common` 카탈로그를 가리킴)에 기대지 않는다. 카탈로그는 펼친(`_base`) 글을 넘긴다 — 물려받은 항목도 항목이다.
     *          대조는 "그 종류의 어느 카탈로그 파일에든 있다" 이다(칸은 id 만 들고 어느 파일인지 모른다). 쓰는 쪽이 고른 한 벌에 없는 것은 시작할 때 형식 있는 조회
     *          (`GameCatalog::require`)가 오류로 멈춘다.
     */
    class SW_API DataCatalogKeyCheck
    {
    public:
        explicit DataCatalogKeyCheck( const DataCatalogReferenceRules& rules );

        /** @brief 글 @p text 에 항목 종류의 카탈로그 루트나 칸 주인 원소(`<이름`)가 적혔으면 true 입니다 — 파일마다 파싱하지 않고 거르는 앞검사다(거짓 양성은 파싱이 거른다). */
        [[nodiscard]] bool isMentioned( string_view text ) const;
        /** @brief 문서 하나를 넘깁니다. 카탈로그 루트면 항목 id 를, 칸 주인 원소면 칸 값을 모은다. */
        void addDocument( const XMLNode& root, string_view sourceName );
        /** @brief 모은 칸 값마다 그 종류의 항목이 있는지 봅니다. 없으면 하나마다 `DataCatalogKey.UnknownEntry` 를 남기고 false 입니다. */
        [[nodiscard]] bool validate() const;

    private:
        /** @brief 칸 값 하나입니다. */
        struct KeyUse
        {
            string _tag;
            string _id;
            string _sourceName;
            string _owner;
            string _field;
        };

    private:
        const DataCatalogReferenceRules&             _rules;
        unordered_map<string, unordered_set<string>> _mapTagID; ///< 항목 종류 → 모은 항목 id
        vector<KeyUse>                               _listUse;  ///< 모은 칸 값(넘긴 차례)
    };
} // namespace sw
