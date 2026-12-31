/**
 * @file DataCatalogKeyTable.h
 * @brief 카탈로그 밖(씬 · 프리팹 · 다른 카탈로그)에서 항목을 가리키는 칸 `CatalogKey<Tag>` 의 표와, 그 표로 문서를 훑는 쿠커 · 에디터의 함수입니다.
 * @details 런타임은 키를 리플렉션 칸으로 읽으므로 이 표를 쓰지 않는다. 쿠커가 올리는 모듈의 리플렉션은 대상마다 달라(서버는 Server 대상만), 빌드가 C++ 선언과 카탈로그 읽기 코드에서 줄(`DataCatalogKeyRows`)을 만들어
 *          DevTools 에 굽는다(`CatalogKeyTable.gen.h`, `Scripts/generators/catalog_key_table.py`). 칸을 더할 때 고치는 곳은 그 선언 하나다.
 *          쿠커는 쿠킹하는 팩들의 카탈로그 항목을 모으고(`DataCatalogKeyCheck`) 칸 값이 그 안에 있는지 대조해 없으면 쿠킹 실패다. 만든 줄이 리플렉션과 같은지는
 *          `DataCatalogKeyTableTest.FieldTableMatchesReflection` 이 본다. 같은 파일 안의 참조 규칙은 런타임도 읽는 `DataCatalogReferenceRules` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"

namespace sw
{
    class DataCatalogReferenceRules;
    class XMLNode;

    /**
     * @struct DataCatalogKeyTarget
     * @brief 항목 종류 한 줄입니다 — `CatalogKey<Tag>` 의 `Tag` 이름이 가리키는 카탈로그 루트와 항목 원소. 줄의 글은 모두 널로 끝나는 상수를 가리킨다(아래 줄 구조체도 같다).
     */
    struct DataCatalogKeyTarget
    {
        string_view _tag;       ///< 항목 종류 이름(이름공간 없는 C++ 형식 이름 — 프로퍼티 메타 `_catalogKeyTag`)
        string_view _catalog;   ///< 카탈로그 루트 원소 이름
        string_view _entry;     ///< 항목 원소 경로 — 루트의 자식부터 '/' 로 잇는다(`Honor/Action` · 서식지 키 `Habitat/Key`)
        string_view _targetKey; ///< 항목의 id 속성
    };

    /**
     * @struct DataCatalogKeyField
     * @brief 카탈로그 키 칸 한 줄입니다 — 씬 · 프리팹에서 원소 `_owner` 의 속성 · 목록 원소 `_field` 가 항목 종류 `_tag` 의 id 다.
     */
    struct DataCatalogKeyField
    {
        string_view _owner; ///< 칸을 가진 리플렉션 형식 이름(씬 · 프리팹의 원소 이름 — 컴포넌트 · 구조체, 또는 `DataCatalogKeyElement` 가 카탈로그 원소로 이은 정의 형식)
        string_view _field; ///< 리플렉션 칸 이름(`PropertyInfo::_name` — `PROPERTY( Name )` 으로 바꿨으면 그 이름이지 멤버 이름이 아니다). 씬의 속성, 또는 `<item>` · `<entry>` 를 품은 자식 원소
        string_view _tag;   ///< 항목 종류 이름(`DataCatalogKeyTarget::_tag`)
    };

    /**
     * @struct DataCatalogKeyUse
     * @brief 문서에서 찾은 카탈로그 키 값 하나입니다(`DataCatalogKeyTable::collectKeyUses`). `_id` 는 문서 글을 가리키므로 문서보다 오래 두지 않는다.
     */
    struct DataCatalogKeyUse
    {
        const DataCatalogKeyField* _pField{ nullptr };        ///< 값을 든 칸 줄
        size_t                     _ownerOffset{ 0 };         ///< 칸 주인 원소의 원문 위치(`XMLNode::getSourceOffset`, 모르면 `string_view::npos`)
        string_view                _id;                       ///< 적힌 값(카탈로그 정의 원소의 쉼표 목록은 id 하나씩, 씬 칸은 값 하나)
        bool                       _bCatalogElement{ false }; ///< 카탈로그 정의 원소(`DataCatalogKeyElement`)의 속성이면 true. 적힌 이름은 `DataCatalogKeyTable::findElementAttribute`, 아니면 칸 이름이다
    };

    /**
     * @struct DataCatalogKeyStruct
     * @brief 구조체 칸 한 줄입니다 — 씬 · 프리팹에서 구조체 칸 하나는 형식 이름이 아니라 칸 이름의 원소로 적혀(`<_eliteEnemyType>`) 쿠커가 원소 이름으로 주인을 찾을 수 없다.
     *        이 줄이 "`_owner` 원소 아래 `_field` 원소는 `_type` 이다" 를 알린다.
     */
    struct DataCatalogKeyStruct
    {
        string_view _owner; ///< 칸을 가진 리플렉션 형식 이름
        string_view _field; ///< 구조체 칸 이름(자식 원소 이름)
        string_view _type;  ///< 칸의 구조체 형식 이름(그 형식의 칸 · 구조체 칸 줄이 다시 걸린다)
    };

    /**
     * @struct DataCatalogKeyElement
     * @brief 정의 형식 ↔ 카탈로그 원소 연결 한 줄입니다 — 카탈로그 정의(`MechPartDef`)는 카탈로그 글에 형식 이름이 아니라 원소 이름(`<Part>`)으로 적혀, 정의의 카탈로그 키 칸(무기 → 탄)을
     *        쿠커가 찾으려면 이 연결이 필요하다. 정의의 칸은 속성으로 적히고 목록은 쉼표 목록이다(`XMLFields`).
     */
    struct DataCatalogKeyElement
    {
        string_view _type;    ///< 정의 형식 이름(`DataCatalogKeyField::_owner`)
        string_view _catalog; ///< 카탈로그 루트 원소 이름
        string_view _path;    ///< 원소 경로 — 루트의 자식부터 '/' 로 잇는다
    };

    /**
     * @struct DataCatalogKeyDerived
     * @brief 물려받은 형식 한 줄입니다 — 씬 · 프리팹의 원소 이름은 가장 아래 형식이라, 바탕의 칸 · 구조체 칸 줄을 찾으려면 이 연결이 필요하다.
     */
    struct DataCatalogKeyDerived
    {
        string_view _type; ///< 물려받은 리플렉션 형식 이름
        string_view _base; ///< 바탕 형식 이름(다시 물려받은 형식일 수 있다)
    };

    /**
     * @struct DataCatalogKeyAction
     * @brief 키 칸을 받는 행동 한 줄입니다 — 행동의 칸은 원소가 아니라 글(`world.travel(mine, gate)`)이나 행동을 적은 원소의 속성(`<Action task="world.travel" world="mine"/>`)으로 적힌다.
     */
    struct DataCatalogKeyAction
    {
        string_view _action;    ///< 행동 이름(`SW_GAME_ACTION`)
        string_view _type;      ///< 칸 구조체 형식 이름(`DataCatalogKeyField::_owner`)
        string_view _paramText; ///< 칸 구조체의 칸 이름 전부(속성 철자, 선언한 차례, 쉼표로 잇는다) — 이름 없이 차례로 적은 인자의 칸을 찾는다
    };

    /**
     * @struct DataCatalogKeyRows
     * @brief 카탈로그 키 줄 한 벌입니다. 빌드가 만든 상수 배열(`CatalogKeyTable.gen.h`)을 가리키므로 멤버로 들고 있어도 된다.
     */
    struct DataCatalogKeyRows
    {
        span<const DataCatalogKeyTarget>  _listTarget;
        span<const DataCatalogKeyField>   _listField;
        span<const DataCatalogKeyStruct>  _listStruct;
        span<const DataCatalogKeyElement> _listElement;
        span<const DataCatalogKeyDerived> _listDerived;
        span<const DataCatalogKeyAction>  _listAction{};
    };

    /**
     * @class DataCatalogKeyTable
     * @brief 카탈로그 키 줄 한 벌과 그 줄로 문서를 훑는 함수입니다. 만든 뒤에는 바꾸지 않는다(쿠킹 작업이 나란히 불러도 된다).
     */
    class SW_DEV_TOOLS_API DataCatalogKeyTable
    {
    public:
        explicit DataCatalogKeyTable( const DataCatalogKeyRows& rows )
            : _rows{ rows }
        {
        }

        /** @brief 빌드가 구운 줄의 표입니다. 줄은 상수 배열을 가리켜 값으로 들고 다녀도 싸다. */
        [[nodiscard]] static DataCatalogKeyTable makeBuilt();

        /** @brief 카탈로그 키 줄입니다. */
        const DataCatalogKeyRows& getRows() const { return _rows; }
        /** @brief 항목 종류 @p tag 의 줄입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const DataCatalogKeyTarget* findKeyTarget( string_view tag ) const;
        /** @brief 칸 줄 @p field 가 카탈로그 원소에서 쓰는 속성 이름입니다(칸 이름에서 `_` 를 뗀 것). */
        [[nodiscard]] static string findElementAttribute( const DataCatalogKeyField& field );
        /**
         * @brief 카탈로그 루트 @p root 에서 항목 종류 @p target 의 항목 id 를 @p inoutListID 뒤에 더합니다(경로 `_entry` 를 따라간다, 빈 id 는 뺀다). 루트가 항목 원소면 그 항목 하나다.
         */
        static void collectEntryIDs( const XMLNode& root, const DataCatalogKeyTarget& target, vector<string_view>& inoutListID );
        /**
         * @brief 문서 루트 @p root 아래에서 칸 줄(`DataCatalogKeyField`)이 가리키는 키 값을 모두 @p inoutListUse 뒤에 더합니다.
         * @details 씬 · 프리팹의 칸 주인 원소, 원소 줄이 이은 카탈로그 정의 원소, 속성 · 글에 적힌 행동의 인자를 보고 물려받음 · 구조체 줄을 따라간다. 빈 키는 적지 않은 것이라 넘기지 않는다.
         *          쿠커의 키 검사(`DataCatalogKeyCheck`)와 쓰는 것만 담는 고르기(`PackDependencySet::Graph`)가 같은 함수로 칸을 찾는다.
         */
        void collectKeyUses( const XMLNode& root, vector<DataCatalogKeyUse>& inoutListUse ) const;

    private:
        /** @brief 물려받은 형식 @p type 의 줄입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] const DataCatalogKeyDerived* findKeyDerived( string_view type ) const;
        /** @brief @p node 와 그 아래 원소를 모두 훑어 칸 주인 원소의 값을 모읍니다. */
        void collectUses( const XMLNode& node, vector<DataCatalogKeyUse>& inoutListUse ) const;
        /**
         * @brief 형식 @p typeName 과 그 바탕 형식들(`DataCatalogKeyDerived`)의 원소 @p node 에서 칸 줄의 값을 모읍니다. 구조체 칸 줄이면 그 자식 원소를 그 형식으로 다시 본다.
         * @param bCatalogElement 카탈로그 정의 원소(`DataCatalogKeyElement`)다. 칸은 속성 이름(`findElementAttribute`)으로 찾고 목록은 쉼표 목록이다.
         */
        void collectTypedUses( const XMLNode& node, string_view typeName, bool bCatalogElement, vector<DataCatalogKeyUse>& inoutListUse ) const;
        /** @brief 원소 @p node 의 값 @p text(속성 하나나 원소 글)에 적힌 행동 목록에서 키 칸의 인자를 모읍니다. 괄호가 없는 행동은 인자를 @p node 의 속성에서 찾는다. */
        void collectActionUses( const XMLNode& node, string_view text, vector<DataCatalogKeyUse>& inoutListUse ) const;

    private:
        DataCatalogKeyRows _rows;
    };

    /**
     * @struct DataCatalogTextFilter
     * @brief 글 하나를 파싱하기 전에 참조 규칙 표가 볼 글인지 거르는 쿠커의 앞검사입니다. 거짓 양성은 파싱이 가른다.
     */
    struct SW_DEV_TOOLS_API DataCatalogTextFilter
    {
        /** @brief 글 @p text 의 어딘가에 규칙이 있는 루트(`<루트`)가 적혔으면 true 입니다. 루트를 가리지 않는 줄(`root="*"`)은 그 줄의 항목 원소(`<Pattern`)로 고른다. */
        [[nodiscard]] static bool isRootMentioned( const DataCatalogReferenceRules& rules, string_view text );
        /** @brief 글 @p text 의 어딘가에 쿠킹하는 루트(`DataCatalogReferenceRules::isCookedRoot`)가 적혔으면 true 입니다. */
        [[nodiscard]] static bool isCookedRootMentioned( const DataCatalogReferenceRules& rules, string_view text );
    };

    /**
     * @class DataCatalogKeyCheck
     * @brief 씬 · 프리팹의 카탈로그 키 칸이 쿠킹하는 팩들의 카탈로그 항목을 가리키는지 봅니다 — 쿠커가 모든 도메인의 데이터 글을 한 번씩 넘깁니다.
     * @details 문서마다 `addDocument` 로 넘기면 카탈로그 루트면 항목 id 를 모으고, 칸 주인 원소(어느 깊이든)면 칸 값을 모은다. 다 넘긴 뒤 `validate` 가 대조하므로
     *          글의 차례(씬이 카탈로그보다 먼저)와 팩 경계(게임 씬이 `common` 카탈로그를 가리킴)에 기대지 않는다. 카탈로그는 펼친(`_base`) 글을 넘긴다.
     *          대조는 "그 종류의 어느 카탈로그 파일에든 있다" 이다(칸은 id 만 들고 어느 파일인지 모른다). 쓰는 쪽이 고른 한 벌에 없는 것은 시작할 때 런타임
     *          (`GameCatalog::validateKey`)가 오류로 멈춘다.
     */
    class SW_DEV_TOOLS_API DataCatalogKeyCheck
    {
    public:
        explicit DataCatalogKeyCheck( const DataCatalogKeyTable& table );

        /** @brief 글 @p text 에 항목 종류의 카탈로그 루트나 칸 주인 원소(`<이름`), 키를 받는 행동의 이름이 적혔으면 true 입니다 — 파일마다 파싱하지 않고 거르는 앞검사다. */
        [[nodiscard]] bool isMentioned( string_view text ) const;
        /** @brief 문서 하나를 넘깁니다. 카탈로그 루트면 항목 id 를, 칸 주인 원소면 칸 값을 모은다. */
        void addDocument( const XMLNode& root, string_view sourceName );
        /** @brief 모은 칸 값마다 그 종류의 항목이 있는지 봅니다. 없으면 하나마다 `DataCatalogKey.UnknownEntry` 를 남기고 false 입니다. */
        [[nodiscard]] bool validate() const;

    private:
        /** @brief 칸 값 하나입니다. */
        struct KeyUse
        {
            const DataCatalogKeyField* _pField;
            string                     _id;
            string                     _sourceName;
        };

    private:
        DataCatalogKeyTable                               _table;
        unordered_map<string_view, unordered_set<string>> _mapTagID; ///< 항목 종류(`_table` 의 줄 글) → 모은 항목 id
        vector<KeyUse>                                    _listUse;  ///< 모은 칸 값(넘긴 차례)
    };
} // namespace sw
