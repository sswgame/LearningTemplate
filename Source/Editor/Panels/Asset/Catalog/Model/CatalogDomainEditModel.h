/**
 * @file CatalogDomainEditModel.h
 * @brief 카탈로그 XML 한 종류를 그 데이터의 뜻(기술의 프레임 · 일정의 칸 · 채보의 노트 · 코스의 조절점)으로 고치는 편집 모델의 기반입니다. ImGui 를 모릅니다.
 * @details 원문 · 되돌리기 · 저장 지점은 카탈로그 창과 같은 `CatalogFileSession`(`CatalogDocument`)이 든다 — 주석 · 들여쓰기를 지키는 원문 편집은 한 벌이다.
 *          파생은 둘만 채운다: 글을 런타임 로더로 읽기(`loadRuntime`)와 원문 · 런타임 값에서 화면 행 짓기(`rebuildRows`).
 *          편집은 고친 원문 후보를 먼저 런타임 로더로 읽어 보고, 읽히고 새 경고가 없는 글만 되돌리기 한 단계로 넣는다(`commitEdit`). 그래서 이 모델로 고친 문서는 늘 게임이 읽는 글이고,
 *          값의 범위 · 참조 규칙을 편집기가 다시 적지 않는다(판정은 로더 하나). 언리얼 에셋 편집기가 받지 못하는 값을 되돌리는 것과 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Panels/Asset/Catalog/Model/CatalogFileSession.h"
#include "Editor/Shell/Widget/Model/EditorTimelineState.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct AssetTypeDesc;
    struct EnumInfo;
    struct TypeInfo;
} // namespace sw

namespace sw::editor
{
    /** @brief 원소 하나의 속성을 적거나 빼는 고침입니다(`CatalogDomainEditModel::editElements`). */
    struct CatalogElementAttribute
    {
        int32            _element{ 0 };
        string           _name{};
        optional<string> _value{}; ///< 비어 있으면 속성을 뺀다(로더가 기본값으로 읽는다)
    };

    /** @brief 문서가 반사 칸을 적는 속성 이름의 규칙입니다. */
    ENUM()
    enum class CatalogFieldNaming : uint8
    {
        Attribute, ///< 카탈로그의 속성 이름(`XMLFields::getAttributeName` — `_teamSize` 는 `teamSize`)
        Member,    ///< 반사 XML 에셋(`ReflectedXMLAsset`)의 속성 이름 — 칸 이름 그대로(`_time`)
    };

    /** @brief 반사 칸 하나를 고치는 위젯의 갈래입니다. */
    ENUM()
    enum class CatalogFieldType : uint8
    {
        Text,
        Flag,  ///< 불리언
        Enum,  ///< 등록한 열거형
        Asset, ///< 에셋 참조(`AssetRef<T>` · `DataPath`). 칸은 경로를 보이고 파일에는 GUID 참조를 적는다
    };

    /** @brief 원소 하나의 반사 칸 한 줄입니다(`CatalogDomainEditModel::collectFieldRows`). 그린 뒤 편집 명령이 런타임 사본을 바꿔도 이 줄은 남는다. */
    struct CatalogFieldRow
    {
        string           _name{};                         ///< 문서의 속성 이름이자 화면 이름표(데이터 철자라 번역하지 않는다)
        string           _text{};                         ///< 문서에 적힌 글. 적지 않은 칸은 런타임 값(기본값)의 글이다
        string           _tooltip{};                      ///< 칸 설명(`PROPERTY( Tooltip )`). 없으면 비어 있다
        const EnumInfo*  _pEnum{ nullptr };               ///< `Enum` 갈래의 열거형
        int64            _value{ 0 };                     ///< `Enum` 의 값, `Flag` 의 0 · 1
        CatalogFieldType _type{ CatalogFieldType::Text }; ///< 그릴 위젯
    };

    /**
     * @brief 반사 칸 줄로 고칠 원소 하나와 그 줄이 읽을 런타임 값입니다(`collectFieldRows` · `CatalogDomainPanel::drawFieldRows` 의 인자 묶음). 값은 다음 편집 명령까지 유효하다.
     * @details 고른 것의 종류에 따라 정의 형식이 갈리는 모델(카트의 표지 종류, 채보의 변속 · 정지 · 변박)이 창에 한 번에 건넨다 — 창이 종류로 형식을 다시 고르지 않는다.
     */
    struct CatalogFieldSource
    {
        const TypeInfo* _pType{ nullptr };  ///< 원소를 읽는 런타임 정의의 형식
        const void*     _pValue{ nullptr }; ///< 그 원소를 읽은 런타임 값
        int32           _element{ 0 };      ///< 원소 번호
    };

    /**
     * @class CatalogDomainEditModel
     * @brief 파일 머리말 참고.
     */
    class SW_EDITOR_API CatalogDomainEditModel
    {
    public:
        CatalogDomainEditModel( const CatalogDomainEditModel& )            = delete;
        CatalogDomainEditModel& operator=( const CatalogDomainEditModel& ) = delete;

        /** @brief 에셋 @p path 의 파일을 읽어 엽니다(`CatalogFileSession::loadDocument`). 읽지 못하면 `Invalid` 이고 열린 파일 · 행은 그대로입니다. */
        [[nodiscard]] ReadResult loadDocument( string_view path );
        /** @brief 글 @p text 를 엽니다(테스트 · 파일 없는 사본). 런타임 로더가 읽으면 true 입니다. */
        [[nodiscard]] bool load( string_view text );
        /** @brief 원문이 통째로 바뀐 뒤(되돌리기 · 저장한 글로 되돌리기) 런타임 사본과 행을 다시 짓습니다. 편집 명령은 스스로 맞춘다. */
        void rebuild();
        /**
         * @brief 소수 @p decimalCount 자리로 보인 값 @p current 의 칸에 @p entered 를 확정한 것이 편집이면 true 입니다.
         * @details 고치지 않고 Enter 만 치면 칸은 보인 글(자리가 잘린 값)을 돌려준다. 그것을 편집으로 받으면 데이터의 소수가 줄어든다.
         */
        [[nodiscard]] static bool isNewEntry( float32 entered, float32 current, int32 decimalCount );

        /**
         * @brief 원소 @p element 를 읽은 런타임 값 @p pValue(형식 @p type)의 칸을 선언 순서로 @p outListRow 에 모읍니다(먼저 비운다). 컨테이너 칸과 칸이 둘 이상인 구조체 칸은 뺀다(자식 원소는 창이 목록 · 묶음으로 그린다).
         * @details 칸의 이름 · 종류 · 기본값은 반사 정의가 정본이라 창마다 속성 이름을 다시 적지 않는다. 정의에 칸을 더하면 창에 줄이 생긴다.
         */
        void collectFieldRows( int32 element, const TypeInfo& type, const void* pValue, vector<CatalogFieldRow>& outListRow ) const;
        /**
         * @brief 칸 @p row 에 친 글 @p entered 를 원소 @p element 에 적습니다. 에셋 칸의 경로는 GUID 참조로 바꿔 적는다. 넣었으면 true 입니다.
         * @details 빈 글이면 속성을 뺀다(로더가 기본값으로 읽는다). 범위 · 규칙은 로더가 보고, 거절한 이유는 `getDocument().getError()` 다.
         */
        [[nodiscard]] bool commitField( int32 element, const CatalogFieldRow& row, string_view entered );

        /** @brief 이 모델이 고치는 에셋 종류입니다. 창이 받을 경로(`canOpenPath`)와 저장 뒤 검증의 로더(`getDocumentType`)가 여기서 온다. */
        const AssetTypeDesc& getType() const { return _type; }
        /** @brief 창이 @p assetPath 를 받는지입니다. 기본은 `getType` 의 경로이고, 여러 종류를 여는 모델이 재정의합니다. */
        [[nodiscard]] virtual bool canOpenPath( string_view assetPath ) const;
        const CatalogFileSession&  getSession() const { return _session; }
        CatalogFileSession&        editSession() { return _session; }
        const CatalogDocument&     getDocument() const { return _session.getDocument(); }
        /** @brief 지금 원문을 런타임 로더가 읽었으면 true 입니다. 아니면 행은 비어 있고 창은 까닭만 보인다(이유는 로더가 로그에 남긴다). */
        bool isRuntimeLoaded() const { return _bRuntimeLoaded != SW_FALSE; }
        /** @brief 문서의 원소 수가 런타임 값의 수와 달라 행을 비웠으면 true 입니다(`matchRuntimeCount`). 창은 까닭만 보이고 편집 명령은 거절된다. 글로만 고칠 수 있는 문서다. */
        bool hasRowMismatch() const { return _bRowMismatch != SW_FALSE; }

        /**
         * @brief 끄는 값 @p current 를 @p delta 만큼 옮겨 [@p low, @p high] 에서 멈춥니다. 값은 끄는 쪽으로만 가거나 제자리입니다.
         * @details 연 파일의 값이 이미 한계 밖이면(맞춤 걸음보다 짧은 구간) 지금 값이 한계다. 그냥 자르면 끄는 방향과 반대로 튄다.
         */
        template <typename T>
        [[nodiscard]] static constexpr T clampDrag( const T current, const T delta, const T low, const T high )
        {
            return MathUtil::clamp( current + delta, MathUtil::min( current, low ), MathUtil::max( current, high ) );
        }

    protected:
        /**
         * @brief 문서의 되돌리기를 @p stack(창의 문서 스택, 테스트는 자기 스택)에 올립니다. 스택은 이 모델보다 오래 산다.
         * @param type 고치는 에셋 종류입니다(파생의 런타임 형식 `X::kAssetType` — 프로그램이 끝날 때까지 사는 상수). 연 파일의 종류는 경로로 가리지 않고 이것으로 정한다:
         *             접미사로만 가르는 종류(채보)와 팩 매니페스트가 선언하는 종류(카트 코스)의 사본은 경로로 종류를 알 수 없어 저장 뒤 검증이 서지 않는다.
         * @param readInteraction 끄는 칸의 편집을 한 단계로 묶을 때 읽는 위젯 상호작용입니다. 창은 `EditorWidgets::getEditInteraction` 을 건다. 묶지 않으면 편집마다 한 단계다.
         * @param naming 반사 칸(`collectFieldRows`)의 속성 이름 규칙입니다.
         */
        CatalogDomainEditModel( CommandStack& stack, const AssetTypeDesc& type, CatalogDocument::InteractionDelegate readInteraction, CatalogFieldNaming naming = CatalogFieldNaming::Attribute );
        ~CatalogDomainEditModel();

        /**
         * @brief 고친 원문 후보 @p edited 를 런타임 로더가 읽으면 되돌리기 한 단계로 넣고 행을 다시 짓습니다.
         * @return 넣었으면 true 입니다. 후보를 만들지 못했거나, 로더가 읽지 못하거나, 연 파일보다 많은 경고를 낳으면(로더가 그 항목을 뺀다) 문서는 그대로이고
         *         이유는 `getDocument().getError()` 입니다.
         */
        [[nodiscard]] bool commitEdit( const expected<string>& edited );
        /** @brief 원소 @p element 의 속성 @p listAttribute 를 차례로 고칩니다(없는 속성은 더한다). 한 번이 되돌리기 한 단계입니다. */
        [[nodiscard]] bool setAttributes( int32 element, const vector<CatalogXMLNewAttribute>& listAttribute );
        /**
         * @brief 여러 원소의 속성을 고치고 원소 @p listRemovedElement 를 자식째 뺍니다. 모두가 되돌리기 한 단계입니다.
         * @details 항목을 뺄 때 그것을 가리키던 다른 원소까지 함께 고친다(방과 그 방에 닿은 연결, 스킬과 그것을 요구하던 스킬). 번호는 모두 고치기 전 문서의 것이다.
         */
        [[nodiscard]] bool editElements( const vector<CatalogElementAttribute>& listAttribute, vector<int32> listRemovedElement );
        /** @brief 원소 @p element 의 속성 @p name 을 뺍니다(로더가 기본값으로 읽는다). */
        [[nodiscard]] bool removeAttribute( int32 element, string_view name );
        /** @brief 원소 @p element 의 글 속성 @p name 을 적습니다. 빈 글이면 속성을 빼고(로더가 기본값으로 읽는다), 지금 값과 같으면 단계를 남기지 않고 false 입니다. */
        [[nodiscard]] bool setText( int32 element, string_view name, string_view value );
        /** @brief @p parent 의 마지막 자식으로 `<name …/>` 를 더합니다. */
        [[nodiscard]] bool addElement( int32 parent, string_view name, const vector<CatalogXMLNewAttribute>& listAttribute );
        /** @brief 원소 @p element 를 자식째 복사해 바로 뒤에 놓고 복사본의 속성 @p listAttribute 를 고칩니다. 모두가 되돌리기 한 단계입니다. 차례가 뜻인 목록(진동 키)의 가운데에 넣을 때 쓴다. */
        [[nodiscard]] bool duplicateElement( int32 element, const vector<CatalogXMLNewAttribute>& listAttribute );
        /** @brief 원소 @p element 를 자식째 뺍니다. */
        [[nodiscard]] bool removeElement( int32 element );

        /** @brief 수가 어긋난 표시를 내리고 `rebuildRows` 를 부릅니다. */
        void refreshRows();
        /** @brief 훑은 문서의 원소 @p element 입니다. 훑지 못했거나 그런 번호가 없으면 nullptr 입니다. */
        const CatalogXMLElement* findElement( int32 element ) const;
        /** @brief @p parent 의 자식 가운데 이름이 @p name 인 원소 번호를 문서 순서로 모읍니다(먼저 비운다). 런타임 값(읽은 순서)과 번호로 짝짓는다. */
        void collectChildren( int32 parent, string_view name, vector<int32>& outListElement ) const;
        /** @brief 반사 XML 의 배열 칸 @p containerName(`<_listKey>`)에 든 항목 원소를 문서 순서로 모읍니다(먼저 비운다). 조건(`<_when>`)은 항목이 아니라 뺀다. 칸을 적지 않은 문서면 비어 있습니다. */
        void collectItems( int32 parent, string_view containerName, vector<int32>& outListElement ) const;
        /**
         * @brief 번호로 짝짓는 두 목록(문서의 원소 · 런타임 값)의 수가 같으면 true 입니다. 다르면 `hasRowMismatch` 를 켜고 false 이니, 부른 `rebuildRows` 는 행을 모두 비운다.
         * @details 원문에는 조건(`<_when _op="Remove">`)이 뺀 원소가 그대로 있지만 런타임 값에는 없다 — 그대로 짝지으면 뒤의 행이 다른 항목의 값을 보이고 끝 행은 목록 밖을 읽는다.
         */
        [[nodiscard]] bool matchRuntimeCount( size_t elementCount, size_t runtimeCount );
        /** @brief 원소 속성 @p name 을 수로 읽습니다. 속성이 없거나 수가 아니면 비어 있습니다(없을 때의 값은 부르는 쪽이 정의(`…Def`)의 기본값으로 정한다). */
        [[nodiscard]] static optional<float32> findNumber( const CatalogXMLElement& element, string_view name );
        /** @brief 속성 @p name 에 실수 @p value 를 가장 짧은 글로 적습니다. */
        [[nodiscard]] static CatalogXMLNewAttribute makeNumber( string_view name, float32 value );
        /** @brief 속성 @p name 에 정수 @p value 를 적습니다. */
        [[nodiscard]] static CatalogXMLNewAttribute makeInteger( string_view name, int64 value );
        /** @brief 원소 @p listElement 의 속성 @p name 이 아직 쓰지 않은 글입니다 — @p base, 겹치면 `<base>_2` 부터 번호를 붙입니다(새 항목의 id). */
        [[nodiscard]] string makeUniqueText( const vector<int32>& listElement, string_view name, string_view base ) const;
        /** @brief 쓴 이름 @p listUsed 와 겹치지 않는 이름입니다(규칙은 `makeUniqueText` 와 같다). 문서에 없는 이름(부모 파일에서 물려받은 항목)까지 피할 때 쓴다. */
        [[nodiscard]] static string makeUniqueName( const vector<string_view>& listUsed, string_view base );

        /**
         * @brief 구간 [@p inoutBegin, @p inoutEnd] 를 시간축이 알려 준 끌기 대상 @p target 대로 @p delta 만큼 끕니다(`IEditorTimelineTrackSource::onSectionMoved` 의 값 그대로).
         * @details 가장자리는 반대쪽 끝에서 @p minLength 안으로 들어가지 않고, 통째(구간 안쪽 · 고른 키)로 끌면 길이가 그대로입니다. 두 끝은 [@p low, @p high] 안에 머뭅니다.
         */
        template <typename T>
        static constexpr void dragSpan( T& inoutBegin, T& inoutEnd, const EditorTimelineDragTarget target, const T delta, const T low, const T high, const T minLength )
        {
            switch ( target )
            {
                case EditorTimelineDragTarget::SectionBegin:
                {
                    inoutBegin = clampDrag( inoutBegin, delta, low, inoutEnd - minLength );
                    break;
                }
                case EditorTimelineDragTarget::SectionEnd:
                {
                    inoutEnd = clampDrag( inoutEnd, delta, inoutBegin + minLength, high );
                    break;
                }
                case EditorTimelineDragTarget::Keys:
                case EditorTimelineDragTarget::Section:
                {
                    const T shift = MathUtil::clamp( delta, low - inoutBegin, high - inoutEnd );
                    inoutBegin += shift;
                    inoutEnd += shift;
                    break;
                }
            }
        }

    private:
        /** @brief 원문 @p text 에서 원소들의 속성을 차례로 고친 원문입니다. 없는 원소 · 고칠 수 없는 속성이면 그 이유입니다. */
        [[nodiscard]] static expected<string> applyAttributes( string text, const vector<CatalogElementAttribute>& listAttribute );
        /**
         * @brief 원소 @p element 의 반사 칸 @p name 을 @p text 로 적습니다(`commitField` 가 부른다). 기본은 `setText` 입니다.
         * @details 한 칸이 다른 칸 · 자식 원소를 틀리게 만드는 종류(초기화 주기와 시즌 목록)가 재정의해 함께 고친다 — 모두 되돌리기 한 단계다.
         */
        [[nodiscard]] virtual bool setField( int32 element, string_view name, string_view text ) { return setText( element, name, text ); }
        /** @brief 글 @p text 를 이 종류의 런타임 로더로 읽어 파생이 든 사본에 놓습니다. 읽지 못하면 false 이고 사본은 그대로입니다. */
        [[nodiscard]] virtual bool loadRuntime( string_view text ) = 0;
        /** @brief 열린 문서의 에셋 종류입니다(저장 뒤 검증의 로더). 여러 종류를 여는 모델이 재정의해 문서를 보고 고른다. */
        [[nodiscard]] virtual const AssetTypeDesc& getDocumentType() const { return _type; }
        /** @brief 지금 원문 · 런타임 사본에서 화면 행을 다시 짓습니다. `isRuntimeLoaded` 가 false 면 비운다. */
        virtual void rebuildRows() = 0;
        /** @brief 글 @p text 를 `loadRuntime` 으로 읽고, 그동안 로더가 남긴 경고 · 오류 줄을 @p outListWarning 에 담습니다(비우고 채운다). */
        [[nodiscard]] bool readWithLoader( string_view text, vector<string>& outListWarning );

    private:
        CatalogFileSession   _session;
        const AssetTypeDesc& _type;               ///< 고치는 에셋 종류(`getType`)
        uint32               _loaderWarningCount; ///< 지금 원문을 읽으며 로더가 남긴 경고 수. 편집이 이보다 많은 경고를 낳으면 넣지 않는다
        CatalogFieldNaming   _fieldNaming;        ///< 반사 칸의 속성 이름 규칙
        uint8                _bRuntimeLoaded : 1; ///< 지금 원문을 런타임 로더가 읽었다
        uint8                _bRowMismatch   : 1; ///< 문서의 원소 수가 런타임 값의 수와 다르다(`hasRowMismatch`)
    };

    /**
     * @class CatalogRuntimeEditModel
     * @brief 런타임 형식 @p TRuntime 의 사본을 들고 `loadRuntime` 을 그 형식의 로더로 닫는 층입니다. 편집 모델은 이 형식을 물려받고 `rebuildRows` 만 채웁니다.
     * @tparam TRuntime 고치는 에셋의 런타임 형식. 에셋 종류 `kAssetType` 과 `loadFromDetachedText( 글, 종류 이름표 )` 를 가집니다
     */
    template <typename TRuntime>
    class CatalogRuntimeEditModel : public CatalogDomainEditModel
    {
    protected:
        CatalogRuntimeEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction, CatalogFieldNaming naming = CatalogFieldNaming::Attribute )
            : CatalogDomainEditModel{ stack, TRuntime::kAssetType, std::move( readInteraction ), naming }
            , _runtime{}
        {
        }
        ~CatalogRuntimeEditModel() = default;

    private:
        [[nodiscard]] bool loadRuntime( string_view text ) final { return _runtime.loadFromDetachedText( text, getSession().getTypeLabel() ); }

    protected:
        TRuntime _runtime; ///< 지금 원문을 런타임 로더로 읽은 사본. 읽지 못한 원문이면 파생의 `rebuildRows` 가 비운다
    };
} // namespace sw::editor
