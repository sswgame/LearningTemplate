/**
 * @file AbilityCatalogEditModel.h
 * @brief 어빌리티 카탈로그(`*.abilities.xml`) 편집 모델 — 항목(이펙트 · 어빌리티 · 어빌리티 세트 · 큐) 목록, 항목 사이의 참조(쓰는 쪽 · 쓰이는 쪽), 풀리지 않은 참조 · 겹친 id, 참조 바꾸기 · 항목 더하기 · 복제. ImGui 를 모릅니다.
 * @details 열린 파일의 상태(원문 · 상태 줄 · 검증 결과)는 카탈로그 창과 같은 `CatalogFileSession`(`CatalogDocument`)이 든다 — 주석 · 들여쓰기 · `_base` 상속을 지키는 원문 편집이 한 벌이다. 형식은 런타임 로더(`AbilityCatalog`)가 읽는 그대로이고
 *          새 형식 · 사본을 두지 않는다. 참조의 뜻은 로더의 것이다: 어빌리티 `cost` · `cooldown` 은 이펙트, 세트의 `<Ability id>` 는 어빌리티 · `<Effect id>` 는 이펙트, `_base` 는 같은 종류.
 *          `<Param text>` 는 클래스가 이름으로 읽는 값이라(예: `damageEffect`) 이펙트 id 와 같을 때만 연결로 보이고 문제로 세지 않는다. 큐 태그(`<Cue tag>`)는 가장 가까운 조상 태그의
 *          `<AbilityCue>` 로 이어지며 없어도 이벤트만 나가므로 문제가 아니다. 큐가 다른 큐를 부르는 항목(`<Item type="Cue" tag>`)은 같은 길로 이어지되 없으면 로더가 거절하므로 문제다. 언리얼 GAS 의 GameplayEffect · Ability 에셋 편집기와 Reference Viewer 를 한 화면에 둔 것과 같다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogFileSession.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 카탈로그 항목의 종류입니다. 열거자 옆 글(`Text`)은 루트 아래 원소 이름입니다(`AbilityCatalog::loadRoot` 가 읽는 이름, `AbilityCatalogEditModel::getElementName`). */
    ENUM()
    enum class AbilityEntryType : uint8
    {
        Effect       ENUMERATOR( DisplayName = "Effects", Text = "AbilityEffect" ) = 0,    ///< `<AbilityEffect id>`
        Ability      ENUMERATOR( DisplayName = "Abilities", Text = "Ability" ),            ///< `<Ability id class>`
        AbilitySet   ENUMERATOR( DisplayName = "Ability sets", Text = "AbilitySet" ),      ///< `<AbilitySet id>`
        Presentation ENUMERATOR( DisplayName = "Cue presentations", Text = "AbilityCue" ), ///< `<AbilityCue tag>`
        Count,
    };

    /**
     * @class AbilityCatalogEditModel
     * @brief 파일 머리말 참고.
     * @details 파일을 읽지 못하면 `Invalid` 이고 열린 카탈로그 그대로다. 읽은 글은 잘 짜이지 않았어도 연다(원문 오류를 보인다).
     */
    REFLECT( DevReflect )
    class AbilityCatalogEditModel
    {
    public:
        /** @brief 항목 하나입니다. */
        struct Entry
        {
            string           _id{};    ///< id(큐는 태그)
            int32            _element; ///< 원문의 원소 번호(`CatalogXMLText`). 읽을 때 채운다
            AbilityEntryType _type{ AbilityEntryType::Effect };
            bool             _bHasIssue{ false }; ///< 이 항목에 문제가 하나라도 있다. 문제를 모을 때 채운다(목록이 프레임마다 문제 표를 훑지 않게)
        };

        /** @brief 항목 사이의 참조 하나입니다. 원문의 어느 원소 · 속성에 적혔는지와 가리키는 곳입니다. */
        struct Reference
        {
            string           _attribute;      ///< 적힌 속성(`cost` · `cooldown` · `id` · `text` · `_base` · `tag`)
            string           _label;          ///< 보일 이름(`cost`, `set ability`, `param damageEffect` …)
            string           _targetID;       ///< 가리키는 id(물려받은 값 포함)
            int32            _from;           ///< 쓰는 항목 번호
            int32            _element;        ///< 값이 적힌(또는 적을) 원소 번호
            optional<int32>  _target;         ///< 가리키는 항목 번호. 풀리지 않으면 비어 있다
            AbilityEntryType _targetType;     ///< 가리켜야 할 종류
            uint8            _bRequired  : 1; ///< 풀리지 않으면 로더가 경고 · 실패하는 참조
            uint8            _bInherited : 1; ///< 이 항목이 적지 않고 `_base` 에서 물려받은 값

            Reference();
        };

        /** @brief 문제 하나입니다(현지화한 한 문장, 그 항목 옆에 보인다). */
        struct Issue
        {
            string _message{};
            int32  _entry; ///< 문제가 난 항목 번호(만들 때 채운다)
        };

        REFLECT_BODY( DevReflect );
        /**
         * @brief 문서의 되돌리기를 @p stack(어빌리티 카탈로그 창의 문서 스택)에 올립니다. 스택은 이 모델보다 오래 산다.
         * @param pInheritanceSource 항목 `_base` 의 부모 파일을 읽는 곳입니다(창의 읽기 자리). 없으면 원문만 봅니다. 소유하지 않습니다.
         */
        explicit AbilityCatalogEditModel( CommandStack& stack, DataInheritanceSource* pInheritanceSource = nullptr );
        AbilityCatalogEditModel( const AbilityCatalogEditModel& )            = delete; // 문서의 되돌리기 콜백이 이 모델을 가리킨다
        AbilityCatalogEditModel& operator=( const AbilityCatalogEditModel& ) = delete;

        /** @brief @p assetPath 가 루트 원소가 `AbilityCatalog::kXMLRootName` 인 XML 문서면 true 입니다. */
        [[nodiscard]] static bool isDocumentPath( string_view assetPath );

        /** @brief 에셋 @p path 의 파일을 읽어 엽니다(`CatalogFileSession::loadDocument`). 읽지 못하면 `Invalid` 이고 열린 파일 · 항목은 그대로입니다. 상태 줄에 연 결과를 적습니다. */
        [[nodiscard]] ReadResult loadDocument( string_view path );
        /** @brief 원문을 읽습니다(테스트). 형식이 깨졌으면 false 이고 `getDocument().getError()` 에 이유가 있습니다(원문은 남는다). */
        [[nodiscard]] bool        load( string_view text );
        const CatalogFileSession& getSession() const { return _session; }
        CatalogFileSession&       editSession() { return _session; }
        const CatalogDocument&    getDocument() const { return _session.getDocument(); }
        /** @brief 원문이 바뀐 뒤 항목과 참조를 다시 만듭니다. 편집 명령은 스스로 부르고, 되돌리기 · 다시 하기는 문서의 적용 콜백(`CatalogDocument::setUndoAppliedDelegate`)이 부른다. */
        void rebuild();

        const vector<Entry>&     getEntries() const { return _listEntry; }
        const vector<Reference>& getReferences() const { return _listReference; }
        const vector<Issue>&     getIssues() const { return _listIssue; }
        /** @brief 종류의 원소 이름입니다(`AbilityEffect` …). */
        static const utf8* getElementName( AbilityEntryType type );
        /** @brief 어빌리티가 이펙트 id 로 가리키는 비용 · 쿨다운의 속성 이름입니다(`AbilityParams` 의 칸). 창은 그 런타임 헤더를 include 할 수 없어 여기서 받는다. */
        [[nodiscard]] static string getCostAttributeName();
        [[nodiscard]] static string getCooldownAttributeName();
        /** @brief @p entry 가 쓰는 참조 번호들입니다(먼저 비운다). */
        void collectReferencesFrom( int32 entry, vector<int32>& outListReference ) const;
        /** @brief @p entry 를 가리키는 참조 번호들입니다(쓰이는 곳, 먼저 비운다). */
        void collectReferencesTo( int32 entry, vector<int32>& outListReference ) const;
        /** @brief 종류 @p type 의 id 들입니다(참조 고르기 목록). */
        void collectIDs( AbilityEntryType type, vector<string>& outListID ) const;

        /**
         * @brief 참조 @p reference 를 @p targetID 로 바꿉니다. 빈 글이면 그 칸을 비웁니다(어빌리티의 `cost=""` 처럼 부모의 값을 지우는 것도 적힌 빈 값이다).
         * @return 바뀌었으면 true 입니다. 실패하면 `getDocument().getError()` 에 이유가 있습니다.
         */
        [[nodiscard]] bool setReference( int32 reference, string_view targetID );
        /** @brief 어빌리티에 비용 · 쿨다운 칸이 없을 때 적습니다(@p attribute 는 `cost` · `cooldown`). */
        [[nodiscard]] bool setAbilityEffectSlot( int32 entry, string_view attribute, string_view effectID );
        /** @brief 세트 @p entry 에 `<Ability id>` 또는 `<Effect id>` 를 더합니다. */
        [[nodiscard]] bool addSetMember( int32 entry, AbilityEntryType memberType, string_view id );
        /** @brief 종류의 새 항목(겹치지 않는 id)을 끝에 더하고 그 항목 번호를 돌려줍니다. 실패하면 이유를 돌려줍니다(문서 오류는 `getDocument().getError()`). */
        [[nodiscard]] expected<int32> addEntry( AbilityEntryType type );
        /** @brief 항목을 복제합니다(`<id>_copy`). 새 항목 번호이고, 번호가 틀리거나 문서가 복제를 받지 않으면 비어 있습니다. */
        [[nodiscard]] optional<int32> duplicateEntry( int32 entry );
        /**
         * @brief 지금 원문을 런타임 로더(`AbilityCatalog::loadFromDetachedText`)로 읽어 보고 결과를 세션에 남깁니다(`CatalogFileSession::onValidated`). @p assetPath 는 로그 · 상속 해석에 쓴다.
         * @details 읽히면 통과입니다. 실패 이유는 로더가 로그에 남겨 까닭 줄은 안내 한 줄입니다.
         */
        void validateSavedFile( string_view assetPath );
        /** @brief 항목을 지웁니다. 다른 항목이 가리키면(필수 참조) 지우지 않고 false 입니다 — 지우면 그 항목이 로드에서 풀리지 않는다. */
        [[nodiscard]] bool removeEntry( int32 entry );

    private:
        void collectEntries();
        void collectReferences();
        void collectIssues();
        /** @brief 항목의 속성 값입니다. 적지 않았으면 물려받은 값입니다. 둘 다 없으면 false 입니다. */
        [[nodiscard]] bool tryGetValue( int32 element, string_view attribute, string& outValue, bool& outbInherited ) const;
        void               addReference( int32 from, int32 element, string_view attribute, string_view label, AbilityEntryType targetType, bool bRequired );
        /**
         * @brief 원소 @p element 의 `tag` 를 큐 참조로 더합니다. 가장 가까운 조상 태그의 연출을 가리킨다(런타임 `AbilityCatalog::findCue` 와 같다).
         * @details 선언되지 않은 태그는 런타임 로더가 거절하니 가리킬 연출이 없다.
         */
        void addCueReference( int32 from, int32 element, bool bRequired );
        /** @brief 종류와 id 의 항목 번호입니다. 없으면 비어 있습니다. */
        FUNCTION( TestCallable )
        optional<int32> findEntry( AbilityEntryType type, string_view id ) const;

    private:
        CatalogFileSession _session;
        vector<Entry>      _listEntry;
        vector<Reference>  _listReference;
        vector<Issue>      _listIssue;
        /** @brief 종류마다 id → 처음 나온 항목 번호입니다(`collectEntries` 가 채운다). 참조 · 겹친 id 검사가 항목마다 목록을 훑지 않게 한다. */
        EnumArray<AbilityEntryType, unordered_map<string, int32>> _arrMapEntryByID;
    };
} // namespace sw::editor
