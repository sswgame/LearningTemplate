/**
 * @file XMLDocument.h
 * @brief 리플렉션 없이 XML 을 파싱하고 탐색합니다. 콘텐츠 테이블, 맵, 툴에서 씁니다.
 * @note 리플렉션 객체 그래프는 XMLSerializer 를 사용합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogRecord.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Content/AssetID.h"

namespace sw
{
    class ValidationContext;
    class XMLDocument; // Windows SDK msxml.h 의 전역 XMLDocument 대신 이것을 friend 로 찾게 먼저 선언한다
    class XMLChildRange;

    struct AssetComposeContext;
    class AssetReadOrigin;

    /** @brief 목록 원소 태그(`<_listX><item>…</item></_listX>`)입니다. 리플렉션 직렬화기와 손으로 목록을 읽고 쓰는 곳이 함께 쓴다(구조체 원소는 타입 이름을 태그로 쓴다). */
    inline constexpr const utf8* kXMLItemTag = "item";
    /** @brief 맵 항목 태그입니다(`<entry key="a">`). */
    inline constexpr const utf8* kXMLEntryTag = "entry";

    /**
     * @class XMLAttribute
     * @brief XML 속성의 가벼운 핸들입니다.
     */
    class SW_API XMLAttribute
    {
    public:
        /** @brief 빈(무효) 속성 핸들을 만듭니다. */
        XMLAttribute() = default;

        /** @brief 속성이 유효하면 true 입니다. */
        bool isValid() const { return _pAttr != nullptr; }
        /** @brief isValid() 와 같습니다. */
        explicit operator bool() const { return isValid(); }

        /** @brief 속성 이름을 반환합니다. */
        const utf8* getName() const;
        /** @brief 속성 이름이 @p pName 이면 true 입니다. 비교 규칙은 `XMLNode::isSameName` 하나입니다. */
        [[nodiscard]] bool isNamed( const utf8* pName ) const;
        /** @brief 속성 값을 반환합니다. */
        const utf8* getValue() const;
        /** @brief 다음 속성을 반환합니다. */
        XMLAttribute getNext() const;

    private:
        friend class XMLNode;
        /** @brief pugixml 속성 포인터로 핸들을 만듭니다. */
        explicit XMLAttribute( void* pAttr )
            : _pAttr{ pAttr } {}

    private:
        void* _pAttr{ nullptr };
    };

    /** @brief `XMLNode::readAttribute` · `readChild` 가 받는 값 형식 목록입니다. 형식 판정(`kIsReadableValue`) · extern 선언 · 명시적 인스턴스화가 이 한 목록을 펼친다. */
#define SW_XML_READABLE_VALUE_LIST( X ) X( int32 ) X( uint32 ) X( float32 ) X( bool ) X( string )

    /**
     * @class XMLNode
     * @brief XMLDocument 안의 가벼운 핸들입니다. clear 나 destroy 이후에는 무효가 됩니다. 글을 읽은 문서와 이진 쿠킹본(`XMLBinary`)이 같은 핸들이다 — 읽는 쪽은 가르지 않는다.
     */
    class SW_API XMLNode
    {
    public:
        /** @brief 빈(무효) 노드 핸들을 만듭니다. */
        XMLNode() = default;

        /** @brief 노드가 유효하면 true 입니다. */
        bool isValid() const { return _pNode != nullptr; }
        /** @brief isValid() 와 같습니다. */
        explicit operator bool() const { return isValid(); }

        // ------------------------------------------------------------------------------
        // 1) 읽기: 이름, 텍스트, 속성, 자식과 형제
        // ------------------------------------------------------------------------------
        /** @brief 엘리먼트 이름을 반환합니다. */
        const utf8* getName() const;
        /**
         * @brief 원소 이름이 @p pName 이면 true 입니다. 로더가 `getName()` 을 글로 견주지 않고 이것을 쓴다.
         * @details 비교 규칙은 `isSameName` 하나라 `findChild` · `findAttribute` · 모르는 이름 검사와 갈리지 않는다.
         */
        [[nodiscard]] bool isNamed( const utf8* pName ) const;
        /**
         * @brief 데이터의 원소 · 속성 이름 @p pWritten 이 코드의 이름 @p pCanonical 과 같은지입니다. 대소문자를 무시한다(`hashed_string::matchesWrittenName`, JSON 키 · 리플렉션 이름과 한 규칙).
         * @details 대소문자만 다르면 받고 철자 쌍마다 한 번 경고한다. 한 원소 안에 대소문자만 다른 두 이름이 있으면 파싱이 실패하므로 별칭은 쌓이지 않는다. nullptr 은 어느 이름과도 같지 않다.
         */
        [[nodiscard]] static bool isSameName( const utf8* pWritten, const utf8* pCanonical );
        /** @brief 원소 노드이면 true 입니다(글 · 주석 노드는 이름이 비어 있다). 자식을 `findChild()` · `findNextSibling()` 으로 훑을 때 원소만 고릅니다. */
        bool isElement() const;
        /** @brief 엘리먼트 텍스트입니다. 노드가 유효하면 빈 문자열이어도 nullptr 이 아닙니다. */
        const utf8* getText() const;
        /**
         * @brief 파싱한 원문에서 이 노드가 시작하는 바이트 위치입니다. 오류에 줄 번호를 적을 때 씁니다. 알 수 없으면(직접 만든 노드, 무효 노드) 없음입니다.
         * @details 줄 번호는 `XMLDocument::computeLineNumber( 원문, 위치 )` 로 센다. 예전에는 모를 때 -1 이라 부르는 쪽마다 `< 0` 을 따로 비교했다.
         */
        [[nodiscard]] optional<size_t> getSourceOffset() const;
        /** @brief 속성 값을 반환합니다. 없으면 nullptr 입니다. */
        const utf8* findAttribute( const utf8* pName ) const;
        /** @brief 속성이 있으면 true 입니다(값은 비어 있어도 된다). */
        [[nodiscard]] bool hasAttribute( const utf8* pName ) const { return findAttribute( pName ) != nullptr; }
        /**
         * @brief 속성 값을 문자열로 반환합니다. 없으면 빈 문자열입니다.
         * @details `string_view` 를 받는 함수(`InputKeyTable::findKeyByName` 등)에 넘길 때 쓴다. `findAttribute` 가 반환한 nullptr 로 `string_view` 를 만들면 미정의 동작(strlen)이다.
         */
        string_view getAttributeText( const utf8* pName ) const;

        /** @brief 자식 노드를 찾습니다. pName 이 nullptr 이면 첫 자식을 반환합니다. */
        XMLNode findChild( const utf8* pName = nullptr ) const;
        /** @brief 다음 형제 노드를 반환합니다. */
        XMLNode findNextSibling( const utf8* pName = nullptr ) const;
        /** @brief 자식들의 범위입니다(`XMLChildRange`). 이름이 @p pName 인 자식만, nullptr 이면 모든 자식입니다. */
        [[nodiscard]] XMLChildRange children( const utf8* pName = nullptr ) const;
        /** @brief 이름이 일치하는 자식의 텍스트를 반환합니다. */
        const utf8* findChildText( const utf8* pName ) const;

        // ------------------------------------------------------------------------------
        // 1-0) 모르는 이름 검사 — 원소가 받는 속성 · 자식 원소 표에 없는 이름을 찾고 알립니다.
        //      데이터 로더마다 적던 "표에 없는 속성이면 알림" 을 한 곳에 둬서, 모르는 이름이 조용히 기본값이 되지 않게 합니다.
        //      이름 비교는 `isSameName`(대소문자 무시)이고, 알림 문구는 하나라 로그를 같은 말로 거를 수 있습니다
        //      (`<원소> has unknown attribute '이름'` · `<원소> has unknown element <이름>`).
        // ------------------------------------------------------------------------------
        /** @brief 표 말고도 받을 이름인지 답하는 함수입니다(일정 조건 속성처럼 열린 이름). */
        using AcceptNameFunction = bool ( * )( const utf8* pName );

        /** @brief @p pName 이 @p ppKnown 에 있는지입니다. */
        static bool isKnownName( const utf8* pName, const utf8* const* ppKnown, uint32 knownCount );

        /** @brief 이 노드의 속성 중 표(와 @p pfnAlsoKnown)에 없는 이름을 @p outListName 뒤에 붙입니다. 붙인 수입니다. */
        uint32 collectUnknownAttributes( const utf8* const* ppKnown, uint32 knownCount, vector<const utf8*>& outListName, AcceptNameFunction pfnAlsoKnown = nullptr ) const;
        /** @brief 이 노드의 자식 원소 중 표에 없는 이름을 @p outListName 뒤에 붙입니다. 붙인 수입니다. */
        uint32 collectUnknownChildren( const utf8* const* ppKnown, uint32 knownCount, vector<const utf8*>& outListName ) const;

        /**
         * @brief 표(와 @p pfnAlsoKnown)에 없는 속성마다 `<원소> has unknown attribute '이름'` 을 @p context 에 오류로 적습니다(id `Xml.UnknownAttribute`).
         * @return 모두 알면 true 입니다. 첫 것에서 멈추지 않고 모두 적습니다.
         */
        [[nodiscard]] bool reportUnknownAttributes( const utf8* const* ppKnown, uint32 knownCount, ValidationContext& context, AcceptNameFunction pfnAlsoKnown = nullptr ) const;
        /** @brief 표에 없는 자식 원소마다 `<원소> has unknown element <이름>` 을 @p context 에 오류로 적습니다(id `Xml.UnknownElement`). 모두 알면 true 입니다. */
        [[nodiscard]] bool reportUnknownChildren( const utf8* const* ppKnown, uint32 knownCount, ValidationContext& context ) const;

        template <size_t Count>
        static bool isKnownName( const utf8* pName, const utf8* const ( &arrKnown )[Count] )
        {
            return isKnownName( pName, arrKnown, static_cast<uint32>( Count ) );
        }

        template <size_t Count>
        uint32 collectUnknownAttributes( const utf8* const ( &arrKnown )[Count], vector<const utf8*>& outListName, AcceptNameFunction pfnAlsoKnown = nullptr ) const
        {
            return collectUnknownAttributes( arrKnown, static_cast<uint32>( Count ), outListName, pfnAlsoKnown );
        }

        template <size_t Count>
        [[nodiscard]] bool reportUnknownAttributes( const utf8* const ( &arrKnown )[Count], ValidationContext& context, AcceptNameFunction pfnAlsoKnown = nullptr ) const
        {
            return reportUnknownAttributes( arrKnown, static_cast<uint32>( Count ), context, pfnAlsoKnown );
        }

        template <size_t Count>
        [[nodiscard]] bool reportUnknownChildren( const utf8* const ( &arrKnown )[Count], ValidationContext& context ) const
        {
            return reportUnknownChildren( arrKnown, static_cast<uint32>( Count ), context );
        }

        // ------------------------------------------------------------------------------
        // 1-1) 값 읽기 — 폴백 인자 없이. 폴백을 받던 `getAttributeInt` · `getChildFloat` 같은 읽기는 지웠다(D9).
        //      좁은 칸은 `static_cast<uint8>( … )` 로 감지 말고 `readAttributeInRange` 로 의미의 범위를 준다("256" 이 0 번 패드가 되지 않게).
        //      없으면 @p requirement 가 정한다: `Optional` 은 성공(기본값은 Def 초기값이 정하고 여기서 정하지 않는다), `Required` 는 `Xml.MissingRequired` 오류.
        //      깨지면 원소 · 이름과 함께 오류를 남기고 false 다. T 는 int32 · uint32 · float32 · bool · string 입니다.
        //      실수 묶음 · 이름 · 이름 목록은 `XMLReadUtil::readAttribute` 다(값을 두는 꼴이라 있는지는 `hasAttribute` 로 본다).
        //      오류(id 와 글)는 @p context 에 적는다. 로그는 읽기를 끝낸 자리의 `report` 다(한 읽기 안에서 로그와 문맥이 섞이지 않게).
        // ------------------------------------------------------------------------------
        /** @brief 속성 하나를 읽습니다. 읽었으면 @p outValue 에 담고, 없거나 깨졌으면 비웁니다. 성공 여부는 위 규칙입니다. */
        template <typename T>
        [[nodiscard]] bool readAttribute( const utf8* pName, Requirement requirement, optional<T>& outValue, ValidationContext& context ) const
        {
            static_assert( kIsReadableValue<T>, "XMLNode::readAttribute 는 SW_XML_READABLE_VALUE_LIST 의 형식만 읽는다" );
            T                value{};
            const ReadResult read = parseAttributeValue( pName, value, context );
            outValue              = read == ReadResult::Read ? optional<T>{ value } : nullopt;
            return acceptRead( read, "attribute", pName, requirement, context );
        }
        /** @brief 자식 원소 @p pName 의 글을 읽습니다. 규칙은 `readAttribute` 와 같습니다. */
        template <typename T>
        [[nodiscard]] bool readChild( const utf8* pName, Requirement requirement, optional<T>& outValue, ValidationContext& context ) const
        {
            static_assert( kIsReadableValue<T>, "XMLNode::readChild 는 SW_XML_READABLE_VALUE_LIST 의 형식만 읽는다" );
            T                value{};
            const ReadResult read = parseChildValue( pName, value, context );
            outValue              = read == ReadResult::Read ? optional<T>{ value } : nullopt;
            return acceptRead( read, "child", pName, requirement, context );
        }
        /**
         * @brief 숫자 속성을 [@p minValue, @p maxValue] 안에서 읽습니다(스키마 구조체 없이 손으로 읽는 곳).
         * @details 없으면 @p inoutValue 를 두고 `readAttribute` 와 같은 규칙이다. 기본값은 부르는 쪽이 넣어 둔 값(Def 의 초기값)이고 여기서 정하지 않는다.
         *          깨진 값이나 범위 밖 값은 원소 · 속성 이름으로 오류를 남기고 false 이며 @p inoutValue 는 그대로다(자르지 않는다).
         */
        template <typename T>
        [[nodiscard]] bool readAttributeInRange( const utf8* pName, Requirement requirement, T minValue, T maxValue, T& inoutValue, ValidationContext& context ) const
        {
            static_assert( std::is_same_v<T, int32> || std::is_same_v<T, uint32> || std::is_same_v<T, float32>, "XMLNode::readAttributeInRange: int32 / uint32 / float32 only" );
            T                value{};
            const ReadResult read = parseAttributeValue( pName, value, context );
            if ( read != ReadResult::Read )
                return acceptRead( read, "attribute", pName, requirement, context );
            const bool bInRange = minValue <= value && value <= maxValue;
            if ( bInRange == false )
            {
                reportOutOfRange( pName, static_cast<float64>( value ), static_cast<float64>( minValue ), static_cast<float64>( maxValue ), context );
                return false;
            }
            inoutValue = value;
            return true;
        }

        /** @brief 첫 속성을 반환합니다. */
        XMLAttribute getFirstAttribute() const;

        // ------------------------------------------------------------------------------
        // 2) 쓰기: 메모리는 문서 풀에서 할당한다
        // ------------------------------------------------------------------------------
        /** @brief 새 자식 노드를 추가합니다. */
        XMLNode appendChild( const utf8* pName ) const;
        /** @brief 새 자식 노드를 추가하고 값을 설정합니다. 값 타입은 `setValue` 가 받는 것이면 무엇이든 됩니다. */
        template <typename T>
        XMLNode appendChild( const utf8* pName, const T& value ) const
        {
            XMLNode childNode = appendChild( pName );
            childNode.setValue( value );
            return childNode;
        }

        /**
         * @brief 기존 속성 값을 바꾸거나, 없으면 추가합니다. 속성 쓰기는 이 하나다.
         * @details 따로 "덧붙이기" 를 두지 않는다 — 같은 이름을 두 번 덧붙이면 읽기가 거절하는 겹친 속성이 생긴다. 원소마다 속성이 몇 개라 찾기 비용은 없다시피 하다.
         */
        void setAttribute( const utf8* pName, const utf8* pValue ) const;
        /** @brief 기존 속성 값을 바꾸거나, 없으면 추가합니다. */
        void setAttribute( const utf8* pName, string_view value ) const;
        /** @brief bool 속성(1/0)을 설정합니다. */
        void setAttribute( const utf8* pName, bool bValue ) const;
        /** @brief 숫자 속성을 설정합니다(int32, uint32, float32). */
        template <typename T, typename = std::enable_if_t<std::is_arithmetic_v<T>>>
        void setAttribute( const utf8* pName, T value ) const
        {
            setAttribute( pName, formatNumber( value ).c_str() );
        }

        /** @brief 노드 이름을 설정합니다. */
        void setName( const utf8* pName ) const;
        /** @brief 노드 값을 설정합니다. */
        void setValue( const utf8* pValue ) const;
        /** @brief 노드 값을 설정합니다. */
        void setValue( string_view value ) const;
        /** @brief 노드 값을 bool(1/0)로 설정합니다. */
        void setValue( bool bValue ) const;
        /** @brief 노드 값을 숫자로 설정합니다(int32, uint32, float32). */
        template <typename T, typename = std::enable_if_t<std::is_arithmetic_v<T>>>
        void setValue( T value ) const
        {
            setValue( formatNumber( value ).c_str() );
        }

        /** @brief 이 서브트리를 XML 문자열로 직렬화합니다(Prefab 이나 임베드용). */
        string toString() const;
        /** @brief 다른 문서의 서브트리를 이 노드의 자식으로 복사합니다. */
        XMLNode appendClone( XMLNode source ) const;
        /** @brief 이 노드의 자식 @p child 를 서브트리째 지웁니다. 이 노드의 자식이 아니면 false 이고 아무것도 바꾸지 않습니다(판 올림이 옛 래퍼 원소를 걷어 낼 때). */
        bool removeChild( XMLNode child ) const;
        /**
         * @brief 없는 값(@p pType 는 `"attribute"` · `"child"`)의 판정입니다. 선택이면 true, 필수면 원소 이름과 함께 `Xml.MissingRequired` 오류를 남기고 false 입니다.
         * @details 이 오류 글은 여기 하나다. 손 읽기(`XMLReadUtil` · 키트의 XML 도우미)도 빠진 값은 이것으로 알린다.
         */
        [[nodiscard]] bool acceptMissing( const utf8* pType, const utf8* pName, Requirement requirement, ValidationContext& context ) const;

    private:
        friend class XMLDocument;
        /**
         * @brief 숫자를 XML 텍스트로 바꿉니다. 받는 타입을 세 가지로 고정합니다. 암묵 변환을 허용하면 int64 를 int32 로 잘라
         *        적어도 컴파일이 되기 때문입니다. 다른 타입은 여기서 컴파일 오류가 납니다.
         */
        template <typename T>
        static StringBuilder<constant::buffer::kMax32> formatNumber( T value )
        {
            static_assert( std::is_same_v<T, int32> || std::is_same_v<T, uint32> || std::is_same_v<T, float32>,
                           "XMLNode number text: int32 / uint32 / float32 only" );
            StringBuilder<constant::buffer::kMax32> sb;
            sb.append( value );
            return sb;
        }
        /** @brief `readAttribute` · `readChild` 가 받는 값 형식입니다. 몸통은 XMLDocument.cpp 에 있고 이 형식마다 명시적으로 인스턴스화한다(헤더 끝 `extern template`). */
        template <typename T>
#define SW_XML_IS_READABLE_VALUE( Type ) std::is_same_v<T, Type> ||
        static constexpr bool kIsReadableValue = SW_XML_READABLE_VALUE_LIST( SW_XML_IS_READABLE_VALUE ) false;
#undef SW_XML_IS_READABLE_VALUE
        /** @brief 속성 @p pName 의 글을 @p outValue 형식으로 읽습니다. 깨졌으면 원소 · 이름 · 글과 함께 @p context 에 오류를 적습니다. */
        template <typename T>
        ReadResult parseAttributeValue( const utf8* pName, T& outValue, ValidationContext& context ) const;
        /** @brief 자식 원소 @p pName 의 글을 읽습니다. 규칙은 `parseAttributeValue` 와 같습니다. */
        template <typename T>
        ReadResult parseChildValue( const utf8* pName, T& outValue, ValidationContext& context ) const;
        /** @brief 읽기 결과 @p read 의 성공 여부입니다. 필수인데 없으면 원소 이름과 함께 `Xml.MissingRequired` 오류를 남깁니다(깨짐은 읽을 때 이미 적었다). */
        [[nodiscard]] bool acceptRead( ReadResult read, const utf8* pType, const utf8* pName, Requirement requirement, ValidationContext& context ) const;
        /** @brief 속성 값이 범위 밖이라고 원소 이름과 함께 오류로 남깁니다. */
        void reportOutOfRange( const utf8* pName, float64 value, float64 minValue, float64 maxValue, ValidationContext& context ) const;
        /** @brief pugixml 노드 포인터로 핸들을 만듭니다. */
        explicit XMLNode( void* pNode )
            : _pNode{ pNode } {}

    private:
        void* _pNode{ nullptr };
    };

    /**
     * @class XMLChildRange
     * @brief `XMLNode::children` 이 돌려주는 자식 범위입니다. `for ( const XMLNode row : node.children( "Row" ) )` 가 `findChild` · `findNextSibling` 손 루프를 대신한다.
     * @details 이름을 주면 그 이름의 자식만(`isSameName`), nullptr 이면 글 · 주석 노드까지 모든 자식이다(`findChild()` 와 같다).
     */
    class XMLChildRange
    {
    public:
        class Iterator
        {
        public:
            Iterator( XMLNode node, const utf8* pName )
                : _node{ node }
                , _pName{ pName } {}
            const XMLNode& operator*() const { return _node; }
            Iterator&      operator++()
            {
                _node = _node.findNextSibling( _pName );
                return *this;
            }
            /** @brief 끝(`end`)과만 견준다 — 범위 for 문이 쓰는 꼴이다. */
            bool operator!=( const Iterator& ) const { return _node.isValid(); }

        private:
            XMLNode     _node;
            const utf8* _pName;
        };

        XMLChildRange( const XMLNode& parent, const utf8* pName )
            : _parent{ parent }
            , _pName{ pName } {}
        Iterator begin() const { return Iterator{ _parent.findChild( _pName ), _pName }; }
        Iterator end() const { return Iterator{ XMLNode{}, _pName }; }
        /** @brief 범위 안 자식 수입니다(돌며 센다). 세기만 하는 범위 for 는 쓰지 않는 루프 변수를 남긴다. */
        [[nodiscard]] uint32 count() const
        {
            uint32 childCount = 0;
            for ( XMLNode node = _parent.findChild( _pName ); node.isValid(); node = node.findNextSibling( _pName ) )
            {
                ++childCount;
            }
            return childCount;
        }

    private:
        XMLNode     _parent;
        const utf8* _pName;
    };

    inline XMLChildRange XMLNode::children( const utf8* pName ) const
    {
        return XMLChildRange{ *this, pName };
    }

    // `XMLNode::kIsReadableValue` 형식마다 XMLDocument.cpp 가 인스턴스화한다. 다른 모듈은 인라인 `readAttribute` · `readChild` 를 거쳐 DLL 너머의 이것을 부른다.
#define SW_XML_EXTERN_READ( Type )                                                                                                        \
    extern template SW_API_EXTERN_TEMPLATE ReadResult XMLNode::parseAttributeValue<Type>( const utf8*, Type&, ValidationContext& ) const; \
    extern template SW_API_EXTERN_TEMPLATE ReadResult XMLNode::parseChildValue<Type>( const utf8*, Type&, ValidationContext& ) const;
    SW_XML_READABLE_VALUE_LIST( SW_XML_EXTERN_READ )
#undef SW_XML_EXTERN_READ

    /**
     * @class XMLDocument
     * @brief pugixml 문서 트리입니다. TypeInfo 없이 손으로 읽을 때 씁니다.
     */
    class SW_API XMLDocument
    {
    public:
        /** @brief 글 XML 문서 파일의 접미사입니다(소문자). 쿠킹본(`XMLBinary`)은 이 접미사가 아니다. */
        static constexpr string_view kFileSuffix = ".xml";

        /** @brief @p path 가 글 XML 문서 파일이면 true 입니다(대소문자 무시). 쿠커가 글을 읽어 볼 후보를 고를 때 씁니다. */
        [[nodiscard]] static bool isDocumentPath( string_view path );
        /**
         * @brief 원문 @p text 의 @p tagStart(`<`)에서 시작하는 태그를 닫는 `>` 자리입니다. 닫히지 않으면 npos 입니다.
         * @details 파서 없이 글을 훑는 곳(저장 줄 접기 · 루트 태그만 읽기 · 참조 뽑기)이 함께 쓴다. 따옴표(`"` · `'`) 안의 `>` 는 속성 값이라 건너뛰고,
         *          값을 연 따옴표만 값을 닫는다(`"Bob's"` 의 `'` 는 따옴표가 아니다).
         */
        [[nodiscard]] static size_t findTagEnd( string_view text, size_t tagStart );
        /**
         * @brief 요소가 아닌 표시(`<?…?>` 선언 · `<!--…-->` 주석 · `<!…>`)가 @p markupStart(`<`)에서 시작할 때 그 표시가 끝난 다음 자리입니다. 닫히지 않으면 npos 입니다.
         * @details 부르는 쪽이 `<?` 나 `<!` 로 시작하는지 먼저 본다. 선언 지시 안의 `>` 는 `?>` 가 닫기 전까지 표시의 일부다. 파이썬 `asset_reference_scan._find_markup_end` 가 같은 규칙이다.
         */
        [[nodiscard]] static size_t findMarkupEnd( string_view text, size_t markupStart );

        // ------------------------------------------------------------------------------
        // 3) 수명: 복사 금지, 이동 가능
        // ------------------------------------------------------------------------------
        /** @brief 빈 문서를 만듭니다. */
        XMLDocument();
        /** @brief 파싱한 문서를 해제합니다. */
        ~XMLDocument();

        /** @brief 복사를 금지합니다. */
        XMLDocument( const XMLDocument& ) = delete;
        /** @brief 대입을 금지합니다. */
        XMLDocument& operator=( const XMLDocument& ) = delete;
        /** @brief 문서를 이동합니다. */
        XMLDocument( XMLDocument&& ) noexcept;
        /** @brief 문서를 이동 대입합니다. */
        XMLDocument& operator=( XMLDocument&& ) noexcept;

        /** @brief 문서를 비우고 파싱된 데이터를 해제합니다. */
        void clear();

        // ------------------------------------------------------------------------------
        // 4) 파싱과 로드
        // ------------------------------------------------------------------------------
        /**
         * @brief XML 전체 문서를 파싱합니다(내부 버퍼에 복사합니다).
         * @param sourceName 오류에 적는 이름(대개 경로)입니다. 비우면 `<memory>` 입니다.
         * @return 실패하면 false 이고 문서는 부르기 전 그대로입니다(parse · load 모두). 까닭은 `getLastError` 입니다.
         *         성공하면 루트 원소가 늘 있다(원소 없는 글 · 빈 쿠킹본은 실패다) — 부르는 쪽은 이름 없는 `getRoot()` 를 다시 검사하지 않는다.
         */
        [[nodiscard]] bool parse( string_view xmlText, string_view sourceName = {} );
        /**
         * @brief `parse` 와 같되 주석을 노드로 남깁니다 — 도구가 데이터 파일을 고쳐 다시 쓸 때(`saveToString`) 파일의 설명 주석이 사라지지 않게 합니다.
         * @details 읽기 길(`parse` · `parseData`)은 주석을 버린다(런타임은 볼 일이 없다). 주석 노드는 원소가 아니라 `findChild( 이름 )` · 원소 순회에 걸리지 않는다.
         */
        [[nodiscard]] bool parseKeepingComments( string_view xmlText, string_view sourceName = {} );
        /**
         * @brief 데이터 문서로 파싱합니다. 합칠 것이 있으면 합친 결과를 파싱합니다(`AssetComposer`). `loadAsset` 와 같은 읽기의 글 판입니다.
         * @return 펼치지 못하면 false 입니다. 부모 없이 자식 칸만으로 읽지 않습니다.
         */
        [[nodiscard]] bool parseData( string_view xmlText, string_view sourceName = {} );
        /** @brief 부르는 쪽이 이미 읽은 에셋 @p assetID 의 글을 `parseData` 처럼 읽되 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조를 받습니다(글이 먼저 필요한 형식 — 부모 id 를 드는 저장). */
        [[nodiscard]] bool parseAssetText( string_view xmlText, const AssetID& assetID );
        /**
         * @brief `loadAsset` 와 같되 합치기 규칙을 읽는 쪽이 고릅니다(@p context — 카탈로그 표에 없는 손 형식 · 리플렉션 형식의 부모와 층).
         * @param pOutBaseID 펼치기 전 원문의 `_base` 입니다(저장이 부모와의 차이로 쓰려고 든다. 펼친 글에는 없다).
         * @param pOutContentHash 펼치기 전 파일 바이트(BOM 포함)의 해시입니다. 파싱한 바로 그 읽기의 값이라 읽은 뒤 디스크가 바뀌었는지 `ContentHash::computeFile` 과 견줄 수 있습니다.
         */
        [[nodiscard]] bool loadAssetAs( const AssetID& assetID, const AssetComposeContext& context, AssetReadOrigin* pOutOrigin = nullptr, string* pOutBaseID = nullptr, uint64* pOutContentHash = nullptr );

        /** @brief 디스크의 절대 경로를 그대로 읽고 파싱합니다. 팩을 보지 않습니다(도구 · 설정 · 산출물 파일용). */
        [[nodiscard]] bool loadFromFile( const DiskPath& absPath );
        /** @brief `loadFromFile` 의 데이터 문서 판입니다(`parseData`). 에셋 id 가 아니라 디스크 경로로 고른 데이터 파일을 에셋 읽기와 같은 길로 읽습니다. */
        [[nodiscard]] bool loadDataFile( const AbsolutePath& absPath );
        /** @brief `loadDataFile` 과 같되 합치기 규칙을 읽는 쪽이 고릅니다(`loadAssetAs` 의 디스크 판). @p pOutBaseID 는 펼치기 전 원문의 `_base` 입니다. */
        [[nodiscard]] bool loadDataFileAs( const AbsolutePath& absPath, const AssetComposeContext& context, string* pOutBaseID );

        /**
         * @brief 에셋 id · OS 절대 경로 · 작업 경로를 `AssetIO::readTextAsset` 로 읽고 `parseData` 합니다(낱개 파일 · 팩).
         * @details 디스크를 먼저 보는 별도 입구를 두지 않는다 — 낱개 파일 허용 정책은 `AssetIO` 한 곳이 본다.
         * @param pOutContentHash `loadAssetAs` 의 것과 같습니다.
         */
        [[nodiscard]] bool loadAsset( const AssetID& assetID, AssetReadOrigin* pOutOrigin = nullptr, uint64* pOutContentHash = nullptr );

        /**
         * @brief 마지막 parse 나 load 가 실패한 이유입니다. 성공했으면 빈 문자열입니다.
         * @details 구문 오류는 `경로:줄:열: 이유` 형태다. IDE 터미널에서 눌러 그 위치로 이동할 수 있다. 파일이 없으면 `not found`, 읽지 못하면 `cannot read` 다.
         *          이 글은 보여 주기 위한 것이다. 없는 파일과 다른 실패는 `isLastErrorNotFound` 로 가른다.
         */
        const string& getLastError() const { return _lastError._message; }
        /**
         * @brief 마지막 `loadAsset` 가 실패한 이유가 "파일이 없다" 인가(구문 오류 · 읽기 실패가 아니라). 글(`getLastError`)을 뒤지지 않고 가르는 길이다.
         * @details 읽기가 지면 `AssetIO::hasAsset` 으로 다시 물어 가른다. 있는데 못 읽은 파일(낱개 파일 읽기 오류 · 팩 항목 CRC)은 "없음" 이 아니다.
         */
        bool isLastErrorNotFound() const { return _lastError._bNotFound; }
        /** @brief 원문 @p text 의 바이트 위치 @p offset 이 몇 번째 줄(1 부터)인지 셉니다. 위치를 모르면(`XMLNode::getSourceOffset` 이 없음) 0 — 오류 글의 "줄 모름" 이다. */
        static uint32 computeLineNumber( string_view text, const optional<size_t>& offset );
        /** @brief 읽기 오류의 대상 글 `<경로>:<줄>: <까닭>` 입니다. 줄을 모르면(0 — `computeLineNumber`) 경로와 까닭만 적습니다. */
        static string makeSourceError( string_view path, uint32 line, string_view message );
        /** @brief 노드의 위치(`XMLNode::getSourceOffset`)를 줄로 셀 원문입니다. 부모 · 조건 · 층을 펼친 글이나 쿠킹본을 읽었으면 비어 있다(그 위치는 파일의 줄이 아니다). */
        [[nodiscard]] string_view getSourceText() const;

        /** @brief 이진 쿠킹본(`XMLBinary`)을 읽은 문서이면 true 입니다 — 쿠커가 부모 · 조건 · 참조 규칙을 이미 풀고 본 한 벌이다. 읽기 전용이다(쓰기 함수는 아무것도 하지 않는다). */
        bool isCooked() const;
        /** @brief 첫 엘리먼트를 반환합니다. pName 이 있으면 이름으로 찾습니다(`XMLNode::isSameName`, 대소문자 무시). */
        XMLNode getRoot( const utf8* pName = nullptr ) const;

        // ------------------------------------------------------------------------------
        // 5) 쓰기
        // ------------------------------------------------------------------------------
        /** @brief 루트 노드를 만들고 반환합니다. */
        XMLNode appendRoot( const utf8* pName );
        /** @brief 현재 문서를 XML 문자열로 직렬화합니다. */
        string saveToString() const;
        /**
         * @brief 칸을 빼지 않은(쓰는 쪽이 모든 칸을 지은) 문서를 절대 경로에 씁니다 — 저장 입구(`AssetComposer::saveText`)에 이 문서 그대로를 빼지 않은 짝으로 넘긴다.
         * @details 기본값 · 부모와 같은 칸을 뺀 문서(차이 · 기본값 생략)는 이 함수를 쓰지 않고 빼지 않은 짝과 함께 `AssetComposer::saveText( AssetSaveText::makeWithComplete )` 로 쓴다 —
         *          이름이 갈라 섞어 쓸 수 없다(빠진 칸을 "그대로" 로 읽어 조건이 정한 칸의 되돌림을 잃는다).
         */
        [[nodiscard]] bool saveCompleteToFile( const AbsolutePath& absPath ) const;

        /** @brief @p context 로 합친 글을 파싱합니다(`parseData` · `loadAsset` 의 본문). 문맥을 고르는 읽는 쪽(UI 문서 · 스타일 시트 캐시 — 에셋 id 와 미리보기 변형의 태그)이 직접 부릅니다. */
        [[nodiscard]] bool parseComposed( string_view xmlText, string_view sourceName, const AssetComposeContext& context );

    private:
        struct Impl;
        /** @brief 이진 쿠킹본을 @p outStaged 에 그대로 듭니다(글자 해석 없음). 깨졌으면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool attachCooked( Impl& outStaged, string_view bytes, string_view sourceName );
        /** @brief `parse` · `parseKeepingComments` 의 본문입니다. 이진 쿠킹본이면 `attachCooked` 입니다. */
        [[nodiscard]] bool parseText( string_view xmlText, string_view sourceName, bool bKeepComments );

        /**
         * @brief 마지막 parse 나 load 의 실패 이유와 "파일 없음" 여부입니다.
         * @details 둘을 한 값으로 통째로 바꾼다. 글만 바꾸고 여부는 앞 실패의 값으로 남기는 대입(`_lastError = 글`)은 컴파일되지 않는다.
         */
        struct LastError
        {
            string _message;
            bool   _bNotFound{ false };
        };

        /** @brief 실패 까닭을 서식 @p pFormat 으로 적고("파일 없음" 아님) false 를 돌려줍니다. 실패 자리마다 `return setError( … );` 한 줄이다. */
        template <typename... Args>
        [[nodiscard]] bool setError( const utf8* pFormat, const Args&... args )
        {
            StringBuilder<constant::buffer::kMax1024> message;
            message.appendFormat( pFormat, args... );
            _lastError = LastError{ message.toString() };
            return false;
        }

    private:
        unique_ptr<Impl> _impl;
        LastError        _lastError;
    };

    /**
     * @struct XMLSourceText
     * @brief 노드를 읽은 원문과 그 경로입니다. 읽기 오류를 `경로:줄: 까닭` 으로 적습니다.
     * @details 노드는 바이트 위치만 알아서(pugixml `offset_debug`) 줄은 원문으로 센다. 부모 · 조건을 펼친 글을 읽었으면 위치가 파일의 줄과 맞지 않으므로
     *          `_text` 를 비운다. 그러면 줄 0 이고 오류 글에는 경로만 붙는다(`makeSourceError`).
     *          경로가 비면 오류를 받는 문맥의 출처 이름이 곧 경로다. 줄은 결과의 칸(`ValidationIssue::_line`)에 적고 `report` 가 `출처:줄:` 로 낸다.
     */
    struct SW_API XMLSourceText
    {
        string_view _path; ///< 오류 글 앞에 붙는 이름(대개 경로). 비면 문맥의 출처 이름이다
        string_view _text; ///< 문서를 파싱한 원문. 펼친 글이면 비운다

        /** @brief 문서 @p document 를 연 문맥에 적는 원문입니다(경로는 문맥의 출처 이름). 문서를 여는 자리가 만들어 표 읽기에 넘긴다. */
        [[nodiscard]] static XMLSourceText make( const XMLDocument& document ) { return XMLSourceText{ {}, document.getSourceText() }; }
        /** @brief @p node 의 줄(1 부터)입니다. 모르면 0 입니다. */
        [[nodiscard]] uint32 findLine( const XMLNode& node ) const { return _text.empty() ? 0 : XMLDocument::computeLineNumber( _text, node.getSourceOffset() ); }
        /** @brief @p node 에서 난 읽기 오류를 id @p pLogID 로 @p context 에 적습니다. */
        void addError( ValidationContext& context, const utf8* pLogID, const XMLNode& node, string_view message ) const;
        /** @brief `addError` 의 서식 판입니다. 늘 false 를 돌려줘 읽기 함수가 `return source.addErrorFormat( … )` 로 끝낸다. */
        template <typename... Args>
        bool addErrorFormat( ValidationContext& context, const utf8* pLogID, const XMLNode& node, string_view format, Args&&... args ) const
        {
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( format, std::forward<Args>( args )... );
            addError( context, pLogID, node, message.view() );
            return false;
        }
        /** @brief 원문을 모르는 읽기(`XMLFields::readProperties`)가 @p issues 에 적은 결과를 id 그대로 @p node 의 줄에서 난 오류로 @p context 에 옮깁니다. */
        void addIssues( ValidationContext& context, const XMLNode& node, const ValidationContext& issues ) const;
    };

    /** @brief `XMLSourceText` 에 오류 id 를 묶은 읽기 문맥의 기반입니다. 읽기 함수가 `return failFormat( … )` 로 끝냅니다(문서 · 시트 읽기가 같이 쓴다). */
    struct XMLSourceReporter
    {
        XMLSourceText _source;   ///< 조건 · 층을 펼친 글을 읽었으면 원문이 비어 줄 번호를 적지 않는다
        const utf8*   _pLogID{}; ///< 오류 id 다(읽는 형식마다 정한다)

        uint32 findLine( const XMLNode& node ) const { return _source.findLine( node ); }

        /** @brief 읽기 오류 `경로:줄: 까닭` 을 @p context 에 적고 false 입니다. 오류는 모두 모아 읽기 끝에서 한 번 돌려준다. */
        bool fail( ValidationContext& context, const XMLNode& node, string_view message ) const
        {
            _source.addError( context, _pLogID, node, message );
            return false;
        }

        /** @brief `fail` 의 형식 판입니다. 까닭을 @p format(`%#` 자리)과 @p args 로 만든다(`XMLSourceText::addErrorFormat`, 256 바이트에서 자른다). */
        template <typename... Args>
        bool failFormat( ValidationContext& context, const XMLNode& node, string_view format, Args&&... args ) const
        {
            return _source.addErrorFormat( context, _pLogID, node, format, std::forward<Args>( args )... );
        }

        /** @brief 루트가 스키마 판(`_schemaVersion`) 하나만 적었고 그 값이 @p expectedVersion 인지 봅니다. 아니면 까닭마다 오류를 적고 false 입니다. 이전 형식 리더는 없다(UI 문서 · 스타일 시트). */
        SW_API bool validateSchemaVersion( ValidationContext& context, const XMLNode& root, uint32 expectedVersion ) const;
    };
} // namespace sw
